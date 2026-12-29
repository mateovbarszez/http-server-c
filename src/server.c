#include "server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/epoll.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int64_t now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) < 0) {
        perror("clock_gettime");
        exit(EXIT_FAILURE);
    }
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int listen_local(uint16_t port)
{
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return -1;
    struct sockaddr_in address = {
        .sin_family = AF_INET, .sin_port = htons(port),
        .sin_addr.s_addr = htonl(INADDR_LOOPBACK)
    };
    int on = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)) < 0 ||
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on)) < 0 ||
        bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
        listen(fd, SOMAXCONN) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

static int signal_source(void)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGTERM);
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR || sigprocmask(SIG_BLOCK, &mask, NULL) < 0)
        return -1;
    return signalfd(-1, &mask, SFD_NONBLOCK | SFD_CLOEXEC);
}

static bool monitor(Server *server, int fd, void *source)
{
    struct epoll_event event = {.events = EPOLLIN, .data.ptr = source};
    if (epoll_ctl(server->poll_fd, EPOLL_CTL_ADD, fd, &event) < 0) {
        perror("epoll_ctl add");
        return false;
    }
    return true;
}

static bool accept_clients(Server *server, int listener, bool *paused)
{
    for (int i = 0; i < 32; ++i) {
        int fd = accept4(listener, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                break;
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            // Avoid a busy loop under resource pressure. Existing clients
            // can still finish and release descriptors before the next sweep.
            if (errno == EMFILE || errno == ENFILE || errno == ENOBUFS || errno == ENOMEM) {
                if (epoll_ctl(server->poll_fd, EPOLL_CTL_DEL, listener, NULL) == 0) {
                    *paused = true;
                    break;
                }
                perror("epoll_ctl pause");
                return false;
            }
            perror("accept4");
            return false;
        }
        if (server->stats.active >= server->config.limit || !add_client(server, fd))
            close(fd);
    }
    return true;
}

// Sweep only after all event pointers in this batch have been consumed.
static void expire_clients(Server *server, int64_t stop_at)
{
    int64_t now = now_ms();
    Connection *next;
    for (Connection *c = server->clients; c; c = next) {
        next = c->next;
        if (server->stopping && (now >= stop_at || (!c->writing && !c->used)))
            drop_client(server, c);
        else if (now >= c->deadline && !timeout_client(server, c))
            drop_client(server, c);
    }
}

static int event_loop(Server *server, int *listener, int signals)
{
    bool paused = false;
    if (!monitor(server, *listener, listener) || !monitor(server, signals, &signals))
        return EXIT_FAILURE;
    fprintf(stderr, "Listening on http://127.0.0.1:%u\n", (unsigned)server->config.port);

    int64_t stop_at = 0;
    int64_t sweep_at = now_ms() + 100;
    while (!server->stopping || server->clients) {
        struct epoll_event events[64];
        int count = epoll_wait(server->poll_fd, events, 64, 100);
        if (count < 0) {
            if (errno == EINTR)
                continue;
            perror("epoll_wait");
            return EXIT_FAILURE;
        }
        for (int i = 0; i < count; ++i) {
            void *source = events[i].data.ptr;
            if (source == &signals) {
                struct signalfd_siginfo info;
                if (read(signals, &info, sizeof(info)) != sizeof(info)) {
                    if (errno == EINTR || errno == EAGAIN)
                        continue;
                    perror("signalfd read");
                    return EXIT_FAILURE;
                }
                if (!server->stopping) {
                    server->stopping = true;
                    close(*listener);
                    *listener = -1;
                    stop_at = now_ms() + 3000;
                }
            } else if (source == listener) {
                if (!server->stopping && !accept_clients(server, *listener, &paused))
                    return EXIT_FAILURE;
            } else if (!handle_client(server, source, events[i].events)) {
                drop_client(server, source);
            }
        }
        int64_t now = now_ms();
        if (now >= sweep_at || server->stopping) {
            expire_clients(server, stop_at);
            if (paused && !server->stopping) {
                if (!monitor(server, *listener, listener))
                    return EXIT_FAILURE;
                paused = false;
            }
            sweep_at = now + 100;
        }
    }
    return EXIT_SUCCESS;
}

int run_server(Config config)
{
    Server server = {.config = config, .poll_fd = -1};
    int listener = -1, signals = -1;
    int result = EXIT_FAILURE;
    server.root = open(config.root, O_DIRECTORY | O_CLOEXEC | O_PATH);
    if (server.root < 0 || (signals = signal_source()) < 0 ||
        (server.poll_fd = epoll_create1(EPOLL_CLOEXEC)) < 0 ||
        (listener = listen_local(config.port)) < 0) {
        perror("server startup");
    } else {
        result = event_loop(&server, &listener, signals);
    }
    while (server.clients)
        drop_client(&server, server.clients);
    if (listener >= 0) close(listener);
    if (server.poll_fd >= 0) close(server.poll_fd);
    if (signals >= 0) close(signals);
    if (server.root >= 0) close(server.root);
    return result;
}
