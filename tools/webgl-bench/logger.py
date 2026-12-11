#!/usr/bin/env python3
"""The benchmark's logger: one thread, stdlib only, loopback only.

Serves the page (so both browsers load it from the same origin) and records every beacon the page
sends as one line in fps.log: `?run=<name>&ev=<start|tick|done>&...`.  A beacon is an image load, so
the page needs no CORS and no fetch; this answers with a 1x1 GIF.

Usage: logger.py <dir-with-bench.html> <port> <fps.log>
"""
import os
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

ROOT = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else ".")
PORT = int(sys.argv[2] if len(sys.argv) > 2 else 8791)
LOG = os.path.abspath(sys.argv[3] if len(sys.argv) > 3 else os.path.join(ROOT, "fps.log"))

GIF = (b"GIF89a\x01\x00\x01\x00\x80\x00\x00\x00\x00\x00\xff\xff\xff!\xf9\x04\x01\x00\x00\x00\x00,"
       b"\x00\x00\x00\x00\x01\x00\x01\x00\x00\x02\x02D\x01\x00;")


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # the log file is the log
        pass

    def _send(self, code, body, kind="text/plain"):
        self.send_response(code)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.send_header("Access-Control-Allow-Origin", "*")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path, _, query = self.path.partition("?")
        if path == "/log":
            stamp = time.strftime("%H:%M:%S")
            with open(LOG, "a") as out:
                out.write("%s %s\n" % (stamp, query))
            self._send(200, GIF, "image/gif")
            return
        name = os.path.basename(path.lstrip("/") or "bench.html")
        candidate = os.path.join(ROOT, name)
        if os.path.isfile(candidate):
            with open(candidate, "rb") as src:
                self._send(200, src.read(), "text/html; charset=utf-8")
        else:
            self._send(404, b"no such page\n")


def main():
    open(LOG, "a").close()
    server = ThreadingHTTPServer(("127.0.0.1", PORT), Handler)
    print("logger: %s -> %s (pid %d)" % (ROOT, LOG, os.getpid()), flush=True)
    server.serve_forever()


if __name__ == "__main__":
    main()
