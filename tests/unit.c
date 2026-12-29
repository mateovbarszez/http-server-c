#include "http.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static int parse(const char *text, Request *request)
{
    char input[MAX_HEADER];
    size_t n = strlen(text);
    assert(n <= sizeof(input));
    memcpy(input, text, n);
    return parse_headers(input, n, request);
}

static void test_parser(void)
{
    Request r;
    const char *fragment = "a\r\n\r\n\n";
    for (size_t n = 0; n < 5; ++n) {
        assert(header_end(fragment, 0, n) == 0);
        assert(header_end(fragment, n, 6) == 5);
    }
    assert(parse("POST /echo?q=1 HTTP/1.1\r\nhost: x\r\ncontent-length: 003\t\r\n"
                 "Connection: keep-alive, Close\r\n\r\n", &r) == 0);
    assert(r.method == POST && !strcmp(r.path, "/echo") && r.length == 3 && r.close);
    assert(parse("HEAD / HTTP/1.1\r\nHost: x\r\n\r\n", &r) == 0);
    assert(r.method == HEAD && !r.close && !r.length);
    assert(parse("GET / HTTP/1.1\r\n\r\n", &r) == 400);
    assert(parse("GET / HTTP/1.1\r\nHost: a\r\nHOST: b\r\n\r\n", &r) == 400);
    assert(parse("GET / HTTP/1.1\r\nHost: a\r\nX : b\r\n\r\n", &r) == 400);
    assert(parse("GET  / HTTP/1.1\r\nHost: a\r\n\r\n", &r) == 400);
    assert(parse("GET / HTTP/1.0\r\nHost: a\r\n\r\n", &r) == 505);
    assert(parse("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: -1\r\n\r\n", &r) == 400);
    assert(parse("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 1048576\r\n\r\n", &r) == 0);
    assert(parse("POST / HTTP/1.1\r\nHost: a\r\nContent-Length: 18446744073709551616\r\n\r\n", &r) == 413);
    char binary[] = "GET / HTTP/1.1\r\nHost: a\0b\r\n\r\n";
    assert(parse_headers(binary, sizeof(binary) - 1, &r) == 400);
}

static void test_router(void)
{
    Response out;
    Stats stats = {.active = 2, .requests = 5};
    Request r = {.method = GET, .path = "/stats"};
    route(&r, "", -1, &stats, &out);
    assert(out.status == 200 && !strcmp(out.type, "application/json"));
    assert(strstr(out.body, "\"active\":2") && out.length == strlen(out.body));
    strcpy(r.path, "/echo");
    route(&r, "", -1, &stats, &out);
    assert(out.status == 405 && !strcmp(out.allow, "POST"));
    r.method = POST;
    r.length = 3;
    route(&r, "a\0b", -1, &stats, &out);
    assert(out.status == 200 && out.length == 3 && !memcmp(out.body, "a\0b", 3));
    r = (Request){.method = GET, .path = "/../foo"};
    route(&r, "", -1, &stats, &out);
    assert(out.status == 403);
}

static void test_response(void)
{
    Response out;
    char buf[512];
    error_response(&out, 405);
    out.allow = "GET, HEAD";
    size_t n = format_headers(buf, sizeof(buf), &out, true);
    assert(n == strlen(buf));
    const char *prefix = "HTTP/1.1 405 Method Not Allowed\r\nDate: ";
    assert(!strncmp(buf, prefix, strlen(prefix)));
    const char *after_date = strstr(buf, " GMT\r\n");
    assert(after_date && !strcmp(after_date, " GMT\r\n"
                        "Content-Type: text/plain; charset=utf-8\r\nContent-Length: 18\r\n"
                        "Allow: GET, HEAD\r\nConnection: close\r\n\r\n"));
    assert(format_headers(buf, n, &out, true) == 0);
    error_response(&out, 404);
    assert(format_headers(buf, sizeof(buf), &out, false) > 0);
    assert(strstr(buf, "Connection: keep-alive\r\n") && !strstr(buf, "Allow:"));
}

int main(void)
{
    test_parser();
    test_router();
    test_response();
    puts("Parser, router and response tests passed");
}
