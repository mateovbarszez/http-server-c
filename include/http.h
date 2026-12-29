#ifndef HTTP_H
#define HTTP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    MAX_HEADER = 16384,
    MAX_TARGET = 2048,
    MAX_BODY = 1048576
};

typedef enum { GET, HEAD, POST, OTHER } Method;

typedef struct {
    Method method;
    char path[MAX_TARGET + 1];
    size_t length;
    bool close;
} Request;

typedef struct {
    uint64_t accepted;
    uint64_t requests;
    size_t active;
} Stats;

// A response borrows bytes from the request, a literal or its own storage.
// The connection owns file_fd when nonnegative.
typedef struct {
    int status;
    const char *type;
    const char *allow;
    const char *body;
    char storage[256];
    size_t length;
    int file_fd;
} Response;

// Scan only newly received bytes. Return zero while incomplete, -1 on invalid line endings.
int header_end(const char *data, size_t old_size, size_t size);
// Parse one complete header block in place. Zero means success.
int parse_headers(char *data, size_t size, Request *request);
void route(const Request *request, const char *body, int root, const Stats *stats,
           Response *response);
void error_response(Response *response, int status);
size_t format_headers(char *buffer, size_t capacity, const Response *response, bool close);

#endif
