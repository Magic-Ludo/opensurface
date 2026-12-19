#!/usr/bin/env python3
"""Local fake SSE server to test `opensurface "<request>" --live` without a real LLM call.

Usage:
    python3 tests/fake_sse_server.py [port]        # default 8797, 127.0.0.1 only

Answers POST /v1/chat/completions with a text/event-stream in the OpenAI
format (choices[0].delta.content) that emits a small OpenUI Lang program
in several chunks, then `data: [DONE]`. It records on stderr whether the
Authorization header is present (never its value), to check that the key
goes through the curl pipe without showing up in the logs.
No real key is needed: the test environment value is enough.
"""
import json
import sys
import time
from http.server import BaseHTTPRequestHandler, HTTPServer

CHUNKS = [
    'root = Stack([Text("Fake LLM", "heading"), ',
    'Tag("local", "green")], "column")\n',
]


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):  # noqa: N802 (name imposed by http.server)
        length = int(self.headers.get("Content-Length") or 0)
        body = self.rfile.read(length) if length else b""
        try:
            req = json.loads(body or b"{}")
            roles = [m.get("role") for m in req.get("messages", [])]
        except Exception:
            roles = []
        auth = self.headers.get("Authorization")
        # Never log the key value: presence only.
        print(f"fake-sse: POST {self.path} auth={'present' if auth else 'absent'} "
              f"messages={roles} stream_ok", file=sys.stderr, flush=True)
        self.send_response(200)
        self.send_header("Content-Type", "text/event-stream")
        self.send_header("Cache-Control", "no-cache")
        self.end_headers()
        for chunk in CHUNKS:
            payload = {"choices": [{"delta": {"content": chunk}}]}
            self.wfile.write(f"data: {json.dumps(payload)}\n\n".encode())
            self.wfile.flush()
            time.sleep(0.05)
        self.wfile.write(b"data: [DONE]\n\n")
        self.wfile.flush()

    def log_message(self, *args):  # silent: no log of URLs or headers
        pass


if __name__ == "__main__":
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8797
    HTTPServer(("127.0.0.1", port), Handler).serve_forever()
