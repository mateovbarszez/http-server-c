CFLAGS ?= -std=c23 -Wall -Wextra -Wpedantic
CPPFLAGS += -D_GNU_SOURCE -Iinclude

SOURCES := $(wildcard src/*.c)
HEADERS := $(wildcard include/*.h)

.PHONY: run test clean

server: $(SOURCES) $(HEADERS) Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(SOURCES) -o $@

run: server
	./server $(ARGS)

test: server unit
	./unit
	python3 tests/integration.py ./server

unit: tests/unit.c src/parser.c src/router.c src/response.c $(HEADERS) Makefile
	$(CC) $(CPPFLAGS) $(CFLAGS) $(filter %.c,$^) -o $@

clean:
	rm -f server unit
