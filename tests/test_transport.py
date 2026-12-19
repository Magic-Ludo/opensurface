#!/usr/bin/env python3
"""The LLM transport of `edit` (the same code as --live): SSE details, HTTP errors, API keys.

    python3 tests/test_transport.py       # binary: build/opensurface (or $OPENSURFACE_BIN)

No real service is ever called: a local fake server, or a fake `curl` for the requests whose URL is
openrouter.ai. No display needed. Linux only (/proc).
"""
import json
import os
import socket
import subprocess
import sys
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from scripted_sse_server import Raw, ScriptedServer, Stall, content, sse  # noqa: E402
from test_edit import BIN, KEY, LIB, EditCase  # noqa: E402

OR_URL = "https://openrouter.ai/api/v1/chat/completions"
OR_KEY = "sk-or-SENTINEL-fallback-9d1e44"
PATCH = 'a = Text("Gamma")'
# A statement that is a valid patch on its own: kept by mistake, it would be saved.
PARTIAL = 'a = Text("partial")\n'


class TransportCase(EditCase):
    def env(self, url=None, key=KEY):
        env = super().env(url, key)
        env.pop("OPENROUTER_API_KEY", None)  # never the key of the person who runs the tests
        return env

    def send(self, reply, key=KEY):
        """`edit` against one scripted reply; a second reply would be used by a retry."""
        path = self.pin()
        before = path.read_bytes()
        with ScriptedServer([reply, PATCH], KEY) as server:
            proc = self.run_bin(["edit", "demo", "change"], url=server.url, key=key)
        return proc, server, path, before

    def assert_refused(self, reply, *expected):
        proc, server, path, before = self.send(reply)
        self.assertEqual(proc.returncode, 6, proc.stdout + proc.stderr)
        for text in expected:
            self.assertIn(text, proc.stderr)
        self.assertNotIn(KEY, proc.stdout + proc.stderr)
        self.assertEqual(len(server.requests), 1, "the request must not be sent again")
        self.assert_untouched(path, before)
        return proc


class Stream(TransportCase):
    def test_silent_server_is_cut_off_by_the_idle_timeout(self):
        # It replaced the old 15 s limit on the whole request: a silent server is now cut after
        # llm.idle_timeout_seconds without one byte (here 2 s); see tests/test_timeouts.py for the rest.
        path = self.pin()
        before = path.read_bytes()
        (self.config / "opensurface" / "config.json").write_text(
            json.dumps({"version": 1, "llm": {"idle_timeout_seconds": 2}}), encoding="utf-8")
        with ScriptedServer([Stall()], KEY) as server:
            start = time.monotonic()
            proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB], env=self.env(server.url),
                                  capture_output=True, text=True, timeout=22)
            elapsed = time.monotonic() - start
        self.assertEqual(proc.returncode, 5, proc.stdout + proc.stderr)
        self.assertIn("no data received for 2 s", proc.stderr)
        self.assertLess(elapsed, 8)
        self.assertEqual(len(server.requests), 1)
        self.assert_untouched(path, before)

    def test_curl_exiting_without_reading_does_not_send_sigpipe_to_the_host(self):
        path = self.pin(source='root = Stack([Text("' + 'x' * 64_000 + '")])')
        before = path.read_bytes()
        fake_bin = self.config / "bin"
        fake_bin.mkdir()
        curl = fake_bin / "curl"
        curl.write_text("#!/bin/sh\nexit 2\n", encoding="utf-8")
        curl.chmod(0o755)
        env = self.env("http://127.0.0.1:1/v1/chat/completions")
        env["PATH"] = str(fake_bin) + os.pathsep + os.environ["PATH"]
        proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB], env=env,
                              capture_output=True, text=True, timeout=10)
        self.assertIn(proc.returncode, (4, 5), proc.stdout + proc.stderr)
        self.assert_untouched(path, before)

    def test_comment_lines_are_ignored(self):
        body = sse(": OPENROUTER PROCESSING", ": OPENROUTER PROCESSING", content('a = Text("Ga'),
                   ": OPENROUTER PROCESSING", content('mma")'), "data: [DONE]")
        proc, _, _, _ = self.send(Raw(200, body))
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn(PATCH, self.source())

    def test_final_usage_chunk_without_content_is_tolerated(self):
        usage = {"prompt_tokens": 12, "completion_tokens": 5, "total_tokens": 17}
        for last in ({"choices": [], "usage": usage},
                     {"choices": [{"delta": {"role": "assistant", "content": ""}, "finish_reason": None}],
                      "usage": usage},
                     {"usage": usage}):
            with self.subTest(last=last):
                proc, _, _, _ = self.send(Raw(200, sse(content(PATCH), last, "data: [DONE]")))
                self.assertEqual(proc.returncode, 0, proc.stderr)
                self.assertIn(PATCH, self.source())

    def test_a_null_error_field_is_not_an_error(self):
        chunk = dict(content(PATCH), error=None)
        proc, _, _, _ = self.send(Raw(200, sse(chunk, "data: [DONE]")))
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_error_during_the_stream_discards_the_partial_answer(self):
        error = {"error": {"code": "server_error", "message": "Provider disconnected unexpectedly"},
                 "choices": [{"index": 0, "delta": {"content": ""}, "finish_reason": "error"}]}
        for tail in (["data: [DONE]"], []):  # with and without a [DONE] after the error
            with self.subTest(tail=tail):
                self.assert_refused(Raw(200, sse(content(PARTIAL), error, *tail)),
                                    "error during the stream", "Provider disconnected unexpectedly",
                                    "partial answer was discarded", "nothing was written")

    def test_error_given_as_a_string(self):
        self.assert_refused(Raw(200, sse(content(PARTIAL), {"error": "overloaded"}, "data: [DONE]")),
                            "error during the stream", "overloaded")

    def test_server_text_cannot_inject_terminal_sequences_or_echo_the_key(self):
        message = f"bad \x1b[31mred\x1b]0;title\x07 key {KEY} end"
        proc = self.assert_refused(Raw(200, sse({"error": {"message": message}})), "error during the stream")
        self.assertNotIn("\x1b", proc.stderr)
        self.assertNotIn("\x07", proc.stderr)


