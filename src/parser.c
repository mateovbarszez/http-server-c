#include "http.h"

#include <string.h>
#include <strings.h>

int header_end(const char *data, size_t old_size, size_t size)
{
    for (size_t i = old_size; i < size; ++i) {
        bool after_cr = i > 0 && data[i - 1] == '\r';
        if ((data[i] == '\n') != after_cr)
            return -1;
        if (data[i] == '\n' && i >= 3 && data[i - 2] == '\n' && data[i - 3] == '\r')
            return (int)(i + 1);
    }
    return 0;
}

static bool token_char(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || strchr("!#$%&'*+-.^_`|~", c) != NULL;
}

static char *trim(char *text)
{
    text += strspn(text, " \t");
    size_t n = strlen(text);
    while (n && (text[n - 1] == ' ' || text[n - 1] == '\t'))
        text[--n] = '\0';
    return text;
}

static int request_line(char *line, Request *request)
{
    char *target = strchr(line, ' ');
    if (!target || target == line)
        return 400;
    *target++ = '\0';
    for (const char *p = line; *p; ++p)
        if (!token_char((unsigned char)*p))
            return 400;

    if (strcmp(line, "HEAD") == 0)
        request->method = HEAD;
    else if (strcmp(line, "GET") == 0)
        request->method = GET;
    else if (strcmp(line, "POST") == 0)
        request->method = POST;
    else if (strcmp(line, "PUT") == 0 || strcmp(line, "DELETE") == 0 ||
             strcmp(line, "PATCH") == 0 || strcmp(line, "OPTIONS") == 0 ||
             strcmp(line, "TRACE") == 0 || strcmp(line, "CONNECT") == 0)
        request->method = OTHER;
    else
        return 501;

    char *version = strchr(target, ' ');
    if (!version || *target != '/')
        return 400;
    *version++ = '\0';
    if (strlen(target) > MAX_TARGET)
        return 414;
    for (const unsigned char *p = (unsigned char *)target; *p; ++p)
        if (*p < 33 || *p > 126 || *p == '#')
            return 400;
    if (strlen(version) != 8 || strncmp(version, "HTTP/", 5) != 0 ||
        version[5] < '0' || version[5] > '9' || version[6] != '.' ||
        version[7] < '0' || version[7] > '9')
        return 400;
    if (strcmp(version, "HTTP/1.1") != 0)
        return 505;
    target[strcspn(target, "?")] = '\0';
    strcpy(request->path, target);
    return 0;
}

static int content_length(const char *value, size_t *length)
{
    if (!*value)
        return 400;
    for (; *value; ++value) {
        if (*value < '0' || *value > '9')
            return 400;
        unsigned digit = (unsigned)(*value - '0');
        if (*length > (MAX_BODY - digit) / 10)
            return 413;
        *length = *length * 10 + digit;
    }
    return 0;
}

static int fields(char *line, Request *request)
{
    bool host = false, length = false, transfer = false, expect = false;
    while (*line) {
        char *next = line + strlen(line) + 2;
        char *value = strchr(line, ':');
        if (!value || value == line)
            return 400;
        *value++ = '\0';
        for (const char *p = line; *p; ++p)
            if (!token_char((unsigned char)*p))
                return 400;
        value = trim(value);
        if (strcasecmp(line, "Host") == 0) {
            if (host || !*value || strpbrk(value, " \t,/@?#"))
                return 400;
            host = true;
        } else if (strcasecmp(line, "Content-Length") == 0) {
            if (length)
                return 400;
            length = true;
            int status = content_length(value, &request->length);
            if (status)
                return status;
        } else if (strcasecmp(line, "Transfer-Encoding") == 0) {
            transfer = true;
        } else if (strcasecmp(line, "Expect") == 0) {
            expect = true;
        } else if (strcasecmp(line, "Connection") == 0) {
            char *option;
            while ((option = strsep(&value, ",")) != NULL)
                if (strcasecmp(trim(option), "close") == 0)
                    request->close = true;
        }
        line = next;
    }
    if (!host || (transfer && length))
        return 400;
    if (expect)
        return 417;
    return transfer ? 501 : 0;
}

int parse_headers(char *data, size_t size, Request *request)
{
    *request = (Request){0};
    if (size > MAX_HEADER)
        return 431;
    if (size < 4 || memcmp(data + size - 4, "\r\n\r\n", 4) != 0)
        return 400;

    // Split only the header block. The following bytes may contain arbitrary data.
    for (size_t i = 0; i < size; ++i) {
        unsigned char c = (unsigned char)data[i];
        if (c == '\r') {
            if (i + 1 >= size || data[i + 1] != '\n')
                return 400;
            data[i++] = '\0';
        } else if ((c < 32 && c != '\t') || c == 127) {
            return 400;
        }
    }
    char *first_field = data + strlen(data) + 2;
    int status = request_line(data, request);
    return status ? status : fields(first_field, request);
}
