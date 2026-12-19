#!/usr/bin/env python3
"""End-to-end tests of `opensurface "<request>" --live`, `run` and `pin` against a local fake LLM.

    python3 tests/test_live.py            # binary: build/opensurface (or $OPENSURFACE_BIN)

No real network call. Linux only: it starts its own Xvfb and clicks with XTest (ctypes); skipped
when Xvfb or libXtst is missing. Only processes started here are stopped.
"""
import ctypes
import ctypes.util
import json
import os
import queue
import shutil
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from scripted_sse_server import Raw, ScriptedServer, content, sse  # noqa: E402
from test_transport import FAKE_CURL, OR_KEY, OR_URL  # noqa: E402

try:
    from PIL import ImageGrab
except ImportError:
    ImageGrab = None

BIN = os.environ.get("OPENSURFACE_BIN", str(ROOT / "build" / "opensurface"))
FIXTURES_LIB = str(ROOT / "fixtures" / "upstream-1.0" / "library.json")
KEY = "sk-test-SENTINEL-live-52c1"
XTST = ctypes.util.find_library("Xtst")
CAN_RUN = bool(shutil.which("Xvfb") and XTST and ctypes.util.find_library("X11"))

# The --live window is opened at (60, 60), 720x560, with its own title bar.
WINDOW_X, WINDOW_Y = 60, 60