def refusal(status, message="upstream said no", headers=()):
    return Raw(status, json.dumps({"error": {"code": status, "message": message}}),
               [("Content-Type", "application/json"), *headers])


class HttpErrors(TransportCase):
    def test_429_with_retry_after(self):
        self.assert_refused(refusal(429, "Rate limit exceeded", [("Retry-After", "30")]),
                            "HTTP 429", "rate limit", "retry after 30 s", "Rate limit exceeded")

    def test_429_without_retry_after(self):
        proc = self.assert_refused(refusal(429), "HTTP 429", "rate limit")
        self.assertNotIn("retry after", proc.stderr)

    def test_502_and_503(self):
        self.assert_refused(refusal(502), "HTTP 502", "bad gateway", "upstream said no")
        self.assert_refused(refusal(503, headers=[("Retry-After", "7")]), "HTTP 503", "unavailable",
                            "retry after 7 s")

    def test_retry_after_given_as_a_date(self):
        date = "Fri, 18 Dec 2026 10:00:00 GMT"
        self.assert_refused(refusal(503, headers=[("Retry-After", date)]), "retry after " + date)

    def test_an_error_page_that_is_not_json(self):
        self.assert_refused(Raw(502, "<html><body>Bad gateway</body></html>", [("Content-Type", "text/html")]),
                            "HTTP 502")

    def test_401_names_the_variable_and_does_not_repeat_the_server_text(self):
        proc = self.assert_refused(refusal(401, "Incorrect API key provided: sk-test-SEN*****c2"), "HTTP 401",
                                   "OPENSURFACE_LLM_API_KEY")
        self.assertNotIn("sk-test-SEN", proc.stderr)

    def test_other_statuses_are_named(self):
        self.assert_refused(refusal(400, "No endpoints found for this model"), "HTTP 400",
                            "No endpoints found for this model")


FAKE_CURL = '''#!{python}
import json, sys
args = sys.argv[1:]
config = open(args[args.index("--config") + 1], encoding="utf-8").read()
body = sys.stdin.read()
with open({log!r}, "a", encoding="utf-8") as log:
    log.write(json.dumps({{"argv": args, "config": config, "body": body}}) + "\\n")
sys.stdout.write("HTTP/1.1 100 Continue\\r\\n\\r\\nHTTP/2 200 \\r\\ncontent-type: text/event-stream\\r\\n\\r\\n")
sys.stdout.write('data: ' + json.dumps({{"choices": [{{"delta": {{"content": 'a = Text("Gamma")'}}}}]}}) + "\\n\\n")
sys.stdout.write("data: [DONE]\\n\\n")
'''


