#!/usr/bin/env python3
"""`--stream` of `opensurface "<request>" --live` and of `opensurface demo`, against a local fake server.

    python3 tests/test_stream.py          # binary: build/opensurface (or $OPENSURFACE_BIN)

Linux only: it starts its own Xvfb on a free display number (skipped when Xvfb or libXtst is missing),
and stops only what it started. No real network call: the LLM is a local fake server that cuts its
answer at random places and echoes the Authorization header back in a response header, to prove that
neither that header nor the API key can reach the console. The key is a recognisable dummy value.
"""
import os
import random
import re
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from test_live import CAN_RUN, Display  # noqa: E402
from timed_sse_server import DONE, TimedServer, event  # noqa: E402

BIN = os.environ.get("OPENSURFACE_BIN", str(ROOT / "build" / "opensurface"))
LIB = str(ROOT / "fixtures" / "upstream-1.0" / "library.json")
KEY = "sk-test-SENTINEL-stream-9e13c7"
HEADER = "--- response stream ---"
FOOTER = re.compile(r"^--- (\d+) chunks, (\d+) bytes, first chunk after (\d+) ms ---$")
# Accents, a symbol, CJK and an emoji: every piece may end anywhere between two characters.
TEXT = ('root = Stack([Text("H\u00e9llo \u2713 \u4e16\u754c \U0001F600", "heading"),\n'
        '  Tag("local", "green"), Text("tab\\there  and  spaces   ")], "column")\n')


def cut(text, rng):
    """`text` cut into pieces of 1 to 9 characters, at random."""
    pieces, at = [], 0
    while at < len(text):
        n = rng.randint(1, 9)
        pieces.append(text[at:at + n])
        at += n
    return pieces