class Display:
    """A private Xvfb server and the XTest calls used to click in it."""

    def __init__(self):
        self.x11 = ctypes.CDLL(ctypes.util.find_library("X11"))
        self.xtst = ctypes.CDLL(XTST)
        self.x11.XOpenDisplay.restype = ctypes.c_void_p
        self.x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        self.x11.XFlush.argtypes = [ctypes.c_void_p]
        self.x11.XCloseDisplay.argtypes = [ctypes.c_void_p]
        self.xtst.XTestFakeMotionEvent.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_int, ctypes.c_int,
                                                   ctypes.c_ulong]
        self.xtst.XTestFakeButtonEvent.argtypes = [ctypes.c_void_p, ctypes.c_uint, ctypes.c_int, ctypes.c_ulong]
        # An explicit free number, and readiness read from a connection: under WSLg /tmp/.X11-unix is
        # read-only, so `-displayfd` never answers and no socket file appears.
        number = next(n for n in range(120, 200) if not os.path.exists(f"/tmp/.X{n}-lock"))
        self.name = f":{number}"
        self.server = subprocess.Popen(["Xvfb", self.name, "-screen", "0", "1280x800x24"],
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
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
        self.xtst.XTestFakeButtonEvent(self.dpy, 1, 1, 0)
        self.xtst.XTestFakeButtonEvent(self.dpy, 1, 0, 0)
        self.x11.XFlush(self.dpy)

    def close(self):
        if self.dpy:
            self.x11.XCloseDisplay(self.dpy)
        self.server.terminate()
        self.server.wait(timeout=10)


class Process:
    """The binary under test, with its output lines readable while it runs."""

    def __init__(self, args, env):
        self.proc = subprocess.Popen([BIN, *args], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                     text=True)
        self.lines = queue.Queue()
        self.output = []
        self.readers = [threading.Thread(target=self._read, args=(s,), daemon=True)
                        for s in (self.proc.stdout, self.proc.stderr)]
        for reader in self.readers:
            reader.start()

    def _read(self, stream):
        for line in stream:
            self.output.append(line)
            self.lines.put(line)

    def wait_for(self, needle, timeout=30):
        end = time.time() + timeout
        while time.time() < end:
            try:
                line = self.lines.get(timeout=0.1)
            except queue.Empty:
                if self.proc.poll() is not None and self.lines.empty():
                    break
                continue
            if needle in line:
                return line
        raise AssertionError(f"{needle!r} not printed; output:\n{''.join(self.output)}")

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
        self.proc.wait(timeout=10)
        for reader in self.readers:
            reader.join(timeout=5)
        self.proc.stdout.close()
        self.proc.stderr.close()
        return "".join(self.output)


@unittest.skipUnless(CAN_RUN, "Xvfb or libXtst is missing")
class GuiCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.display = Display()

    @classmethod
    def tearDownClass(cls):
        cls.display.close()

    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.config = Path(self._tmp.name)
        self.widgets = self.config / "opensurface" / "widgets"
        self.widgets.mkdir(parents=True)
        self.processes = []

    def tearDown(self):
        for process in self.processes:
            process.stop()
        self._tmp.cleanup()

    def env(self, url=None):
        env = {k: v for k, v in os.environ.items()
               if not k.startswith("OPENSURFACE_") and not k.lower().endswith("_proxy")
               and k not in ("WAYLAND_DISPLAY", "OPENROUTER_API_KEY")}
        env.update(DISPLAY=self.display.name, FLTK_BACKEND="x11", XDG_CONFIG_HOME=str(self.config),
                   NO_PROXY="127.0.0.1", OPENSURFACE_SCALE="1", OPENSURFACE_SYSTEM_FRAME="0",
                   OPENSURFACE_LLM_API_KEY=KEY)
        if url:
            env["OPENSURFACE_LLM_API_URL"] = url
        return env

    def start(self, args, url=None):
        process = Process(args, self.env(url))
        self.processes.append(process)
        return process

    def click_until(self, done):
        """Clicks down the left edge of the window until `done()`: no pixel position is assumed."""
        for y in range(WINDOW_Y + 40, WINDOW_Y + 400, 6):
            for x in (WINDOW_X + 40, WINDOW_X + 70):
                self.display.click(x, y)
                end = time.monotonic() + 0.075
                while time.monotonic() < end:
                    if done():
                        return
                    time.sleep(0.015)
        self.fail("no click reached the button")


class Live(GuiCase):
    def test_generated_todo_mutations_write_to_the_real_store(self):
        data_dir = self.config / "opensurface"
        (data_dir / "connectors.json").write_text('{"todo":{"enabled":true}}', encoding="utf-8")
        store = data_dir / "todo.json"
        program = '''$text = "Prepare the report"
items = Query("todo.list", {}, {count: 0, items: [], doneCount: 0})
addTask = Mutation("todo.add", {text: $text})
toggleTask = Mutation("todo.toggle", {id: items.items[0].id})
removeTask = Mutation("todo.remove", {id: items.items[0].id})
root = Stack([items.count == 0 ? add : (items.doneCount == 0 ? toggle : remove)])
add = Button("Add", Action([@Run(addTask), @Run(items)]))
toggle = Button("Toggle", Action([@Run(toggleTask), @Run(items)]))
remove = Button("Remove", Action([@Run(removeTask), @Run(items)]))
'''

        def saved_items():
            return json.loads(store.read_text(encoding="utf-8"))["items"] if store.exists() else []

        with ScriptedServer([program], KEY) as server:
            live = self.start(["Build a to-do list", "--live"], server.url)
            live.wait_for("reply finished (code 0")
            prompt = server.requests[0]["messages"][0]["content"]
            for name in ("add", "toggle", "remove"):
                self.assertRegex(prompt, rf"- todo\.{name}\(.*\) \[Mutation\]")
            self.click_until(lambda: len(saved_items()) == 1)
            self.assertEqual(saved_items(), [{"id": 1, "text": "Prepare the report", "done": False}])
            self.click_until(lambda: any(task["done"] for task in saved_items()))
            self.click_until(lambda: saved_items() == [])
            self.assertEqual(len(server.requests), 1)

    def test_two_turn_conversation_with_the_default_library(self):
        first = ('```openui\n$city = "Lyon"\nroot = Stack([go, c])\n'
                 'go = Button("Next step", Action([@ToAssistant("Next step", "from the button")]))\n'
                 'c = TextContent("City: " + $city)\n```\n')
        second = 'root = Stack([t])\nt = TextContent("Second screen")\n'
        with ScriptedServer([first, second], KEY) as server:
            live = self.start(["plan a trip", "--live"], server.url)
            live.wait_for("reply finished (code 0")
            self.click_until(lambda: len(server.requests) >= 2)
            live.wait_for("reply finished (code 0")
            output = live.stop()
        self.assertEqual(len(server.requests), 2)
        one, two = (r["messages"] for r in server.requests)
        self.assertEqual([m["role"] for m in one], ["system", "user"])
        self.assertIn("TextContent(", one[0]["content"])  # the upstream library
        self.assertIn("@ToAssistant(", one[0]["content"])
        self.assertEqual([m["role"] for m in two], ["system", "user", "assistant", "user"])
        self.assertEqual(two[0]["content"], one[0]["content"])
        self.assertEqual(two[1]["content"], "plan a trip")
        self.assertEqual(two[2]["content"], first)
        turn = two[3]["content"]
        self.assertTrue(turn.startswith('Next step\ncontext and form values = ["User clicked: Next step"'), turn)
        self.assertIn('"$city":"Lyon"', turn)
        self.assertIn('"from the button"', turn)
        for request in server.requests:
            self.assertTrue(request["authorized"])
            self.assertFalse(request["key_in_argv"])
            self.assertNotIn(KEY, json.dumps(request["messages"]))
        self.assertNotIn(KEY, output + server.log.getvalue())

    def test_an_error_is_sent_back_once_then_corrected(self):
        bad = ']]>openui:content\nroot = Stack([t, missing])\nt = TextContent("Draft")\n'
        good = 'root = Stack([t])\nt = TextContent("Fixed")\n'
        with ScriptedServer([bad, good, "root = Stack([])"], KEY) as server:
            live = self.start(["show a status", "--live"], server.url)
            live.wait_for("asking for a correction")
            live.wait_for("reply finished (code 0")
            time.sleep(0.5)
            output = live.stop()
        self.assertEqual(len(server.requests), 2)
        retry = server.requests[1]["messages"]
        self.assertEqual([m["role"] for m in retry], ["system", "user", "assistant", "user"])
        self.assertIn("unresolved-reference", retry[3]["content"])
        self.assertNotIn("]]>openui:", json.dumps(retry))
        self.assertNotIn("errors left in the answer", output)

    def test_library_option_selects_the_fixtures_library(self):
        with ScriptedServer(['root = Stack([Text("Hello", "heading")])'], KEY) as server:
            live = self.start(["say hello", "--live", "--library", FIXTURES_LIB], server.url)
            line = live.wait_for("reply finished (code 0")
            output = live.stop()
        system = server.requests[0]["messages"][0]["content"]
        self.assertIn("Metric(label: string, value: number)", system)
        self.assertNotIn("TextContent(", system)
        self.assertNotIn("0 visible", line)
        self.assertNotIn("errors left", output)


class LiveErrors(GuiCase):
    def finished(self, url):
        live = self.start(["say hello", "--live"], url)
        live.proc.wait(timeout=30)
        return live.proc.returncode, live.stop()

    def test_a_refused_first_request_ends_with_the_reason(self):
        reply = Raw(429, '{"error": {"message": "Rate limit exceeded"}}',
                    [("Content-Type", "application/json"), ("Retry-After", "12")])
        with ScriptedServer([reply], KEY) as server:
            code, output = self.finished(server.url)
        self.assertEqual(code, 6, output)
        self.assertIn("HTTP 429", output)
        self.assertIn("retry after 12 s", output)

    def test_an_error_in_the_first_stream_ends_with_the_reason(self):
        body = sse(content('root = Stack([t])\nt = TextContent("Half")\n'),
                   {"error": {"code": "server_error", "message": "Provider disconnected"}}, "data: [DONE]")
        with ScriptedServer([Raw(200, body)], KEY) as server:
            code, output = self.finished(server.url)
        self.assertEqual(code, 6, output)
        self.assertIn("Provider disconnected", output)
        self.assertIn("partial answer was discarded", output)

    def test_live_opens_with_the_openrouter_key_alone(self):
        tools = self.config / "bin"
        tools.mkdir()
        log = self.config / "curl.log"
        curl = tools / "curl"
        curl.write_text(FAKE_CURL.format(python=sys.executable, log=str(log)), encoding="utf-8")
        curl.chmod(0o755)
        env = self.env(OR_URL)
        del env["OPENSURFACE_LLM_API_KEY"]
        env.update(OPENROUTER_API_KEY=OR_KEY, PATH=f"{tools}{os.pathsep}{env['PATH']}",
                   https_proxy="http://127.0.0.1:9")  # no real service even if the real curl ran
        live = Process(["say hello", "--live", "--library", FIXTURES_LIB], env)
        self.processes.append(live)
        live.wait_for("reply finished (code 0")
        output = live.stop()
        self.assertIn(f"Bearer {OR_KEY}", log.read_text(encoding="utf-8"))
        self.assertNotIn(OR_KEY, output)


class Configuration(GuiCase):
    AGENDA = ("BEGIN:VCALENDAR\r\nVERSION:2.0\r\n" + "".join(
        f"BEGIN:VEVENT\r\nDTSTART:2099010{d}T090000Z\r\nDTEND:2099010{d}T100000Z\r\nSUMMARY:Event {d}\r\n"
        "END:VEVENT\r\n" for d in (1, 2, 3)) + "END:VCALENDAR\r\n")
    AGENDA_WIDGET = ('m = Query("calendar.next", {}, {events: []})\n'
                     'root = Stack([t, list])\nt = TextContent("Agenda")\n'
                     'list = Stack(@Each(m.events, "e", TextContent(e.summary)))\n')

    def configure(self, **sections):
        (self.config / "opensurface" / "config.json").write_text(json.dumps(sections), encoding="utf-8")

    def visible_texts(self, path):
        run = self.start(["run", str(path)])
        line = run.wait_for("opensurface run:")
        run.stop()
        return int(line.split("(")[1].split()[0])

    def test_run_reads_the_calendar_from_the_configuration(self):
        path = self.widgets / "agenda.owidget"
        path.write_text(json.dumps({"version": 1, "name": "agenda", "prompt": "", "source": self.AGENDA_WIDGET,
                                    "state": {}, "libraryId": "openui-default"}), encoding="utf-8")
        without = self.visible_texts(path)
        ics = self.config / "agenda.ics"
        ics.write_bytes(self.AGENDA.encode())
        self.configure(tools={"calendar": True}, calendar={"icsPath": str(ics)})
        self.assertEqual(self.visible_texts(path), without + 3)

    def test_pin_records_the_configured_theme_and_the_library(self):
        source = self.config / "note.oui"
        source.write_text('root = Stack([t])\nt = TextContent("Note")\n', encoding="utf-8")
        self.configure(display={"theme": "light"})
        # The detached window inherits the outputs: a file, not a pipe that would stay open.
        log = self.config / "pin.log"
        with log.open("w") as out:
            pin = subprocess.run([BIN, "pin", str(source)], env=self.env(), stdout=out, stderr=out, timeout=30)
        printed = log.read_text(encoding="utf-8")
        self.assertEqual(pin.returncode, 0, printed)
        # `pin` detaches the window: stop exactly the process it says it started.
        os.kill(int(printed.rsplit("(pid ", 1)[1].split(")")[0]), signal.SIGTERM)
        saved = json.loads((self.widgets / "note.owidget").read_text(encoding="utf-8"))
        self.assertEqual((saved["theme"], saved["libraryId"]), ("light", "openui-default"))

    @unittest.skipUnless(shutil.which("xwininfo"), "xwininfo is missing")
    def test_pin_opens_the_todo_example_with_its_library(self):
        source = ROOT / "examples" / "widgets" / "06-todo.owidget"
        (self.config / "opensurface" / "connectors.json").write_text('{"todo":{"enabled":true}}', encoding="utf-8")
        log = self.config / "pin-todo.log"
        with log.open("w") as out:
            pin = subprocess.run([BIN, "pin", str(source)], env=self.env(), stdout=out, stderr=out, timeout=30)
        printed = log.read_text(encoding="utf-8")
        self.assertEqual(pin.returncode, 0, printed)
        pid = int(printed.rsplit("(pid ", 1)[1].split(")")[0])
        self.addCleanup(os.kill, pid, signal.SIGTERM)
        deadline = time.monotonic() + 10
        while time.monotonic() < deadline:
            window = subprocess.run(["xwininfo", "-name", "06-todo"], env=self.env(), capture_output=True,
                                    text=True, timeout=2)
            if window.returncode == 0 and "Map State: IsViewable" in window.stdout:
                break
            time.sleep(0.05)
        else:
            self.fail("pin did not map the todo window")
        saved = json.loads((self.widgets / source.name).read_text(encoding="utf-8"))
        self.assertEqual(saved["libraryId"], "openui-default")
        self.assertEqual(saved["source"], json.loads(source.read_text(encoding="utf-8"))["source"])


@unittest.skipUnless(ImageGrab, "Pillow is missing")
class Reload(GuiCase):
    """An open `run` window shows what `edit` wrote, without being relaunched."""

    BEFORE = 'root = Stack([a])\na = TextContent("Before the edit")\n'
    AFTER = 'a = TextContent("After the edit, a different and longer line")'

    def grab(self):
        return ImageGrab.grab(bbox=(WINDOW_X, WINDOW_Y, WINDOW_X + 500, WINDOW_Y + 300),
                              xdisplay=self.display.name).tobytes()

    def settled(self):
        """The pixels of the window once two grabs in a row agree."""
        previous = self.grab()
        for _ in range(50):
            time.sleep(0.2)
            current = self.grab()
            if current == previous:
                return current
            previous = current
        self.fail("the window never stopped changing")

    def test_an_open_window_reloads_the_widget_that_edit_rewrote(self):
        path = self.widgets / "note.owidget"
        path.write_text(json.dumps({"version": 1, "name": "note", "prompt": "", "source": self.BEFORE,
                                    "state": {}, "libraryId": "openui-default",
                                    "window": {"x": WINDOW_X, "y": WINDOW_Y, "w": 500, "h": 300}}),
                        encoding="utf-8")
        window = self.start(["run", str(path)])
        window.wait_for("opensurface run:")
        time.sleep(0.5)
        before = self.settled()
        time.sleep(1.5)  # longer than the one second watch: nothing moves without an edit
        self.assertEqual(self.grab(), before)

        with ScriptedServer([self.AFTER], KEY) as server:
            edit = subprocess.run([BIN, "edit", "note", "change the text"], env=self.env(server.url),
                                  capture_output=True, text=True, timeout=30)
        self.assertEqual(edit.returncode, 0, edit.stderr)
        end = time.time() + 5
        while self.grab() == before:
            self.assertLess(time.time(), end, "the open window did not change after the edit")
            time.sleep(0.1)
        reloaded = self.settled()
        self.assertIsNone(window.proc.poll())
        window.stop()

        # Not just "something moved": the same pixels as a window opened on the new file.
        fresh = self.start(["run", str(path)])
        fresh.wait_for("opensurface run:")
        time.sleep(0.5)
        self.assertEqual(self.settled(), reloaded)


if __name__ == "__main__":
    unittest.main()
