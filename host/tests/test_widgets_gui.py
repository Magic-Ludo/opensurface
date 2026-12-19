#!/usr/bin/env python3
"""The todo and notepad example widgets, clicked and typed into on a private Xvfb with XTest.

    python3 host/tests/test_widgets_gui.py       # binaries: build/opensurface, build/connectors

No network (the connectors used here are the local stores). Linux only; skipped when Xvfb or libXtst is
missing. The click coordinates assume the default theme and fonts of the machine that runs it (the
window opens at 60,60); every step is verified on disk, so a layout change fails with a clear message.
Only processes started here are stopped.
"""
import ctypes
import ctypes.util
import json
import os
import shutil
import subprocess
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent.parent
OPENSURFACE = os.environ.get("OPENSURFACE_BIN", str(ROOT / "build" / "opensurface"))
CONNECTORS = os.environ.get("OPENSURFACE_CONNECTORS", str(ROOT / "build" / "connectors"))
XTST = ctypes.util.find_library("Xtst")
X11 = ctypes.util.find_library("X11")
CAN_RUN = bool(shutil.which("Xvfb") and XTST and X11)


class Display:
    def __init__(self):
        self.x11 = ctypes.CDLL(X11)
        self.xtst = ctypes.CDLL(XTST)
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        self.x11.XFlush.argtypes = [ctypes.c_void_p]
        self.x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.x11.XKeysymToKeycode.restype = ctypes.c_ubyte
        self.x11.XKeysymToKeycode.argtypes = [ctypes.c_void_p, ctypes.c_ulong]
        self.xtst.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int, ctypes.c_ulong]
        self.xtst.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        self.xtst.XTestFakeKeyEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        number = next(n for n in range(120, 200) if not os.path.exists(f"/tmp/.X{n}-lock"))
        self.name = f":{number}"
        self.server = subprocess.Popen(["Xvfb", self.name, "-screen", "0", "1280x800x24"], stdout=subprocess.DEVNULL,
                                       stderr=subprocess.DEVNULL)
        end = time.time() + 20
        self.dpy = None
        while not self.dpy:
            if self.server.poll() is not None or time.time() > end:
                self.close()
                raise RuntimeError(f"Xvfb did not start on {self.name}")
            time.sleep(0.1)
            self.dpy = self.x11.XOpenDisplay(self.name.encode())

    def click(self, x, y):
        self.xtst.XTestFakeMotionEvent(self.dpy, -1, x, y, 0)
        self.x11.XFlush(self.dpy)
        time.sleep(0.15)
        self.xtst.XTestFakeButtonEvent(self.dpy, 1, 1, 0)
        self.xtst.XTestFakeButtonEvent(self.dpy, 1, 0, 0)
        self.x11.XFlush(self.dpy)
        time.sleep(0.3)

    def type(self, text):
        for ch in text:
            code = self.x11.XKeysymToKeycode(self.dpy, ord(ch))
            self.xtst.XTestFakeKeyEvent(self.dpy, code, 1, 0)
            self.xtst.XTestFakeKeyEvent(self.dpy, code, 0, 0)
            self.x11.XFlush(self.dpy)
            time.sleep(0.05)
        time.sleep(0.2)

    def close(self):
        if self.dpy:
            self.x11.XCloseDisplay(self.dpy)
        self.server.terminate()
        self.server.wait(timeout=10)


@unittest.skipUnless(CAN_RUN, "Xvfb or libXtst is missing")
class WidgetGui(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.display = Display()

    @classmethod
    def tearDownClass(cls):
        cls.display.close()

    def setUp(self):
        self.home = tempfile.TemporaryDirectory()
        self.addCleanup(self.home.cleanup)
        self.cfg = Path(self.home.name) / "opensurface"
        self.cfg.mkdir()
        self.env = {k: v for k, v in os.environ.items() if k not in ("WAYLAND_DISPLAY", "OPENSURFACE_LLM_API_KEY")}
        self.env.update(XDG_CONFIG_HOME=self.home.name, HOME=self.home.name, DISPLAY=self.display.name, FLTK_BACKEND="x11")
        for module in ("todo", "notes"):
            self.connectors("enable", module)

    def connectors(self, *args):
        return subprocess.run([CONNECTORS, "--config-dir", str(self.cfg), *args], env=self.env, capture_output=True, text=True,
                              timeout=30)

    def open_widget(self, name):
        proc = subprocess.Popen([OPENSURFACE, "run", str(ROOT / "examples" / "widgets" / (name + ".owidget"))], env=self.env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.addCleanup(self.stop, proc)
        line = proc.stdout.readline()
        self.assertIn("opensurface run:", line)
        time.sleep(1.5)  # first draw and the first query round
        return proc

    @staticmethod
    def stop(proc):
        if proc.poll() is None:
            proc.terminate()
        proc.wait(timeout=10)
        proc.stdout.close()

    def wait_for(self, what, predicate, seconds=12):
        end = time.time() + seconds
        while time.time() < end:
            try:
                if predicate():
                    return
            except (OSError, ValueError, KeyError):
                pass
            time.sleep(0.2)
        self.fail(what)

    def todos(self):
        return json.loads((self.cfg / "todo.json").read_text(encoding="utf-8"))["items"]

    def test_todo_widget_adds_ticks_and_deletes(self):
        self.connectors("call", "todo.add", json.dumps({"text": "buy milk"}))
        self.open_widget("06-todo")
        d = self.display
        d.click(270, 153)  # the "New task" field
        d.type("walk dog")
        d.click(107, 193)  # Add
        self.wait_for("Add did not store the typed task", lambda: any(t["text"] == "walk dog" for t in self.todos()))
        self.assertEqual([t["text"] for t in self.todos()], ["buy milk", "walk dog"])
        self.assertFalse(any(t["done"] for t in self.todos()))
        # Column positions follow the text widths, so the order matters: Delete (second row, no tick text
        # yet) first, then Done on the remaining row.
        d.click(370, 287)  # Delete on the second row
        self.wait_for("Delete did not remove the second task", lambda: [t["text"] for t in self.todos()] == ["buy milk"])
        d.click(243, 259)  # Done on the first row
        self.wait_for("Done did not tick the first task", lambda: self.todos()[0]["done"] is True)

    def test_notepad_widget_saves_the_typed_text(self):
        self.open_widget("07-notepad")
        d = self.display
        d.click(250, 280)  # the text area
        d.type("hello note")
        d.click(256, 366)  # Save
        self.wait_for("Save did not store the typed text",
                      lambda: json.loads((self.cfg / "notes.json").read_text(encoding="utf-8"))["text"] == "hello note")


if __name__ == "__main__":
    unittest.main(verbosity=2)
