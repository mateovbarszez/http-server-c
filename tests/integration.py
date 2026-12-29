"""Exercise the built executable exclusively over IPv4 loopback."""

import concurrent.futures
import contextlib
import datetime
import email.utils
import json
import os
from pathlib import Path
import re
import signal
import socket
import subprocess
import sys
import tempfile
import time
import unittest

COMMAND = sys.argv[1:]
HOST = "127.0.0.1"
HEALTH = b"GET /health HTTP/1.1\r\nHost: local\r\n\r\n"
LAST = b"GET /hello HTTP/1.1\r\nHost: local\r\nConnection: close\r\n\r\n"


def wait_until(check, description, timeout=3):
    deadline = time.monotonic() + timeout
    while not check():
        if time.monotonic() >= deadline:
            raise TimeoutError(description)
        time.sleep(0.01)


def tcp_endpoint(address):
    """Format a local endpoint the same way Linux does in /proc/PID/net/tcp."""
    host, port = address
    ip = int.from_bytes(socket.inet_aton(host), sys.byteorder)
    return f"{ip:08X}:{port:04X}"


def wait_for_read(proc, sock):
    """Wait until the server has accepted this socket and consumed its input."""
    local = tcp_endpoint(sock.getpeername())
    peer = tcp_endpoint(sock.getsockname())

    def drained():
        for row in Path(f"/proc/{proc.pid}/net/tcp").read_text().splitlines()[1:]:
            fields = row.split()
            if fields[1] == local and fields[2] == peer:
                # The receive queue may exist before accept4 assigns an inode.
                return fields[9] != "0" and int(fields[4].split(":")[1], 16) == 0
        return False

    wait_until(drained, "Server did not consume the request fragment")


@contextlib.contextmanager
def launch(*options):
    with socket.socket() as probe:
        probe.bind((HOST, 0))
        address = probe.getsockname()
    with tempfile.TemporaryFile() as log:
        proc = subprocess.Popen([*COMMAND, "-p", str(address[1]), *options], stderr=log)

        def ready():
            if proc.poll() is not None:
                raise RuntimeError("Server exited before listening")
            return b"Listening on" in os.pread(log.fileno(), 65536, 0)

        try:
            wait_until(ready, "Server not ready", timeout=10)
            yield address, proc
        finally:
            if proc.poll() is None:
                proc.terminate()
            try:
                proc.wait(timeout=8)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
                raise
            log.seek(0)
            output = log.read().decode(errors="replace")
            if proc.returncode or "Open file descriptor" in output:
                raise RuntimeError(f"Exit {proc.returncode}\n{output}")


def connect(address):
    return socket.create_connection(address, timeout=6)


def response(stream, head=False):
    line = stream.readline(512)
    match = re.fullmatch(rb"HTTP/1\.1 ([1-5][0-9]{2}) [ -~]+\r\n", line)
    if not match:
        raise ValueError(f"Malformed status line: {line!r}")
    status = int(match[1])
    headers = {}
    while (line := stream.readline(512)) != b"\r\n":
        match = re.fullmatch(rb"([!#$%&'*+.^_`|~0-9A-Za-z-]+): ([!-~][ -~]*)\r\n", line)
        if not match:
            raise ValueError(f"Malformed response field: {line!r}")
        name = match[1].decode("ascii").lower()
        if name in headers:
            raise ValueError(f"Duplicate response field: {name}")
        headers[name] = match[2].decode("ascii")
    if "transfer-encoding" in headers or not headers.get("content-length", "").isdigit():
        raise ValueError(f"Invalid response framing: {headers}")
    if headers.get("connection") not in ("close", "keep-alive"):
        raise ValueError(f"Invalid connection policy: {headers}")
    if not re.fullmatch(r"[^\s/]+/[^\s/;]+(?:; .+)?", headers.get("content-type", "")):
        raise ValueError(f"Invalid media type: {headers}")
    date = email.utils.parsedate_to_datetime(headers.get("date", ""))
    if email.utils.format_datetime(date, usegmt=True) != headers["date"]:
        raise ValueError(f"Invalid HTTP date: {headers}")
    length = int(headers["content-length"])
    body = b"" if head else stream.read(length)
    if not head and len(body) != length:
        raise IOError("Truncated response")
    return status, headers, body


