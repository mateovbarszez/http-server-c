# HTTP server in C

A single thread handles multiple HTTP/1.1 connections on Linux. When a client
sends half a request, the server can answer other clients while it waits for
the rest. The [event loop](src/server.c) uses `epoll` to track which sockets
are ready to read or write.

## Run locally

Requires Linux 5.6 or newer (`openat2`), GNU Make and a C23 compiler.

```sh
make run
```

Open [127.0.0.1:8080](http://127.0.0.1:8080/) or try the server from another terminal.

```sh
curl -i http://127.0.0.1:8080/hello
curl --data-binary 'hello' http://127.0.0.1:8080/echo
```

The server listens on loopback and serves files from [www/](www/).
To change the port or directory, run `make run ARGS="-p 9000 -r ./public"`
with an existing directory.

## Routes

| Request | Response |
| --- | --- |
| GET / | `www/index.html` by default |
| GET /hello | `Hello, world!` |
| GET /about | Server description |
| GET /health | `{"status":"ok"}` |
| GET /stats | Accepted connections, active connections and request count |
| GET /time | Current UTC time |
| POST /echo | The exact bytes sent in the request body |

All GET routes also accept HEAD. The server supports persistent connections
and pipelining. Request bodies use `Content-Length`. Chunked transfer encoding
is unsupported.

Run `make test` for the C unit tests and Python integration tests (Python 3.9+).
