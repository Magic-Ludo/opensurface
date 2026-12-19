#!/usr/bin/env python3
"""Local fake HTTP server for the connector tests. 127.0.0.1 only, no real network.

Routes (all GET):
  /ok                 200 text/plain "hello"
  /slow?s=N           sleeps N seconds, then 200
  /hang-headers       sends a partial status line, then stalls
  /big?mb=N           200 with N MiB of body (default 6)
  /redir              302 -> /ok (same host)
  /redir-abs          302 -> absolute http://127.0.0.1:PORT/ok (same host)
  /redir-other        302 -> http://localhost:PORT/ok (a different host name)
  /redir-scheme       302 -> ftp://127.0.0.1/x
  /redir-loop         302 -> /redir-loop
  /e404 /e429 /e503   error statuses; /e429 and /e503 add Retry-After: 7
  /rss /rss-private   RSS 2.0 feed
  /atom               Atom feed
  /releases.atom      GitHub-style releases feed (path used by the github connector)
  /o/r/releases.atom  same, under an owner/repo path
  /o/r/commits/main.atom
  /ics /ics-tzid      calendars
  /json               a JSON document
  /geo /forecast      Open-Meteo shaped answers (city "Testville")
  /geo-none           geocoding answer with no match
  /hits               JSON counter of requests per path (to prove caching)
Every request is counted in server.hits[path]. Query strings are ignored by the counter.
"""
import json
import os
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import parse_qs, urlparse

DATA = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data")


def read_data(name):
    with open(os.path.join(DATA, name), "rb") as f:
        return f.read()


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, *args):  # silence
        pass

    def _send(self, status, body=b"", ctype="text/plain", extra=None):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        try:
            self.wfile.write(body)
        except (BrokenPipeError, ConnectionResetError):
            pass

    def do_GET(self):
        u = urlparse(self.path)
        q = parse_qs(u.query)
        p = u.path
        srv = self.server
        with srv.lock:
            srv.hits[p] = srv.hits.get(p, 0) + 1
            srv.queries.setdefault(p, []).append(u.query)
        port = srv.server_address[1]
        if p == "/ok":
            return self._send(200, b"hello")
        if p == "/slow":
            time.sleep(float(q.get("s", ["5"])[0]))
            return self._send(200, b"late")
        if p == "/hang-headers":
            try:
                self.wfile.write(b"HTTP/1.1 200 OK\r\nContent-Le")
                self.wfile.flush()
            except OSError:
                return
            time.sleep(30)
            return
        if p == "/big":
            n = int(q.get("mb", ["6"])[0]) * 1024 * 1024
            # No Content-Length on purpose half of the time: chunk by chunk, so the
            # client must enforce the cap while reading, not only from the header.
            self.send_response(200)
            self.send_header("Content-Type", "text/plain")
            if q.get("cl", ["1"])[0] == "1":
                self.send_header("Content-Length", str(n))
            self.send_header("Connection", "close")
            self.end_headers()
            chunk = b"x" * 65536
            sent = 0
            try:
                while sent < n:
                    self.wfile.write(chunk[: min(len(chunk), n - sent)])
                    sent += len(chunk)
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            return
        if p == "/redir":
            return self._send(302, b"", extra={"Location": "/ok"})
        if p == "/redir-abs":
            return self._send(302, b"", extra={"Location": "http://127.0.0.1:%d/ok" % port})
        if p == "/redir-other":
            return self._send(302, b"", extra={"Location": "http://localhost:%d/ok" % port})
        if p == "/redir-scheme":
            return self._send(302, b"", extra={"Location": "ftp://127.0.0.1/x"})
        if p == "/redir-loop":
            return self._send(302, b"", extra={"Location": "/redir-loop"})
        if p == "/e404":
            return self._send(404, b"nope")
        if p in ("/e429", "/e503"):
            return self._send(int(p[2:]), b"busy", extra={"Retry-After": "7"})
        if p == "/e500":
            return self._send(500, b"boom")
        if p in ("/rss", "/rss-private"):
            return self._send(200, read_data("feed.rss"), "application/rss+xml")
        if p == "/atom":
            return self._send(200, read_data("feed.atom"), "application/atom+xml")
        if p in ("/releases.atom", "/o/r/releases.atom"):
            return self._send(200, read_data("releases.atom"), "application/atom+xml")
        if p == "/o/r/commits/main.atom":
            return self._send(200, read_data("commits.atom"), "application/atom+xml")
        if p == "/ics":
            return self._send(200, read_data("basic.ics"), "text/calendar")
        if p == "/ics-tzid":
            return self._send(200, read_data("tzid.ics"), "text/calendar")
        if p == "/json":
            return self._send(200, read_data("doc.json"), "application/json")
        if p == "/geo":
            return self._send(200, read_data("geo.json"), "application/json")
        if p == "/geo-none":
            return self._send(200, b'{"generationtime_ms":0.5}', "application/json")
        if p == "/forecast":
            return self._send(200, read_data("forecast.json"), "application/json")
        if p == "/v1/search":  # the real geocoding path, for baseUrl overrides
            return self._send(200, read_data("geo.json"), "application/json")
        if p == "/v1/forecast":
            return self._send(200, read_data("forecast.json"), "application/json")
        if p == "/hits":
            with srv.lock:
                return self._send(200, json.dumps(srv.hits).encode(), "application/json")
        return self._send(404, b"unknown route")


class FakeServer:
    def __init__(self):
        self.httpd = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.httpd.daemon_threads = True
        self.httpd.hits = {}
        self.httpd.queries = {}
        self.httpd.lock = threading.Lock()
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    @property
    def port(self):
        return self.httpd.server_address[1]

    @property
    def base(self):
        return "http://127.0.0.1:%d" % self.port

    @property
    def hits(self):
        with self.httpd.lock:
            return dict(self.httpd.hits)

    @property
    def queries(self):
        with self.httpd.lock:
            return {k: list(v) for k, v in self.httpd.queries.items()}

    def start(self):
        self.thread.start()
        return self

    def stop(self):
        self.httpd.shutdown()
        self.httpd.server_close()


if __name__ == "__main__":
    s = FakeServer().start()
    print(s.base, flush=True)
    try:
        while True:
            time.sleep(1)
    except KeyboardInterrupt:
        s.stop()
