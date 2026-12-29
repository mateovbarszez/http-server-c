#include "http.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

static const char *reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 400: return "Bad Request";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 413: return "Content Too Large";
    case 414: return "URI Too Long";
    case 417: return "Expectation Failed";
    case 431: return "Request Header Fields Too Large";
    case 500: return "Internal Server Error";
    case 501: return "Not Implemented";
    case 505: return "HTTP Version Not Supported";
    default: return "Unknown";
    }
}

void error_response(Response *response, int status)
{
    const char *text = reason(status);
    *response = (Response){
        .status = status, .type = "text/plain; charset=utf-8",
        .body = text, .length = strlen(text), .file_fd = -1
    };
}

size_t format_headers(char *buffer, size_t capacity, const Response *response, bool close)
{
    time_t now = time(NULL);
    struct tm utc;
    char date[40];
    if (now == (time_t)-1 || !gmtime_r(&now, &utc) ||
        !strftime(date, sizeof(date), "%a, %d %b %Y %H:%M:%S GMT", &utc))
        return 0;

    int n = snprintf(buffer, capacity,
                     "HTTP/1.1 %d %s\r\n"
                     "Date: %s\r\n"
                     "Content-Type: %s\r\n"
                     "Content-Length: %zu\r\n"
                     "%s%s%s"
                     "Connection: %s\r\n\r\n",
                     response->status, reason(response->status), date, response->type,
                     response->length, response->allow ? "Allow: " : "",
                     response->allow ? response->allow : "", response->allow ? "\r\n" : "",
                     close ? "close" : "keep-alive");
    return n > 0 && (size_t)n < capacity ? (size_t)n : 0;
}
