# http-server-c

The [first version](https://github.com/mateovbarszez/http-server-c/blob/9890b5e9f2f2ccd67c63d87e83ca9ed42d9462a1/main.c#L62)
handled one connection at a time. If you sent just `GET /` and left the
connection open, the server would sit in `recv()` and everyone else had to wait.

The server still runs on one thread. It now uses [epoll](src/server.c) to
wait for activity on any socket. There's a [test](tests/integration.py#L258)
that leaves that same request unfinished while 96 requests to `/hello` go through.

## Running it

You'll need Linux 5.6 or newer for `openat2`, GNU Make and a C23 compiler.

```sh
make run
```

Open [127.0.0.1:8080](http://127.0.0.1:8080/) to try the routes from a browser.
The page lives in [www/](www/). You can edit it and reload without rebuilding.

To serve a different directory on another port, run `./server -r ./public -p 9000`
after building. The server only listens on loopback.

## Requests

`GET` and `HEAD` work for files and for `/hello`, `/about`, `/health`, `/time`
and `/stats`. Try `/stats` twice over the same connection.

```sh
curl http://127.0.0.1:8080/stats http://127.0.0.1:8080/stats
```

With no other traffic, `requests` goes up by one and `accepted` stays the same.

`POST /echo` sends the body back byte for byte, including embedded zeros.

```sh
printf 'a\000b' | curl -sS --data-binary @- http://127.0.0.1:8080/echo | od -An -tx1
# 61 00 62
```

The server handles HTTP/1.1 keep-alive and pipelining. Bodies need a
`Content-Length` and can be up to 1 MiB. Chunked encoding isn't supported.

`make test` runs the C unit tests and the integration tests (Python 3.9+).
