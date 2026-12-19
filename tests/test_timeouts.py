#!/usr/bin/env python3
"""The LLM idle timeout, end to end, against a local fake server (no real network call).

    python3 tests/test_timeouts.py        # binary: build/opensurface (or $OPENSURFACE_BIN)

The transport is the one of `--live`, driven here through `edit` (no display needed). The idle
timeout is the number of seconds without one received byte (a keep-alive comment counts) after which
the request is abandoned; its configuration key is llm.idle_timeout_seconds. Small values are used so
that the whole file runs in a few seconds. Linux only (/proc, curl).
"""
import json
import os
import subprocess
import sys
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from test_edit import BIN, KEY, LIB, EditCase  # noqa: E402
from timed_sse_server import COMMENT, DONE, TimedServer, event, paced  # noqa: E402

PATCH = 'a = Text("Gamma")'
PIECES = ['a = Text("Ga', "mm", 'a")']
RANGE = "1 to 600"


class TimeoutCase(EditCase):
    def write_config(self, idle):
        folder = self.config / "opensurface"
        folder.mkdir(exist_ok=True)
        (folder / "config.json").write_text(
            json.dumps({"version": 1, "llm": {"idle_timeout_seconds": idle}}), encoding="utf-8")

    def edit_against(self, script, *extra, idle=None):
        """`edit` against one timed script; returns (process, seconds, server)."""
        self.pin()
        if idle is not None:
            self.write_config(idle)
        with TimedServer([script]) as server:
            start = time.monotonic()
            proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB, *extra],
                                  env=self.env(server.url), capture_output=True, text=True, timeout=60)
            elapsed = time.monotonic() - start
        self.assertNotIn(KEY, proc.stdout + proc.stderr)
        return proc, elapsed, server


class IdleTimeout(TimeoutCase):
    def test_a_stream_longer_than_the_idle_timeout_succeeds_while_chunks_keep_coming(self):
        proc, elapsed, _ = self.edit_against(paced(PIECES, 1.0), idle=2)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn(PATCH, self.source())
        self.assertGreater(elapsed, 2.3, "the stream must really last longer than the idle timeout (2 s)")

    def test_silence_longer_than_the_idle_timeout_fails_and_says_how_to_change_it(self):
        script = [("send", event(PIECES[0])), ("sleep", 8.0), ("send", event(PIECES[1])), ("send", DONE)]
        proc, elapsed, _ = self.edit_against(script, idle=1)
        self.assertEqual(proc.returncode, 5, proc.stdout + proc.stderr)
        self.assertLess(elapsed, 5.0, "the request must be cut at the idle timeout, not at the end of the silence")
        for needle in ("no data received for 1 s", "llm.idle_timeout_seconds", "opensurface setup", "--timeout",
                       RANGE):
            self.assertIn(needle, proc.stderr)
        self.assertEqual(self.source(), 'root = Stack([a, b])\na = Text("Alpha")\nb = Text("Beta")')

    def test_a_server_that_never_answers_after_the_headers_is_idle_too(self):
        proc, elapsed, _ = self.edit_against([("sleep", 8.0)], idle=1)
        self.assertEqual(proc.returncode, 5, proc.stderr)
        self.assertLess(elapsed, 5.0)
        self.assertIn("no data received for 1 s", proc.stderr)

    def test_comment_lines_alone_keep_the_connection_open(self):
        script = []
        for _ in range(6):  # 6 x 0.5 s of nothing but keep-alive comments: longer than the idle timeout
            script += [("send", COMMENT), ("sleep", 0.5)]
        script += [("send", event(PATCH)), ("send", DONE)]
        proc, elapsed, _ = self.edit_against(script, idle=1)
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertGreater(elapsed, 1.6, "the comments must really outlast the idle timeout (1 s)")
        self.assertIn(PATCH, self.source())

    def test_the_default_is_30_seconds(self):
        # A gap of 2 s is nowhere near the default, whatever a test machine does.
        proc, _, _ = self.edit_against([("send", event(PIECES[0])), ("sleep", 2.0), ("send", event(PIECES[1])),
                                        ("send", event(PIECES[2])), ("send", DONE)])
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_the_option_wins_over_the_configuration(self):
        script = [("send", event(PIECES[0])), ("sleep", 2.0), ("send", event(PIECES[1])),
                  ("send", event(PIECES[2])), ("send", DONE)]
        proc, _, _ = self.edit_against(script, "--timeout", "5", idle=1)
        self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_the_option_can_lower_the_timeout_too(self):
        script = [("send", event(PIECES[0])), ("sleep", 8.0)]
        proc, elapsed, _ = self.edit_against(script, "--timeout", "1", idle=100)
        self.assertEqual(proc.returncode, 5, proc.stderr)
        self.assertLess(elapsed, 5.0)
        self.assertIn("no data received for 1 s", proc.stderr)


class Bounds(TimeoutCase):
    def test_out_of_range_option_values_are_rejected_before_any_request(self):
        for value in ("0", "601", "-3", "1.5", "abc", "", "1e2", "30s", "0x10"):
            with self.subTest(value=value), TimedServer([]) as server:
                self.pin()
                proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB, "--timeout", value],
                                      env=self.env(server.url), capture_output=True, text=True, timeout=30)
                self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
                self.assertIn("--timeout", proc.stderr)
                self.assertIn(RANGE, proc.stderr)
                self.assertEqual(server.requests, [])

    def test_the_bounds_themselves_are_accepted(self):
        for value in ("1", "600"):
            with self.subTest(value=value):
                proc, _, _ = self.edit_against(paced(PIECES, 0.05), "--timeout", value)
                self.assertEqual(proc.returncode, 0, proc.stderr)

    def test_the_option_needs_a_value(self):
        self.pin()
        proc = subprocess.run([BIN, "edit", "demo", "change", "--lib", LIB, "--timeout"], env=self.env(),
                              capture_output=True, text=True, timeout=30)
        self.assertEqual(proc.returncode, 2)
        self.assertIn(RANGE, proc.stderr)

    def test_live_rejects_a_bad_timeout_before_it_opens_a_window(self):
        env = self.env()
        env.pop("DISPLAY", None)
        env.pop("WAYLAND_DISPLAY", None)
        for value in ("0", "601", "abc"):
            with self.subTest(value=value):
                proc = subprocess.run([BIN, "a request", "--live", "--timeout", value], env=env,
                                      capture_output=True, text=True, timeout=30)
                self.assertEqual(proc.returncode, 2, proc.stdout + proc.stderr)
                self.assertIn(RANGE, proc.stderr)
                self.assertNotIn(KEY, proc.stdout + proc.stderr)

    def test_a_bad_value_in_the_file_falls_back_to_the_default_and_doctor_says_so(self):
        for bad in (0, 601, "abc", 1.5, -1, None, True):
            with self.subTest(bad=bad):
                self.write_config(bad)
                proc = subprocess.run([BIN, "doctor"], env=self.env(), capture_output=True, text=True, timeout=30)
                text = proc.stdout + proc.stderr
                self.assertIn("llm.idle_timeout_seconds", text)
                self.assertIn(RANGE, text)
                self.assertIn("30 s", text)

    def test_doctor_shows_the_configured_idle_timeout(self):
        # The key name is configuration, not a secret: it must survive the secret-field filter on load.
        self.write_config(42)
        proc = subprocess.run([BIN, "doctor"], env=self.env(), capture_output=True, text=True, timeout=30)
        self.assertIn("LLM idle timeout: 42 s", proc.stdout)
        self.assertNotIn(RANGE, proc.stdout)


if __name__ == "__main__":
    unittest.main()