class Run:
    """The binary under test with stdout and stderr read separately, byte for byte."""

    def __init__(self, args, env):
        self.proc = subprocess.Popen([BIN, *args], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.out, self.err = bytearray(), bytearray()
        self.threads = [threading.Thread(target=self._read, args=(self.proc.stdout, self.out), daemon=True),
                        threading.Thread(target=self._read, args=(self.proc.stderr, self.err), daemon=True)]
        for thread in self.threads:
            thread.start()

    @staticmethod
    def _read(stream, into):
        while True:
            data = stream.read1(4096)
            if not data:
                return
            into.extend(data)

    def wait_for_footer(self, timeout=40):
        end = time.time() + timeout
        while time.time() < end:
            lines = bytes(self.err).split(b"\n")
            if any(FOOTER.match(line.decode("utf-8", "replace")) for line in lines):
                return
            if self.proc.poll() is not None:
                break
            time.sleep(0.05)
        raise AssertionError("no footer on stderr; stderr:\n" + bytes(self.err).decode("utf-8", "replace") +
                             "\nstdout:\n" + bytes(self.out).decode("utf-8", "replace"))

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        for thread in self.threads:
            thread.join(timeout=5)
        self.proc.stdout.close()
        self.proc.stderr.close()
        return bytes(self.out), bytes(self.err)


def blocks(stderr):
    """The framed blocks of a stderr capture: [(header, body bytes, footer match)]."""
    found, lines, i = [], stderr.split(b"\n"), 0
    while i < len(lines):
        line = lines[i].decode("utf-8", "replace")
        if line.startswith("--- ") and line.endswith(" ---") and not FOOTER.match(line):
            body = bytearray()
            i += 1
            while i < len(lines) and not FOOTER.match(lines[i].decode("utf-8", "replace")):
                body += lines[i] + b"\n"
                i += 1
            footer = FOOTER.match(lines[i].decode("utf-8", "replace")) if i < len(lines) else None
            found.append((line, bytes(body), footer))
        i += 1
    return found


@unittest.skipUnless(CAN_RUN, "Xvfb or libXtst is missing")
class StreamCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.display = Display()

    @classmethod
    def tearDownClass(cls):
        cls.display.close()

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.config = Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def env(self, url=None, **extra):
        env = {k: v for k, v in os.environ.items()
               if not k.startswith(("OPENSURFACE_", "NO_COLOR")) and k != "OPENROUTER_API_KEY"
               and not k.lower().endswith("_proxy")}
        env.update(XDG_CONFIG_HOME=str(self.config), NO_PROXY="127.0.0.1", FLTK_BACKEND="x11",
                   DISPLAY=self.display.name, OPENSURFACE_LLM_API_KEY=KEY)
        if url:
            env["OPENSURFACE_LLM_API_URL"] = url
        env.update(extra)
        return env


class Live(StreamCase):
    def stream(self, seed, *extra_args, **extra_env):
        pieces = cut(TEXT, random.Random(seed))
        script = []
        for piece in pieces:
            script += [("send", event(piece)), ("sleep", 0.01)]
        script.append(("send", DONE))
        with TimedServer([script], echo_auth_as="X-Echo-Auth") as server:
            run = Run(["a small card", "--live", "--lib", LIB, "--stream", *extra_args],
                      self.env(server.url, **extra_env))
            try:
                run.wait_for_footer()
            finally:
                out, err = run.stop()
        return pieces, out, err

    def test_the_console_text_is_the_received_text_byte_for_byte(self):
        for seed in (1, 2, 3, 4, 5):
            with self.subTest(seed=seed):
                pieces, out, err = self.stream(seed)
                first = blocks(err)[0]
                self.assertEqual(first[0], HEADER)
                self.assertEqual(first[1], TEXT.encode("utf-8"), "the console text must equal the concatenated chunks")
                chunks, size, first_ms = map(int, first[2].groups())
                self.assertEqual((chunks, size), (len(pieces), len(TEXT.encode("utf-8"))))
                self.assertLess(first_ms, 20_000)
                self.assertGreater(len(pieces), 10, "the fake stream must really be cut into many chunks")

    def test_neither_the_key_nor_a_header_nor_a_url_reaches_the_console(self):
        _, out, err = self.stream(7)
        both = (out + err).decode("utf-8", "replace")
        self.assertNotIn(KEY, both)
        for forbidden in ("X-Echo-Auth", "Bearer", "Authorization", "HTTP/1.1", "text/event-stream", "Content-Type",
                          "127.0.0.1", "http://", "chat/completions"):
            self.assertNotIn(forbidden, both)
        self.assertNotIn(b"\x1b", err, "no escape sequence on a pipe")

    def test_no_color_and_a_pipe_both_give_plain_text(self):
        _, _, err = self.stream(8, NO_COLOR="1")
        self.assertNotIn(b"\x1b", err)
        self.assertEqual(blocks(err)[0][0], HEADER)

    def test_the_timeout_option_goes_with_the_stream_option(self):
        pieces, _, err = self.stream(9, "--timeout", "5")
        self.assertEqual(blocks(err)[0][1], TEXT.encode("utf-8"))

    def test_without_the_option_nothing_is_echoed(self):
        pieces = cut(TEXT, random.Random(1))
        script = [("send", event(p)) for p in pieces] + [("send", DONE)]
        with TimedServer([script]) as server:
            args = ["a small card", "--live", "--lib", LIB]
            run = Run(args, self.env(server.url))
            try:
                end = time.time() + 40
                while b"reply finished" not in bytes(run.out) and time.time() < end:
                    time.sleep(0.05)
            finally:
                out, err = run.stop()
        self.assertIn(b"reply finished", out)
        self.assertNotIn(b"---", err)
        self.assertNotIn(b"chunks", err)


class Demo(StreamCase):
    def replay(self, scene, *extra):
        run = Run(["demo", "--stream", "--speed", "x8", "--no-playlist", "--scenes", str(ROOT / "scenes"), *extra,
                   scene], self.env())
        try:
            run.wait_for_footer()
        finally:
            out, err = run.stop()
        return out, err

    def test_the_replayed_scene_source_is_echoed_as_it_streams(self):
        for scene in ("01-system-monitor", "03-feedback-form"):
            with self.subTest(scene=scene):
                source = (ROOT / "scenes" / scene / "stream.oui").read_bytes()
                out, err = self.replay(scene)
                first = blocks(err)[0]
                self.assertEqual(first[0], "--- scene source (replay) ---")
                self.assertEqual(first[1], source if source.endswith(b"\n") else source + b"\n")
                chunks, size, _ = map(int, first[2].groups())
                self.assertEqual(size, len(source))
                self.assertGreater(chunks, 10)
                self.assertNotIn(b"\x1b", err)

    def test_the_chunking_follows_the_seed_and_the_chunk_option(self):
        _, err = self.replay("01-system-monitor", "--chunk", "50:50", "--seed", "3")
        source = (ROOT / "scenes" / "01-system-monitor" / "stream.oui").read_bytes()
        first = blocks(err)[0]
        self.assertEqual(int(first[2].group(1)), -(-len(source) // 50))


if __name__ == "__main__":
    unittest.main()
