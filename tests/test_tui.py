#!/usr/bin/env python3
"""The full-screen TUI in a pseudo-terminal: scripted keys, a written config, redirected config dir.

    python3 tests/test_tui.py             # binary: $OPENSURFACE_BIN or build/opensurface

Linux only (pty). Connector requests use a local fake HTTP server.
The dummy key value must never appear in the output or in the written file.
"""
import fcntl
import json
import os
import pty
import re
import select
import struct
import subprocess
import sys
import termios
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "host" / "tests"))
from fake_http_server import FakeServer  # noqa: E402

BIN = os.environ.get("OPENSURFACE_BIN", str(ROOT / "build" / "opensurface"))
KEY = "dummy-pty-test-value-not-a-secret"
DOWN = b"\x1b[B"
TAB = b"\t"
ENTER = b"\r"
ESC = b"\x1b"
BACKTAB = b"\x1b[Z"


def strip_ansi(text):
    return re.sub(r"\x1b\[[0-9;?]*[A-Za-z]", "", text)


class TuiCase(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.config_home = Path(self._tmp.name)
        (self.config_home / "opensurface").mkdir()

    def tearDown(self):
        self._tmp.cleanup()

    def env(self):
        env = {k: v for k, v in os.environ.items()
               if not k.startswith(("OPENSURFACE_", "LC_")) and not k.lower().endswith("_proxy")
               and k not in ("OPENROUTER_API_KEY", "NO_COLOR", "DISPLAY", "WAYLAND_DISPLAY")}
        env.update(XDG_CONFIG_HOME=str(self.config_home), LANG="C.UTF-8", TERM="xterm",
                   https_proxy="http://127.0.0.1:9", http_proxy="http://127.0.0.1:9",
                   OPENSURFACE_LLM_API_KEY=KEY)
        return env

    def drive(self, args, keys, cols=100, rows=30, wait=6.0, extra_env=None):
        """Run BIN in a pty of the given size, send each key chunk, return (exit, plain text)."""
        primary, replica = pty.openpty()
        fcntl.ioctl(replica, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        proc = subprocess.Popen([BIN, *args], env=self.env() | (extra_env or {}), stdin=replica, stdout=replica,
                                stderr=replica, close_fds=True)
        os.close(replica)
        out = b""

        def drain(timeout):
            nonlocal out
            end = time.time() + timeout
            while time.time() < end:
                ready, _, _ = select.select([primary], [], [], max(0.0, end - time.time()))
                if not ready:
                    break
                try:
                    chunk = os.read(primary, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                out += chunk

        try:
            drain(0.6)
            for chunk in keys:
                os.write(primary, chunk)
                drain(0.25)
            end = time.time() + wait
            while proc.poll() is None and time.time() < end:
                drain(0.3)
            if proc.poll() is None:
                proc.kill()
                self.fail(f"process did not exit; output so far: {strip_ansi(out.decode('utf-8', 'replace'))[-2000:]}")
            drain(0.3)
        finally:
            os.close(primary)
        text = out.decode("utf-8", "replace")
        self.assertNotIn(KEY, text)
        return proc.returncode, strip_ansi(text)

    def saved(self):
        path = self.config_home / "opensurface" / "config.json"
        if not path.exists():
            return None
        text = path.read_text(encoding="utf-8")
        self.assertNotIn(KEY, text)
        return json.loads(text)

    def test_modules_edits_tests_and_saves_a_connector_at_minimum_size(self):
        server = FakeServer().start()
        self.addCleanup(server.stop)
        url = server.base + "/rss-private?token=dummy-feed-value"
        keys = [DOWN + DOWN + ENTER + DOWN * 6 + TAB * 2 + ENTER,
                b"TEST_FEED_URL" + ENTER + BACKTAB + ENTER, TAB * 4 + ENTER,
                ESC, DOWN * 2 + ENTER * 3, b"q"]
        code, output = self.drive(["setup"], keys, cols=80, rows=24, extra_env={"TEST_FEED_URL": url})
        self.assertEqual(code, 0, output[-2000:])
        self.assertEqual(server.hits.get("/rss-private"), 1)
        self.assertIn("news connection: OK", output)
        self.assertNotIn(url, output)
        config = (self.config_home / "opensurface" / "connectors.json").read_text(encoding="utf-8")
        self.assertNotIn(url, config)
        saved = json.loads(config)["news"]
        self.assertTrue(saved["enabled"])
        self.assertEqual(saved["urlEnv"], "TEST_FEED_URL")

    def test_setup_tui_edits_the_model_and_saves_after_the_modal(self):
        # Overview -Down-> Provider; Tab x6 reaches the model field; edit it; Esc and
        # Down x3 reaches Review & Save; Enter opens the modal, Enter confirms, q quits.
        keys = [DOWN, TAB, TAB, TAB, TAB, TAB, TAB, ENTER]
        keys += [b"\x7f"] * 11  # gpt-4o-mini
        keys += [b"vendor/pty-model", ENTER, ESC, DOWN, DOWN, DOWN, ENTER, ENTER, ENTER, b"q"]
        code, text = self.drive(["setup"], keys)
        self.assertEqual(code, 0, text[-2000:])
        self.assertIn("OpenSurface - setup", text)
        self.assertIn("Review & Save", text)
        saved = self.saved()
        self.assertIsNotNone(saved)
        self.assertEqual(saved["llm"]["model"], "vendor/pty-model")
        self.assertEqual(saved["llm"]["url"], "https://api.openai.com/v1/chat/completions")

    def test_setup_tui_edits_the_idle_timeout_and_refuses_a_bad_value(self):
        # Provider screen: Tab x9 reaches the idle timeout field (after provider, URL, model, referer, title).
        # "0" is refused with the range in the log; then 45 is committed and saved after the modal.
        keys = [DOWN] + [TAB] * 9 + [ENTER, b"\x7f\x7f\x7f", b"0", ENTER]
        keys += [ENTER, b"\x7f\x7f\x7f", b"45", ENTER, ESC, DOWN, DOWN, DOWN, ENTER, ENTER, ENTER, b"q"]
        code, text = self.drive(["setup"], keys)
        self.assertEqual(code, 0, text[-2000:])
        self.assertIn("Idle timeout (s)", text)
        self.assertIn("a whole number of seconds from 1 to 600", text)
        saved = self.saved()
        self.assertIsNotNone(saved)
        self.assertEqual(saved["llm"]["idle_timeout_seconds"], 45)

    def test_setup_tui_quit_without_saving_writes_nothing(self):
        code, text = self.drive(["setup"], [b"q"])
        self.assertEqual(code, 1, text[-2000:])
        self.assertIsNone(self.saved())

    def test_setup_tui_ctrl_c_quits_without_saving(self):
        code, text = self.drive(["setup"], [b"\x03"])
        self.assertEqual(code, 1, text[-2000:])
        self.assertIsNone(self.saved())

    def test_setup_tui_sigterm_is_handled_and_restores_the_terminal(self):
        primary, replica = pty.openpty()
        fcntl.ioctl(replica, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 100, 0, 0))
        before = termios.tcgetattr(replica)
        proc = subprocess.Popen([BIN, "setup"], env=self.env(), stdin=replica, stdout=replica,
                                stderr=replica, close_fds=True)
        os.close(replica)
        try:
            time.sleep(1.0)
            while select.select([primary], [], [], 0)[0]:
                if not os.read(primary, 65536):
                    break
            proc.send_signal(15)  # SIGTERM: the TUI must restore and exit, not die by the signal
            self.assertEqual(proc.wait(timeout=6), 1)
            after = termios.tcgetattr(primary)
            self.assertEqual(after[3], before[3])  # lflags (ICANON/ECHO) restored
        finally:
            os.close(primary)
        self.assertIsNone(self.saved())

    def test_doctor_tui_shows_the_overview_and_quits(self):
        code, text = self.drive(["doctor"], [b"q"])
        self.assertEqual(code, 0, text[-2000:])
        self.assertIn("OpenSurface - doctor", text)
        self.assertIn("Doctor checks", text)
        self.assertIn("llm", text)

    def test_small_terminal_falls_back_to_the_line_wizard(self):
        # 40x10 is below 80x24: the line wizard runs (no alternate screen) and still saves.
        answers = "\n".join(["", "", "", "", "", "1", "1", "", "", "", "", "1"]) + "\n"  # ... model, idle timeout, confirm ...
        code, text = self.drive(["setup"], [answers.encode()], cols=40, rows=10)
        self.assertEqual(code, 0, text[-2000:])
        self.assertIn("Step 1/4", text)
        self.assertIsNotNone(self.saved())


if __name__ == "__main__":
    unittest.main()
