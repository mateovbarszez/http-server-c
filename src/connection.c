#include "server.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/sendfile.h>
#include <sys/socket.h>
#include <unistd.h>

static void reset_deadline(const Server *server, Connection *client)
{
    client->deadline = now_ms() + 1000 * server->config.timeout;
}

static bool watch(const Server *server, Connection *client, int operation)
{
    struct epoll_event event = {
        .events = client->writing ? EPOLLOUT : EPOLLIN,
        .data.ptr = client
    };
    if (epoll_ctl(server->poll_fd, operation, client->fd, &event) < 0) {
        perror("epoll_ctl client");
        return false;
    }
    return true;
}

// On failure the caller still owns fd.
bool add_client(Server *server, int fd)
{
    Connection *client = calloc(1, sizeof(*client));
    if (!client)
        return false;
    client->fd = fd;
    client->response.file_fd = -1;
    client->capacity = MAX_HEADER;
    client->input = malloc(client->capacity);
    if (!client->input || !watch(server, client, EPOLL_CTL_ADD)) {
        free(client->input);
        free(client);
        return false;
    }
    reset_deadline(server, client);
    client->next = server->clients;
    if (client->next)
        client->next->prev = client;
    server->clients = client;
    ++server->stats.active;
    ++server->stats.accepted;
    return true;
}

void drop_client(Server *server, Connection *client)
{
    if (client->prev)
        client->prev->next = client->next;
    else
        server->clients = client->next;
    if (client->next)
        client->next->prev = client->prev;
    --server->stats.active;
    if (client->response.file_fd >= 0)
        close(client->response.file_fd);
    close(client->fd); // Last reference also removes the socket from epoll.
    free(client->input);
    free(client);
}

static bool respond(Server *server, Connection *client, int error)
{
    Request *request = &client->request;
    if (error) {
        // Even an incomplete HEAD can time out before parse_headers runs.
        if (client->used >= 5 && !memcmp(client->input, "HEAD ", 5))
            request->method = HEAD;
        request->close = true;
        error_response(&client->response, error);
    } else {
        ++server->stats.requests;
        route(request, client->input + client->header_size, server->root,
              &server->stats, &client->response);
    }
    request->close |= server->stopping;
    client->header_length = format_headers(client->headers, sizeof(client->headers),
                                           &client->response, request->close);
    client->header_sent = 0;
    client->body_sent = request->method == HEAD ? client->response.length : 0;
    client->writing = true;
    reset_deadline(server, client);
    return client->header_length && watch(server, client, EPOLL_CTL_MOD);
}

bool timeout_client(Server *server, Connection *client)
{
    // A response already on the wire cannot be replaced by a 408.
    return !client->writing && client->used && respond(server, client, 408);
}

// old_size bytes were already scanned. A delimiter can straddle two reads.
static bool process_input(Server *server, Connection *client, size_t old_size)
{
    if (!client->header_size) {
        int end = header_end(client->input, old_size, client->used);
        if (end < 0)
            return respond(server, client, 400);
        if (!end) {
            if (client->used >= MAX_HEADER)
                return respond(server, client, 431);
            return true;
        }
        client->header_size = (size_t)end;
        int status = parse_headers(client->input, client->header_size, &client->request);
        if (status)
            return respond(server, client, status);
        size_t needed = client->header_size + client->request.length;
        if (needed > client->capacity) {
            char *larger = realloc(client->input, needed);
            if (!larger)
                return respond(server, client, 500);
            client->input = larger;
            client->capacity = needed;
        }
    }
    if (client->used < client->header_size + client->request.length)
        return true;
    return respond(server, client, 0);
}

static bool read_input(Server *server, Connection *client)
{
    size_t available = client->capacity - client->used;
    ssize_t n = recv(client->fd, client->input + client->used, available, 0);
    if (n < 0)
        return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
    if (!n)
        return client->used && respond(server, client, 400);
    size_t old_size = client->used;
    if (!old_size)
        reset_deadline(server, client);
    client->used += (size_t)n;
    return process_input(server, client, old_size);
}

static bool finish_response(Server *server, Connection *client)
{
    if (server->stopping || client->request.close)
        return false;
    if (client->response.file_fd >= 0)
        close(client->response.file_fd);
    client->response = (Response){.file_fd = -1};

    // A TCP read may also have delivered the beginning of the next request.
    size_t consumed = client->header_size + client->request.length;
    client->used -= consumed;
    memmove(client->input, client->input + consumed, client->used);
    client->header_size = 0;
    client->request = (Request){0};
    client->writing = false;
    reset_deadline(server, client);
    if (client->capacity > MAX_HEADER) {
        char *smaller = realloc(client->input, MAX_HEADER);
        if (!smaller)
            return false;
        client->input = smaller;
        client->capacity = MAX_HEADER;
    }
    if (client->used && !process_input(server, client, 0))
        return false;
    return client->writing || watch(server, client, EPOLL_CTL_MOD);
}

static bool write_output(Server *server, Connection *client)
{
    Response *response = &client->response;
    bool headers = client->header_sent < client->header_length;
    ssize_t n;
    if (headers) {
        n = send(client->fd, client->headers + client->header_sent,
                 client->header_length - client->header_sent, MSG_NOSIGNAL);
    } else {
        size_t remaining = response->length - client->body_sent;
        // Bound each turn so a large file cannot monopolize the loop.
        size_t chunk = remaining < 65536 ? remaining : 65536;
        if (response->file_fd >= 0)
            n = sendfile(client->fd, response->file_fd, NULL, chunk);
        else
            n = send(client->fd, response->body + client->body_sent, chunk, MSG_NOSIGNAL);
    }
    if (n < 0)
        return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
    if (!n)
        return false;
    reset_deadline(server, client);
    if (headers)
        client->header_sent += (size_t)n;
    else
        client->body_sent += (size_t)n;
    if (client->header_sent == client->header_length && client->body_sent == response->length)
        return finish_response(server, client);
    return true;
}

bool handle_client(Server *server, Connection *client, uint32_t events)
{
    if (events & (EPOLLERR | EPOLLHUP))
        return false;
    return client->writing ? write_output(server, client) : read_input(server, client);
}