class Keys(TransportCase):
    """What would leave the machine, read from a fake curl placed first in PATH."""

    def setUp(self):
        super().setUp()
        self.log = self.config / "curl.log"
        tools = self.config / "bin"
        tools.mkdir()
        curl = tools / "curl"
        curl.write_text(FAKE_CURL.format(python=sys.executable, log=str(self.log)), encoding="utf-8")
        curl.chmod(0o755)
        self.tools = tools

    def call(self, url, key=None, openrouter_key=None, llm=None):
        self.pin()
        if llm is not None:
            (self.config / "opensurface" / "config.json").write_text(json.dumps({"llm": llm}), encoding="utf-8")
        env = self.env(url, key)
        env["PATH"] = f"{self.tools}{os.pathsep}{env['PATH']}"
        # A closed proxy: even if the real curl ran, it could not reach any service.
        env["https_proxy"] = "http://127.0.0.1:9"
        env.pop("NO_PROXY", None)
        if openrouter_key:
            env["OPENROUTER_API_KEY"] = openrouter_key
        proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB], env=env, capture_output=True,
                              text=True, timeout=60)
        calls = [json.loads(line) for line in self.log.read_text().splitlines()] if self.log.exists() else []
        self.assertNotIn(KEY, proc.stdout + proc.stderr)
        self.assertNotIn(OR_KEY, proc.stdout + proc.stderr)
        for call in calls:
            self.assertNotIn(KEY, " ".join(call["argv"]))
            self.assertNotIn(OR_KEY, " ".join(call["argv"]))
        return proc, calls

    def test_openrouter_key_is_the_fallback_for_openrouter(self):
        proc, calls = self.call(OR_URL, openrouter_key=OR_KEY)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(len(calls), 1)
        self.assertIn(f'url = "{OR_URL}"', calls[0]["config"])
        self.assertIn(f"Authorization: Bearer {OR_KEY}", calls[0]["config"])

    def test_the_opensurface_variable_wins(self):
        proc, calls = self.call(OR_URL, key=KEY, openrouter_key=OR_KEY)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn(f"Bearer {KEY}", calls[0]["config"])
        self.assertNotIn(OR_KEY, calls[0]["config"])

    def test_openrouter_key_is_never_read_for_another_host(self):
        for url in ("https://api.openai.com/v1/chat/completions",
                    "https://openrouter.ai.example.com/v1/chat/completions",
                    "https://eu.openrouter.ai.evil.example/v1",
                    "https://notopenrouter.ai/v1",
                    "https://api.openrouter.ai/v1",
                    "http://127.0.0.1:1/v1/chat/completions"):
            with self.subTest(url=url):
                proc, calls = self.call(url, openrouter_key=OR_KEY)
                self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
                self.assertIn("OPENSURFACE_LLM_API_KEY", proc.stderr)
                self.assertNotIn("OPENROUTER_API_KEY", proc.stderr)
                self.assertEqual(calls, [])

    def test_missing_key_for_openrouter_names_both_variables(self):
        proc, calls = self.call(OR_URL)
        self.assertEqual(proc.returncode, 3, proc.stderr)
        self.assertIn("OPENSURFACE_LLM_API_KEY", proc.stderr)
        self.assertIn("OPENROUTER_API_KEY", proc.stderr)
        self.assertEqual(calls, [])

    def test_optional_headers_are_absent_by_default(self):
        _, calls = self.call(OR_URL, key=KEY, llm={"url": OR_URL, "model": "vendor/model-x"})
        self.assertNotIn("HTTP-Referer", calls[0]["config"])
        self.assertNotIn("X-OpenRouter-Title", calls[0]["config"])
        self.assertEqual(json.loads(calls[0]["body"])["model"], "vendor/model-x")

    def test_configured_headers_go_to_openrouter_only(self):
        llm = {"url": OR_URL, "model": "vendor/model-x", "referer": "https://example.org/app",
               "title": 'My "app"'}
        _, calls = self.call(None, key=KEY, llm=llm)
        self.assertIn('header = "HTTP-Referer: https://example.org/app"', calls[0]["config"])
        self.assertIn('header = "X-OpenRouter-Title: My \\"app\\""', calls[0]["config"])
        self.log.unlink()
        # The same file, with the environment pointing somewhere else.
        _, calls = self.call("https://api.example.com/v1", key=KEY, llm=llm)
        self.assertNotIn("HTTP-Referer", calls[0]["config"])
        self.assertNotIn("X-OpenRouter-Title", calls[0]["config"])

    def test_a_header_value_cannot_add_a_header(self):
        llm = {"url": OR_URL, "model": "m", "title": "x\r\nX-Evil: 1"}
        proc, calls = self.call(None, key=KEY, llm=llm)
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        self.assertIn("X-OpenRouter-Title", proc.stderr)
        self.assertEqual(calls, [])


class Proxy(TransportCase):
    def test_a_proxy_that_refuses_the_tunnel_is_not_reported_as_a_refused_key(self):
        listener = socket.socket()
        listener.bind(("127.0.0.1", 0))
        listener.listen()

        def refuse():
            peer, _ = listener.accept()
            peer.recv(4096)  # CONNECT api.example.com:443
            peer.sendall(b"HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n")
            peer.close()

        thread = threading.Thread(target=refuse, daemon=True)
        thread.start()
        self.pin()
        env = self.env("https://api.example.com/v1/chat/completions")
        env["https_proxy"] = f"http://127.0.0.1:{listener.getsockname()[1]}"
        env.pop("NO_PROXY", None)
        proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB], env=env, capture_output=True,
                              text=True, timeout=60)
        thread.join(timeout=10)
        listener.close()
        self.assertEqual(proc.returncode, 5, proc.stdout + proc.stderr)
        self.assertIn("curl failed", proc.stderr)
        self.assertNotIn("the API key was refused", proc.stderr)
        self.assertNotIn("HTTP 403 (access refused)", proc.stderr)


class CurlConfiguration(TransportCase):
    def test_a_verbose_curlrc_does_not_log_the_key(self):
        home = self.config / "home"
        home.mkdir()
        (home / ".curlrc").write_text("verbose\n", encoding="utf-8")
        self.pin()
        with ScriptedServer([PATCH], KEY) as server:
            env = self.env(server.url)
            env["HOME"] = str(home)
            env["CURL_HOME"] = str(home)
            proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB], env=env, capture_output=True,
                                  text=True, timeout=60)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertNotIn(KEY, proc.stdout + proc.stderr)


if __name__ == "__main__":
    unittest.main()
