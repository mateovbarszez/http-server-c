#ifndef SERVER_H
#define SERVER_H

#include "http.h"

typedef struct {
    uint16_t port;
    unsigned timeout;
    size_t limit;
    const char *root;
} Config;

typedef struct Connection Connection;
struct Connection {
    int fd;
    Connection *prev, *next;
    int64_t deadline;

    char *input;
    size_t used, capacity, header_size;
    Request request;

    bool writing;
    Response response;
    char headers[512];
    size_t header_length, header_sent, body_sent;
};

typedef struct {
    Config config;
    int poll_fd, root;
    Connection *clients;
    Stats stats;
    bool stopping;
} Server;

int run_server(Config config);
int64_t now_ms(void);
bool add_client(Server *server, int fd);
void drop_client(Server *server, Connection *client);
bool handle_client(Server *server, Connection *client, uint32_t events);
bool timeout_client(Server *server, Connection *client);

#endif