def exchange(address, message, head=False):
    with connect(address) as sock, sock.makefile("rb") as stream:
        sock.sendall(message)
        return response(stream, head)


def get(address, path):
    return exchange(address, LAST.replace(b"/hello", path.encode()))


class ServerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.stack = contextlib.ExitStack()
        cls.addClassCleanup(cls.stack.close)
        cls.address, cls.proc = cls.stack.enter_context(launch("-t", "2"))

    def test_cli(self):
        help_text = subprocess.run([*COMMAND, "-h"], capture_output=True, check=True, timeout=10)
        self.assertIn(b"Usage:", help_text.stderr + help_text.stdout)
        with tempfile.TemporaryDirectory() as dirname:
            for options in (("-p", "0"), ("-p", "65536"), ("-t", "3601"), ("-m", "-1"),
                            ("-m", "18446744073709551616"), ("-p", "2x"), ("-t", ""),
                            ("-r", str(Path(dirname) / "missing")), ("-r", "Makefile"),
                            ("-p",), ("-x",), ("extra",)):
                with self.subTest(options=options):
                    result = subprocess.run([*COMMAND, *options], capture_output=True, timeout=10)
                    self.assertEqual(result.returncode, 1, result.stderr)
                    self.assertTrue(result.stderr)

    def test_bind_conflict(self):
        result = subprocess.run([*COMMAND, "-p", str(self.address[1])],
                                capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertTrue(result.stderr)
        self.assertEqual(get(self.address, "/health")[0], 200)

    def test_routes(self):
        self.assertIn(b"<h1>", get(self.address, "/")[2])
        self.assertIn("text/css", get(self.address, "/style.css")[1]["content-type"])
        self.assertEqual(get(self.address, "/about")[2], b"HTTP Server written in C")
        self.assertEqual(json.loads(get(self.address, "/health?q=1")[2]), {"status": "ok"})
        datetime.datetime.strptime(get(self.address, "/time")[2].decode().strip(),
                                   "%Y-%m-%dT%H:%M:%SZ")
        stats = json.loads(get(self.address, "/stats")[2])
        self.assertGreaterEqual(stats["requests"], 1)
        self.assertGreaterEqual(stats["accepted"], stats["active"])
        self.assertGreaterEqual(stats["active"], 1)

    def test_errors(self):
        cases = [
            (400, b"GET / HTTP/1.1\r\n\r\n"),
            (400, HEALTH.replace(b"local", b"a\nb")),
            (400, HEALTH.replace(b"\r\n", b"\n")),
            (400, HEALTH[:-2] + b"Content-Length: 1\r\nContent-Length: 1\r\n\r\n"),
            (400, HEALTH[:-2] + b"Transfer-Encoding: chunked\r\nContent-Length: 1\r\n\r\n"),
            (403, LAST.replace(b"/hello", b"/../README.md")),
            (403, LAST.replace(b"/hello", b"/%2e%2e/file")),
            (404, LAST.replace(b"/hello", b"/missing")),
            (405, LAST.replace(b"GET", b"PUT")),
            (413, HEALTH[:-2] + b"Content-Length: 1048577\r\n\r\n"),
            (414, HEALTH.replace(b"/health", b"/" + b"a" * 2048)),
            (417, HEALTH[:-2] + b"Expect: 100-continue\r\n\r\n"),
            (431, (HEALTH[:-2] + b"X: ").ljust(16384, b"x")),
            (501, HEALTH.replace(b"GET", b"UNKNOWN")),
            (501, HEALTH[:-2] + b"Transfer-Encoding: chunked\r\n\r\n"),
            (505, HEALTH.replace(b"1.1", b"1.0")),
        ]
        for code, request in cases:
            with self.subTest(code=code, request=request[:60]):
                with connect(self.address) as sock, sock.makefile("rb") as stream:
                    # A framing error must also discard any buffered next request.
                    sock.sendall(request + LAST if len(request) + len(LAST) <= 16384 else request)
                    status, headers, body = response(stream)
                    self.assertEqual(status, code)
                    self.assertTrue(body)
                    self.assertEqual(headers["connection"], "close")
                    self.assertEqual(stream.read(1), b"")
                    if code == 405:
                        self.assertEqual(headers["allow"], "GET, HEAD")
        self.assertEqual(get(self.address, "/echo")[1]["allow"], "POST")

    def test_boundaries(self):
        exact = (HEALTH[:-2] + b"X: ").ljust(16380, b"x") + b"\r\n\r\n"
        self.assertEqual(exchange(self.address, exact)[0], 200)
        oversized = (b"HEAD / HTTP/1.1\r\nHost: x\r\nX: ").ljust(16384, b"x")
        with connect(self.address) as sock, sock.makefile("rb") as stream:
            sock.sendall(oversized)
            status, headers, _ = response(stream, head=True)
            self.assertEqual(status, 431)
            self.assertEqual(headers["connection"], "close")
            self.assertEqual(stream.read(1), b"")
        with connect(self.address) as sock, sock.makefile("rb") as stream:
            sock.sendall(b"POST /echo HTTP/1.1\r\nHost: x\r\n\r\n" + LAST)
            self.assertEqual(response(stream)[2], b"")
            self.assertEqual(response(stream)[2], b"Hello, world!")

    def test_partial_binary_and_pipeline(self):
        with connect(self.address) as sock, sock.makefile("rb") as stream:
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            for part in (b"PO", b"ST /echo HTTP/1.1\r\nHost: x\r\nContent-Len",
                         b"gth: 5\r\n\r", b"\na\x00"):
                sock.sendall(part)
                wait_for_read(self.proc, sock)
            sock.sendall(b"b\r\n" + HEALTH + LAST)
            self.assertEqual(response(stream)[2], b"a\x00b\r\n")
            self.assertEqual(response(stream)[1]["connection"], "keep-alive")
            self.assertEqual(response(stream)[2], b"Hello, world!")
            self.assertEqual(stream.read(1), b"")

    def test_head_and_reuse(self):
        with connect(self.address) as sock, sock.makefile("rb") as stream:
            for path in ("/", "/health", "/missing", "/echo"):
                sock.sendall(HEALTH.replace(b"GET /health", f"HEAD {path}".encode()))
                status, headers, _ = response(stream, head=True)
                expected, _, body = get(self.address, path)
                self.assertEqual((status, int(headers["content-length"])), (expected, len(body)))
            sock.sendall(LAST)
            self.assertEqual(response(stream)[2], b"Hello, world!")
            self.assertEqual(stream.read(1), b"")

    def test_large_echo_and_reuse(self):
        body = bytes(range(256)) * 4096
        with connect(self.address) as sock, sock.makefile("rb") as stream:
            sock.sendall(b"POST /echo HTTP/1.1\r\nHost: x\r\nContent-Length: 1048576\r\n\r\n" + body)
            self.assertEqual(response(stream)[2], body)
            sock.sendall(LAST)
            self.assertEqual(response(stream)[0], 200)

    def test_half_close(self):
        for data, code in ((HEALTH, 200), (HEALTH[:-1], 400)):
            with connect(self.address) as sock, sock.makefile("rb") as stream:
                sock.sendall(data)
                sock.shutdown(socket.SHUT_WR)
                self.assertEqual(response(stream)[0], code)

    def test_concurrency(self):
        with connect(self.address) as slow, concurrent.futures.ThreadPoolExecutor(16) as pool:
            slow.sendall(b"GET /")
            results = pool.map(lambda _: get(self.address, "/hello")[2], range(96))
            self.assertEqual(list(results), [b"Hello, world!"] * 96)

    def test_static_and_backpressure(self):
        with tempfile.TemporaryDirectory() as dirname, contextlib.ExitStack() as stack:
            root = Path(os.path.relpath(dirname)) / "public"
            root.mkdir()
            addr, proc = stack.enter_context(launch("-r", str(root)))
            baseline = len(os.listdir(f"/proc/{proc.pid}/fd"))
            data = bytes(range(256)) * 32768
            (root / "big").write_bytes(data)
            (root / "empty").touch()
            (root.parent / "private.txt").write_text("private")
            (root / "link").symlink_to("../private.txt")
            (root / "dir").mkdir()
            (root / "dir" / "file.txt").write_text("example")
            (root / "dir" / ".hidden").touch()
            (root / "dir" / "link").symlink_to("../../private.txt")
            (root / "alias").symlink_to("dir", target_is_directory=True)
            os.mkfifo(root / "fifo")
            # A Unix socket cannot be opened as a file (ENXIO on Linux).
            with socket.socket(socket.AF_UNIX) as local:
                local.bind(str(root / "socket"))
                self.assertEqual(get(addr, "/socket")[0], 500)
            for name in ("link", "dir", "fifo", "dir/.hidden", "dir/link", "alias/file.txt"):
                with self.subTest(name=name):
                    self.assertEqual(get(addr, "/" + name)[0], 403)
            self.assertEqual(get(addr, "/empty")[2], b"")
            self.assertEqual(get(addr, "/dir/file.txt")[2], b"example")
            with connect(addr) as sock, sock.makefile("rb") as stream:
                sock.sendall(LAST.replace(b"/hello", b"/big"))
                self.assertTrue(sock.recv(1, socket.MSG_PEEK))
                self.assertEqual(get(addr, "/health")[0], 200)
                self.assertEqual(response(stream)[2], data)
            for _ in range(16):
                with connect(addr) as sock:
                    sock.sendall(LAST.replace(b"/hello", b"/big"))
                    self.assertTrue(sock.recv(128))
            wait_until(lambda: len(os.listdir(f"/proc/{proc.pid}/fd")) == baseline,
                       "File descriptors did not return to baseline")
            self.assertEqual(get(addr, "/health")[0], 200)

    def test_limit_and_timeout(self):
        with launch("-t", "1", "-m", "1") as (addr, _):
            with connect(addr) as sock, sock.makefile("rb") as stream:
                sock.sendall(HEALTH)
                self.assertEqual(response(stream)[0], 200)
                with connect(addr) as extra:
                    self.assertEqual(extra.recv(1), b"")
                sock.sendall(b"GET /")
                status, headers, _ = response(stream)
                self.assertEqual(status, 408)
                self.assertEqual(headers["connection"], "close")
                self.assertEqual(stream.read(1), b"")
            with connect(addr) as idle:
                self.assertEqual(idle.recv(1), b"")

    def test_shutdown(self):
        for sig in (signal.SIGINT, signal.SIGTERM):
            with launch() as (addr, proc), connect(addr) as sock, sock.makefile("rb") as stream:
                sock.sendall(LAST[:10])
                wait_for_read(proc, sock)
                proc.send_signal(sig)
                listener = f"{tcp_endpoint(addr)} 00000000:0000 0A"
                table = Path(f"/proc/{proc.pid}/net/tcp")
                wait_until(lambda: listener not in table.read_text(),
                           "Listener still open during shutdown")
                sock.sendall(LAST[10:])
                self.assertEqual(response(stream)[2], b"Hello, world!")
                self.assertEqual(proc.wait(timeout=5), 0)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)
