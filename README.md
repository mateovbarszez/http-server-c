# Servidor HTTP en C

Un servidor local para Linux. Sirve la página de `www/` y atiende varias conexiones en un solo hilo usando `epoll`.

## Cómo probarlo

Con GNU Make, un compilador de C23 y Linux 5.6 o posterior, ejecutá:

```sh
make run
```

Abrí http://127.0.0.1:8080/ en el navegador. Para detener el servidor, presioná Ctrl+C.

## Qué podés pedir

| Petición | Respuesta |
|---|---|
| GET / | La página de www/index.html |
| GET /hello | Hello, world! |
| GET /about | Una descripción del servidor |
| GET /health | El estado en JSON |
| GET /stats | Contadores de conexiones y peticiones |
| GET /time | La fecha y hora en UTC |
| POST /echo | Los mismos bytes que enviaste |

Las rutas de lectura también aceptan HEAD para consultar los encabezados.

## Por dónde empezar a leer

1. [main.c](src/main.c) elige el puerto y arranca el servidor.
2. [server.c](src/server.c) escucha conexiones y espera actividad.
3. [connection.c](src/connection.c) recibe datos y usa [parser.c](src/parser.c) para interpretar la petición.
4. [router.c](src/router.c) elige qué devolver. [response.c](src/response.c) construye los encabezados y la conexión envía la respuesta.

Para ejecutar las pruebas necesitás Python 3.9 o posterior. Usá `make test`. Para borrar los ejecutables locales, usá `make clean`.
