#!/usr/bin/env python3
"""End-to-end tests of `opensurface edit` against a local fake LLM (no real network call).

    python3 tests/test_edit.py            # binary: build/opensurface (or $OPENSURFACE_BIN)

No display needed: `edit` and `list` open no window. Linux only (/proc).
"""
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from scripted_sse_server import ScriptedServer  # noqa: E402

BIN = os.environ.get("OPENSURFACE_BIN", str(ROOT / "build" / "opensurface"))
LIB = str(ROOT / "fixtures" / "upstream-1.0" / "library.json")
DEFAULT_LIB = json.loads((ROOT / "libraries" / "openui-default.library.json").read_text(encoding="utf-8"))
KEY = "sk-test-SENTINEL-7f3a91c2"

SOURCE = 'root = Stack([a, b])\na = Text("Alpha")\nb = Text("Beta")'


class EditCase(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.config = Path(self._tmp.name)
        self.widgets = self.config / "opensurface" / "widgets"
        self.widgets.mkdir(parents=True)

    def tearDown(self):
        self._tmp.cleanup()

    # ── helpers ───────────────────────────────────────────────────────────────
    def pin(self, name="demo", source=SOURCE, state=None):
        path = self.widgets / f"{name}.owidget"
        path.write_text(json.dumps({
            "version": 1, "name": name, "prompt": "original request", "source": source,
            "state": state or {}, "theme": "light",
            "window": {"x": 12, "y": 34, "w": 500, "h": 300, "pinned": True},
            "libraryId": "fixtures",
        }, indent=2), encoding="utf-8")
        return path

    def env(self, url=None, key=KEY):
        env = {k: v for k, v in os.environ.items()
               if not k.startswith("OPENSURFACE_") and not k.lower().endswith("_proxy")}
        env["XDG_CONFIG_HOME"] = str(self.config)
        env["NO_PROXY"] = "127.0.0.1"
        if url:
            env["OPENSURFACE_LLM_API_URL"] = url
        if key is not None:
            env["OPENSURFACE_LLM_API_KEY"] = key
        return env

    def run_bin(self, args, **env):
        return subprocess.run([BIN, *args, "--lib", LIB], env=self.env(**env), capture_output=True,
                              text=True, timeout=60)

    def edit(self, replies, name="demo", instruction="change something", key=KEY):
        with ScriptedServer(replies, KEY) as server:
            proc = self.run_bin(["edit", name, instruction], url=server.url, key=key)
        return proc, server

    def files(self):
        return sorted(p.name for p in self.widgets.iterdir())

    def source(self, name="demo"):
        return json.loads((self.widgets / f"{name}.owidget").read_text(encoding="utf-8"))["source"]

    def assert_untouched(self, path, before):
        self.assertEqual(path.read_bytes(), before)
        self.assertEqual(self.files(), ["demo.owidget"])


class Patch(EditCase):
    def test_valid_patch_is_merged_and_saved_with_a_backup(self):
        path = self.pin()
        before = path.read_bytes()
        proc, server = self.edit(['a = Text("Gamma")\nroot = Stack([a, b, c])\nc = Tag("new", "green")'],
                                 instruction="add a tag")
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(self.source(), 'root = Stack([a, b, c])\na = Text("Gamma")\nb = Text("Beta")\n'
                                        'c = Tag("new", "green")')
        self.assertEqual((self.widgets / "demo.owidget.bak").read_bytes(), before)
        self.assertEqual(self.files(), ["demo.owidget", "demo.owidget.bak"])
        saved = json.loads(path.read_text(encoding="utf-8"))
        self.assertEqual((saved["prompt"], saved["theme"], saved["window"]["x"], saved["window"]["pinned"]),
                         ("original request", "light", 12, True))
        self.assertEqual(len(server.requests), 1)
        system, user = server.requests[0]["messages"]
        self.assertEqual((system["role"], user["role"]), ("system", "user"))
        self.assertIn("PATCH", system["content"])
        self.assertIn(SOURCE, user["content"])
        self.assertIn("add a tag", user["content"])
        self.assertEqual(self.run_bin(["list"]).stdout.splitlines()[-1], "1 pinned widget(s)")
        self.assertIn(f"demo updated (previous version: {path}.bak)", proc.stdout)
        # `run` watches its file (tests/test_live.py proves it): the message must not claim otherwise.
        self.assertIn("an open window of this widget reloads it within about a second", proc.stdout)
        self.assertIn(f"if none is open: opensurface run {path}", proc.stdout)
        self.assertNotIn("not reloaded", proc.stdout)

    def test_null_deletes_a_statement_and_fenced_prose_is_ignored(self):
        self.pin()
        proc, _ = self.edit(["Here is the patch:\n```openui\nroot = Stack([a])\nb = null\n```\nHave a nice day."])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(self.source(), 'root = Stack([a])\na = Text("Alpha")')

    def test_second_edit_keeps_a_single_backup_of_the_previous_version(self):
        path = self.pin()
        self.assertEqual(self.edit(['a = Text("one")'])[0].returncode, 0)
        first = path.read_bytes()
        self.assertEqual(self.edit(['a = Text("two")'])[0].returncode, 0)
        self.assertEqual((self.widgets / "demo.owidget.bak").read_bytes(), first)
        self.assertEqual(self.files(), ["demo.owidget", "demo.owidget.bak"])

    def test_redeclared_state_drops_the_saved_value(self):
        src = '$a = "1"\n$b = "2"\nroot = Stack([Input("a", "A", $a), Input("b", "B", $b)])'
        path = self.pin(source=src, state={"$a": "typed", "b": "kept"})
        proc, _ = self.edit(['$a = "9"'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(json.loads(path.read_text())["state"], {"b": "kept"})


class Repair(EditCase):
    def test_invalid_reply_is_repaired_once_with_error_codes_only(self):
        self.pin()
        bad = 'a = Txt("SECRETVALUE")\nroot = Stack([a, b, zz])'
        proc, server = self.edit([bad, 'a = Text("repaired")'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn('a = Text("repaired")', self.source())
        self.assertEqual(len(server.requests), 2)
        retry = server.requests[1]["messages"]
        self.assertEqual([m["role"] for m in retry], ["system", "user", "assistant", "user"])
        self.assertIn(SOURCE, retry[1]["content"])
        self.assertEqual(retry[2]["content"], bad)
        report = retry[3]["content"]  # the structured errors (language.md 8.3)
        self.assertIn("unknown-component", report)
        self.assertIn("unresolved-reference", report)
        self.assertNotIn("SECRETVALUE", report)
        self.assertNotIn("SECRETVALUE", proc.stdout + proc.stderr)

    def test_two_invalid_replies_fail_without_writing(self):
        path = self.pin()
        before = path.read_bytes()
        proc, server = self.edit(['a = Txt("x")', 'a = Txt("y")', 'a = Text("never requested")'])
        self.assertEqual(proc.returncode, 1)
        self.assertEqual(len(server.requests), 2)
        self.assertIn("unknown-component", proc.stderr)
        self.assertIn("nothing was written", proc.stderr)
        self.assert_untouched(path, before)


class Refused(EditCase):
    def refused(self, reply, code, source=SOURCE):
        path = self.pin(source=source)
        before = path.read_bytes()
        proc, server = self.edit([reply, reply])
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn(code, proc.stderr)
        self.assertEqual(len(server.requests), 2)
        self.assert_untouched(path, before)

    def test_patch_that_breaks_the_widget(self):
        self.refused("b = null", "unresolved-reference")

    def test_patch_that_removes_the_root(self):
        self.refused("root = null", "no-root")

    def test_prose_only_reply_is_not_a_success(self):
        self.refused("Sorry, I cannot do that.", "empty-patch")

    def test_truncated_patch(self):
        self.refused('a = Text("cut in the mid', "incomplete")

    def test_truncated_statement_that_the_merge_would_drop(self):
        # "c" is not referenced yet: the merge would drop it and the program would look healthy.
        self.refused('a = Text("fresh")\nc = Text("cut in the mid', "incomplete")

    def test_patch_that_changes_nothing(self):
        self.refused('a = Text("Alpha")', "no-change")

    def test_orphan_left_by_a_program_without_root_reference(self):
        self.refused('root = null\npage = Stack([a, b])\nz = Text("alone")', "orphan-statement")


class Queries(EditCase):
    def test_query_on_a_host_tool_is_accepted(self):
        self.pin()
        proc, _ = self.edit(['m = Query("system.memory", {}, {percent: 0}, 2)\n'
                             'a = Metric("Memory %", m.percent)'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertIn('Query("system.memory"', self.source())

    def test_query_or_mutation_on_an_unknown_tool_is_refused(self):
        for statement in ['m = Query("shell.exec", {}, {percent: 0})\na = Metric("x", m.percent)',
                          'm = Mutation("files.delete", {})']:
            path = self.pin()
            before = path.read_bytes()
            proc, _ = self.edit([statement, statement])
            self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
            self.assertIn("tool-not-found", proc.stderr)
            self.assert_untouched(path, before)


class KeyAndTransport(EditCase):
    def test_missing_key_makes_no_call_and_writes_nothing(self):
        path = self.pin()
        before = path.read_bytes()
        proc, server = self.edit(['a = Text("x")'], key=None)
        self.assertEqual(proc.returncode, 3)
        self.assertIn("OPENSURFACE_LLM_API_KEY", proc.stderr)
        self.assertEqual(server.requests, [])
        self.assert_untouched(path, before)

    def test_key_is_sent_but_never_in_argv_output_or_files(self):
        self.pin()
        proc, server = self.edit(['a = Txt("x")', 'a = Text("ok")'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        for request in server.requests:
            self.assertTrue(request["authorized"])
            self.assertTrue(request["curl_seen"], "curl not found in /proc: the check proves nothing")
            self.assertFalse(request["key_in_argv"])
            self.assertNotIn(KEY, json.dumps(request["messages"]))
        self.assertNotIn(KEY, proc.stdout + proc.stderr + server.log.getvalue())
        for path in self.widgets.iterdir():
            self.assertNotIn(KEY, path.read_text(encoding="utf-8"))

    def test_remote_http_url_is_refused_and_writes_nothing(self):
        path = self.pin()
        before = path.read_bytes()
        proc = self.run_bin(["edit", "demo", "change"], url="http://api.example.com/v1/chat/completions")
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        self.assertIn("api.example.com", proc.stderr)
        self.assertNotIn(KEY, proc.stdout + proc.stderr)
        self.assert_untouched(path, before)

    def test_url_with_embedded_credentials_is_refused_without_leaking_them(self):
        path = self.pin()
        before = path.read_bytes()
        proc = self.run_bin(["edit", "demo", "change"],
                            url="https://user:dummy-url-password@api.example.com/v1")
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        self.assertIn("api.example.com", proc.stderr)
        self.assertNotIn("dummy-url-password", proc.stdout + proc.stderr)
        self.assertNotIn(KEY, proc.stdout + proc.stderr)
        self.assert_untouched(path, before)

    def test_remote_http_url_in_config_is_refused_and_writes_nothing(self):
        path = self.pin()
        before = path.read_bytes()
        (self.config / "opensurface" / "config.json").write_text(
            json.dumps({"llm": {"url": "http://api.example.com/v1/chat/completions", "model": "m"}}),
            encoding="utf-8")
        proc = self.run_bin(["edit", "demo", "change"])
        self.assertEqual(proc.returncode, 3, proc.stdout + proc.stderr)
        self.assertIn("api.example.com", proc.stderr)
        self.assertNotIn(KEY, proc.stdout + proc.stderr)
        self.assert_untouched(path, before)

    def test_http_error_writes_nothing_and_is_not_retried(self):
        path = self.pin()
        before = path.read_bytes()
        proc, server = self.edit([None, 'a = Text("x")'])
        self.assertNotEqual(proc.returncode, 0)
        self.assertEqual(len(server.requests), 1)
        self.assert_untouched(path, before)

    def test_unknown_or_unsafe_widget_name_makes_no_call(self):
        self.pin()
        for name in ["absent", "../demo"]:
            proc, server = self.edit(['a = Text("x")'], name=name)
            self.assertEqual(proc.returncode, 2, name)
            self.assertEqual(server.requests, [], name)

    def test_missing_instruction_prints_usage(self):
        proc = self.run_bin(["edit", "demo"])
        self.assertEqual(proc.returncode, 2)
        self.assertIn("opensurface edit <name>", proc.stderr)


class SystemPrompt(EditCase):
    def configure(self, **sections):
        (self.config / "opensurface" / "config.json").write_text(json.dumps(sections), encoding="utf-8")

    def prompt(self):
        self.pin()
        proc, server = self.edit(['a = Text("x")'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        return server.requests[0]["messages"][0]["content"]

    def test_teaches_the_library_and_the_syntax(self):
        prompt = self.prompt()
        library = json.loads(Path(LIB).read_text(encoding="utf-8"))
        for name in library["components"]:
            self.assertRegex(prompt, rf"(?m)^{name}\(")
        for needle in ["positional", "used before it is defined", "`$name = value`", "@Upper(", "@CopyToClipboard(",
                       "@Round(", "@Count(", "@Set(", "@Reset(", "@OpenUrl(", "Action([", "## Edit mode"]:
            self.assertIn(needle, prompt)
        self.assertNotIn("@ToAssistant", prompt)  # an edited widget has no conversation

    def test_tools_follow_the_configuration(self):
        prompt = self.prompt()
        for tool in ["system.cpu", "system.memory", "system.disk", "clock.now"]:
            self.assertIn(f"- {tool}", prompt)
        self.assertNotIn("calendar.next", prompt)
        self.configure(tools={"system": False, "clock": False})
        prompt = self.prompt()
        self.assertIn("Never use Query", prompt)
        self.assertNotIn('Query("', prompt)

    def test_calendar_is_taught_and_accepted_when_configured(self):
        query = 'm = Query("calendar.next", {}, {events: []})\na = Text("Next: " + @Count(m.events))'
        path = self.pin()
        before = path.read_bytes()
        proc, _ = self.edit([query, query])
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("tool-not-found", proc.stderr)
        self.assert_untouched(path, before)
        ics = self.config / "agenda.ics"
        ics.write_text("BEGIN:VCALENDAR\nEND:VCALENDAR\n", encoding="utf-8")
        self.configure(tools={"calendar": True}, calendar={"icsPath": str(ics)})
        proc, server = self.edit([query])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        system = server.requests[0]["messages"][0]["content"]
        self.assertIn("- calendar.next", system)
        self.assertNotIn(str(ics), json.dumps(server.requests[0]["messages"]))

    def test_examples_are_valid_and_come_from_scenes(self):
        prompt = self.prompt()
        examples = re.findall(r"^--- example \d ---\n(.*?)(?=^--- )", prompt, re.M | re.S)
        self.assertEqual(len(examples), 4)
        scene_lines = set()
        for scene in (ROOT / "scenes").glob("*/stream.oui"):
            scene_lines.update(scene.read_text(encoding="utf-8").splitlines())
        for i, example in enumerate(examples):
            lines = example.strip().splitlines()
            for line in lines:
                if not line.startswith("root = "):
                    self.assertIn(line, scene_lines)
            self.pin(name=f"ex{i}", source=example.strip())
        listed = self.run_bin(["list"])
        self.assertEqual(listed.stderr, "")
        for i in range(4):
            self.assertIn(f"ex{i}\t", listed.stdout)


class Protocol(EditCase):
    def test_marker_lines_are_never_sent_to_the_model(self):
        marked = f"]]>openui:content\n{SOURCE}\n]]>openui:context\n" + '{"a": 1}\n'
        self.pin(source=marked)
        proc, server = self.edit(["]]>openui:content\n" + 'a = Txt("x")\n', 'a = Text("Gamma")'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(len(server.requests), 2)
        for request in server.requests:
            for message in request["messages"]:
                self.assertNotIn("]]>openui:", message["content"])
        self.assertNotIn("]]>openui:", self.source())


class DefaultLibrary(EditCase):
    SOURCE = 'root = Stack([a])\na = TextContent("Alpha")'

    def pin_upstream(self, library_id="openui-default"):
        path = self.pin(source=self.SOURCE)
        data = json.loads(path.read_text(encoding="utf-8"))
        data["libraryId"] = library_id
        path.write_text(json.dumps(data), encoding="utf-8")
        return path

    def run_without_lib(self, replies, extra=()):
        with ScriptedServer(replies, KEY) as server:
            proc = subprocess.run([BIN, "edit", "demo", "change", *extra], env=self.env(url=server.url),
                                  capture_output=True, text=True, timeout=60)
        return proc, server

    def test_a_widget_of_the_default_library_is_edited_with_it(self):
        self.pin_upstream()
        proc, server = self.run_without_lib(['root = Stack([a, c])\nc = Callout("info", "Note", "Beta")'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        system = server.requests[0]["messages"][0]["content"]
        for name in ["TextContent", "Callout", "Table", "LineChart"]:
            self.assertRegex(system, rf"(?m)^{name}\(")
        self.assertIn(DEFAULT_LIB["componentGroups"][0]["name"], system)
        self.assertNotRegex(system, r"(?m)^(Image|Modal)\(")

    def test_a_component_that_is_not_drawn_is_refused(self):
        path = self.pin_upstream()
        before = path.read_bytes()
        reply = 'root = Stack([a, c])\nc = Image("x", "https://example.org/x.png")'
        proc, _ = self.run_without_lib([reply, reply])
        self.assertEqual(proc.returncode, 1, proc.stdout + proc.stderr)
        self.assertIn("unsupported-component", proc.stderr)
        self.assert_untouched(path, before)

    def test_library_option_wins_over_the_recorded_library(self):
        self.pin_upstream(library_id="fixtures")
        other = str(ROOT / "libraries" / "openui-default.library.json")
        proc, server = self.run_without_lib(['a = TextContent("Gamma")'], ["--library", other])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertRegex(server.requests[0]["messages"][0]["content"], r"(?m)^TextContent\(")

    def test_the_configured_endpoint_is_used_and_the_environment_wins(self):
        self.pin_upstream()
        config = self.config / "opensurface" / "config.json"
        with ScriptedServer(['a = TextContent("configured")'], KEY) as server:
            config.write_text(json.dumps({"llm": {"url": server.url}}), encoding="utf-8")
            proc = self.run_bin_default(["edit", "demo", "change"], self.env())
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(len(server.requests), 1)
        config.write_text(json.dumps({"llm": {"url": "http://127.0.0.1:9/v1/chat/completions"}}), encoding="utf-8")
        proc, server = self.run_without_lib(['a = TextContent("environment")'])
        self.assertEqual(proc.returncode, 0, proc.stderr)
        self.assertEqual(len(server.requests), 1)

    def run_bin_default(self, args, env):
        return subprocess.run([BIN, *args], env=env, capture_output=True, text=True, timeout=60)


if __name__ == "__main__":
    unittest.main()
