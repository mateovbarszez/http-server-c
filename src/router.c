#include "http.h"

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <linux/openat2.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static const char *mime_type(const char *name)
{
    const char *ext = strrchr(name, '.');
    if (ext) {
        if (!strcmp(ext, ".html")) return "text/html; charset=utf-8";
        if (!strcmp(ext, ".css")) return "text/css; charset=utf-8";
        if (!strcmp(ext, ".js")) return "text/javascript; charset=utf-8";
        if (!strcmp(ext, ".json")) return "application/json";
        if (!strcmp(ext, ".txt")) return "text/plain; charset=utf-8";
        if (!strcmp(ext, ".png")) return "image/png";
        if (!strcmp(ext, ".jpg")) return "image/jpeg";
        if (!strcmp(ext, ".svg")) return "image/svg+xml";
    }
    return "application/octet-stream";
}

static void static_file(int root, const char *path, Response *response)
{
    const char *name = !strcmp(path, "/") ? "index.html" : path + 1;
    // Only literal paths. Disallow hidden components and ambiguous encodings.
    if (*name == '/' || *name == '.' || strstr(name, "/.") || strpbrk(name, "%\\")) {
        error_response(response, 403);
        return;
    }
    struct open_how how = {
        .flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY,
        .resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV
    };
    int fd = (int)syscall(SYS_openat2, root, name, &how, sizeof(how));
    if (fd < 0) {
        int status;
        switch (errno) {
        case ENOENT: case ENOTDIR: case ENAMETOOLONG: status = 404; break;
        case EACCES: case EPERM: case ELOOP: case EXDEV: status = 403; break;
        default: status = 500;
        }
        error_response(response, status);
        return;
    }
    struct stat info;
    if (fstat(fd, &info) < 0 || info.st_size < 0 || (uintmax_t)info.st_size > SIZE_MAX) {
        close(fd);
        error_response(response, 500);
    } else if (!S_ISREG(info.st_mode)) {
        close(fd);
        error_response(response, 403);
    } else {
        response->file_fd = fd;
        response->length = (size_t)info.st_size;
        response->type = mime_type(name);
    }
}

void route(const Request *request, const char *body, int root, const Stats *stats,
           Response *response)
{
    const char *path = request->path;
    bool echo = !strcmp(path, "/echo");
    bool read_method = request->method == GET || request->method == HEAD;
    if (echo ? request->method != POST : !read_method) {
        error_response(response, 405);
        response->allow = echo ? "POST" : "GET, HEAD";
        return;
    }
    *response = (Response){.status = 200, .type = "text/plain; charset=utf-8", .file_fd = -1};
    if (echo) {
        response->body = body;
        response->length = request->length;
        response->type = "application/octet-stream";
        return;
    }
    if (!strcmp(path, "/health")) {
        response->type = "application/json";
        response->body = "{\"status\":\"ok\"}\n";
    } else if (!strcmp(path, "/stats")) {
        response->type = "application/json";
        int n = snprintf(response->storage, sizeof(response->storage),
                         "{\"accepted\":%" PRIu64 ",\"active\":%zu,\"requests\":%" PRIu64 "}\n",
                         stats->accepted, stats->active, stats->requests);
        if (n < 0 || (size_t)n >= sizeof(response->storage)) {
            error_response(response, 500);
            return;
        }
        response->body = response->storage;
    } else if (!strcmp(path, "/time")) {
        time_t now = time(NULL);
        struct tm utc;
        if (now == (time_t)-1 || !gmtime_r(&now, &utc) ||
            !strftime(response->storage, sizeof(response->storage), "%Y-%m-%dT%H:%M:%SZ\n", &utc)) {
            error_response(response, 500);
            return;
        }
        response->body = response->storage;
    } else if (!strcmp(path, "/hello")) {
        response->body = "Hello, world!";
    } else if (!strcmp(path, "/about")) {
        response->body = "HTTP Server written in C";
    } else {
        static_file(root, path, response);
        return;
    }
    response->length = strlen(response->body);
}
