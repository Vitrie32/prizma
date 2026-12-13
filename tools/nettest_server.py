#!/usr/bin/env python3
"""HTTP server for `make test`: QEMU user networking shows it to the guest as 10.0.2.2:8781.

Serves fixed test data; nettest (user/bin/nettest.c) checks it byte for byte.
Usage: nettest_server.py <port>   (exits when its parent shell ends it)
"""
import http.server
import sys


def fnv1a(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xFFFFFFFF
    return h


SMALL = "Prizma ağ testi: merhaba dünya\n".encode()
BIG = bytes((i * 7 + i // 1021) & 0xFF for i in range(1 << 20))
FILES = {"/small.txt": SMALL, "/big.bin": BIG, "/big.sum": ("%08x\n" % fnv1a(BIG)).encode()}


class Handler(http.server.BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, extra=()):
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        for k, v in extra:
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        if self.path == "/redirect":
            self.reply(302, b"", [("Location", "/small.txt")])
        elif self.path in FILES:
            self.reply(200, FILES[self.path])
        else:
            self.reply(404, b"yok")

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        self.reply(200, self.rfile.read(n))


http.server.ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
