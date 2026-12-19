"""A fake SSE server that follows a timed script, for the timeout and --stream tests.

Local only (127.0.0.1, port chosen by the system); no real service is ever called. Each request
consumes the next script of the list. A script is a list of steps:

    ("send", bytes)     write these bytes to the socket now (and flush)
    ("sleep", seconds)  wait; the wait ends early when the server is closed

The response head is `200 text/event-stream` plus `extra_headers`. The server remembers what it
received: the request headers (lower-cased names), so a test can check which ones were sent.
A header named in `echo_auth_as` carries the Authorization value back to the client: that is how the
tests prove the key never reaches the console even when a server reflects it.
"""
import json
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer


def event(text):
    """The chat-completions SSE event that carries `text`, as bytes."""
    return f"data: {json.dumps({'choices': [{'delta': {'content': text}}]})}\n\n".encode()


COMMENT = b": OPENROUTER PROCESSING\n\n"
DONE = b"data: [DONE]\n\n"


def paced(texts, gap):
    """Script: one event per `gap` seconds, then [DONE] (the total time is about gap * len(texts))."""
    steps = []
    for i, text in enumerate(texts):
        if i:
            steps.append(("sleep", gap))
        steps.append(("send", event(text)))
    steps.append(("sleep", gap))
    steps.append(("send", DONE))
    return steps


class _Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def do_POST(self):  # noqa: N802 (name imposed by http.server)
        owner = self.server.owner
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        with owner.lock:
            owner.requests.append({"headers": {k.lower(): v for k, v in self.headers.items()},
                                   "body": body, "at": owner.clock()})
            script = owner.scripts.pop(0) if owner.scripts else [("send", DONE)]
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        if owner.echo_auth_as:
            self.send_header(owner.echo_auth_as, self.headers.get("Authorization", ""))
        for name, value in owner.extra_headers:
            self.send_header(name, value)
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.flush()
        try:
            for kind, value in script:
                if kind == "sleep":
                    if owner.closing.wait(value):
                        return
                else:
                    self.wfile.write(value)
                    self.wfile.flush()
        except (BrokenPipeError, ConnectionResetError):
            pass  # the client gave up (a timeout test wants exactly that)
        self.close_connection = True

    def log_message(self, *args):  # silent: no URL, no header in any log
        pass


class TimedServer:
    def __init__(self, scripts, echo_auth_as=None, extra_headers=()):
        import time
        self.clock = time.monotonic
        self.scripts = list(scripts)
        self.echo_auth_as = echo_auth_as
        self.extra_headers = list(extra_headers)
        self.requests = []
        self.lock = threading.Lock()
        self.closing = threading.Event()
        self._http = ThreadingHTTPServer(("127.0.0.1", 0), _Handler)
        self._http.daemon_threads = True
        self._http.owner = self
        self.url = f"http://127.0.0.1:{self._http.server_port}/v1/chat/completions"

    def __enter__(self):
        self._thread = threading.Thread(target=self._http.serve_forever, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, *exc):
        self.closing.set()
        self._http.shutdown()
        self._http.server_close()
        self._thread.join()
