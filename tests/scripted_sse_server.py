"""Scripted fake SSE server, built on tests/fake_sse_server.py (which it does not modify).

Each request consumes the next reply of the list: a text (sent back as an SSE stream), a Raw
(status, headers and body sent exactly as given) or None (HTTP 500 error). The server keeps what it
received and, while curl waits for the answer, reads the command line of every process in /proc to
check that the key is not in any of them.
"""
import contextlib
import io
import json
import os
import threading
from http.server import HTTPServer

import fake_sse_server


class Raw:
    """One HTTP answer written byte for byte."""

    def __init__(self, status=200, body=b"", headers=()):
        self.status = status
        self.body = body.encode() if isinstance(body, str) else body
        self.headers = list(headers) or [("Content-Type", "text/event-stream")]


class Stall:
    """Accept the request and keep the socket open without sending any response."""


def content(text):
    """The chat-completions event carrying `text`."""
    return {"choices": [{"delta": {"content": text}}]}


def sse(*events):
    """An SSE body: a dict is a data event, a string is a line written as it is (": comment")."""
    out = []
    for event in events:
        out.append(f"data: {json.dumps(event)}" if isinstance(event, dict) else event)
    return ("\n\n".join(out) + "\n\n").encode()


def _cmdlines():
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            with open(f"/proc/{pid}/cmdline", "rb") as f:
                yield f.read()
        except OSError:
            continue


class _Handler(fake_sse_server.Handler):
    def do_POST(self):  # noqa: N802
        owner = self.server.owner
        body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
        lines = list(_cmdlines())
        owner.requests.append({
            "messages": json.loads(body)["messages"],
            "authorized": self.headers.get("Authorization") == f"Bearer {owner.key}",
            "curl_seen": any(b"curl\0" in c and b"--config" in c for c in lines),
            "key_in_argv": any(owner.key.encode() in c for c in lines),
            "headers": {name.lower(): value for name, value in self.headers.items()},
        })
        reply = owner.replies.pop(0) if owner.replies else None
        if isinstance(reply, Stall):
            owner.release.wait()
            return
        if reply is None:
            self.send_response(500)
            self.end_headers()
            return
        if isinstance(reply, Raw):
            self.send_response(reply.status)
            for name, value in reply.headers:
                self.send_header(name, value)
            self.end_headers()
            try:
                self.wfile.write(reply.body)
                self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                pass  # the client stopped reading after an error
            return
        fake_sse_server.CHUNKS = [reply[i:i + 40] for i in range(0, len(reply), 40)]
        self.rfile = io.BytesIO(body)  # the original handler reads the body again
        with contextlib.redirect_stderr(owner.log):
            super().do_POST()


class ScriptedServer:
    def __init__(self, replies, key):
        self.replies = list(replies)
        self.key = key
        self.requests = []
        self.log = io.StringIO()
        self.release = threading.Event()
        self._http = HTTPServer(("127.0.0.1", 0), _Handler)
        self._http.owner = self
        self.url = f"http://127.0.0.1:{self._http.server_port}/v1/chat/completions"

    def __enter__(self):
        self._thread = threading.Thread(target=self._http.serve_forever, daemon=True)
        self._thread.start()
        return self

    def __exit__(self, *exc):
        self.release.set()
        self._http.shutdown()
        self._http.server_close()
        self._thread.join()
