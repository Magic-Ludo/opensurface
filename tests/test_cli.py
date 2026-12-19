#!/usr/bin/env python3
"""The command line itself: help, its appearance, `setup` and `doctor`.

    python3 tests/test_cli.py             # binary: build/opensurface (or $OPENSURFACE_BIN)

No display needed, no network: every run has a closed proxy, and no test asks for a connection
test. Linux only (pty).
"""
import json
import os
import fcntl
import pty
import re
import struct
import subprocess
import termios
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
BIN = os.environ.get("OPENSURFACE_BIN", str(ROOT / "build" / "opensurface"))
KEY = "sk-test-SENTINEL-cli-4ab812"
OR_KEY = "sk-or-SENTINEL-cli-77c0"
OPENAI = "https://api.openai.com/v1/chat/completions"
OPENROUTER = "https://openrouter.ai/api/v1/chat/completions"
COMMANDS = ["demo", "pin", "run", "list", "unpin", "edit", "setup", "doctor", "reset"]
MODULES = {"llm", "system-tools", "display", "calendar-file", "clock", "weather", "news", "github",
           "calendar-link", "todo", "notes", "json-source"}
ESC = "\x1b"


class CliCase(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.config = Path(self._tmp.name)
        self.folder = self.config / "opensurface"
        self.folder.mkdir()

    def tearDown(self):
        self._tmp.cleanup()

    def env(self, **extra):
        env = {k: v for k, v in os.environ.items()
               if not k.startswith(("OPENSURFACE_", "LC_")) and not k.lower().endswith("_proxy")
               and k not in ("OPENROUTER_API_KEY", "NO_COLOR", "DISPLAY", "WAYLAND_DISPLAY")}
        env.update(XDG_CONFIG_HOME=str(self.config), LANG="C.UTF-8", TERM="xterm",
                   https_proxy="http://127.0.0.1:9", http_proxy="http://127.0.0.1:9",
                   OPENSURFACE_LLM_API_KEY=KEY)
        for name, value in extra.items():
            if value is None:
                env.pop(name, None)
            else:
                env[name] = value
        return env

    def run_bin(self, *args, stdin="", **env):
        proc = subprocess.run([BIN, *args], env=self.env(**env), input=stdin, capture_output=True,
                              encoding="utf-8", timeout=60)
        for key in (KEY, OR_KEY):
            self.assertNotIn(key, proc.stdout + proc.stderr)
        return proc

    def on_a_terminal(self, *args, columns=None, **env):
        """Stdout on a pseudo terminal (`columns` wide when given); returns what was written to it."""
        primary, replica = pty.openpty()
        if columns:
            fcntl.ioctl(replica, termios.TIOCSWINSZ, struct.pack("HHHH", 24, columns, 0, 0))
        proc = subprocess.Popen([BIN, *args], env=self.env(**env), stdin=subprocess.DEVNULL, stdout=replica,
                                stderr=replica)
        os.close(replica)
        chunks = []
        try:
            while True:
                chunk = os.read(primary, 4096)
                if not chunk:
                    break
                chunks.append(chunk)
        except OSError:
            pass  # EIO: the other side is closed
        finally:
            os.close(primary)
        proc.wait(timeout=60)
        return b"".join(chunks).decode("utf-8")

    def save(self, **sections):
        (self.folder / "config.json").write_text(json.dumps(sections), encoding="utf-8")

    def saved(self):
        path = self.folder / "config.json"
        return json.loads(path.read_text(encoding="utf-8")) if path.exists() else None


class Help(CliCase):
    def test_configuration_help_lists_the_registered_modules(self):
        for args in (["--help"], ["doctor", "--help"], ["setup", "--help"], ["reset", "--help"]):
            output = self.run_bin(*args).stdout
            module_rows = output.split("\nModules\n", 1)[1].split("\n\n", 1)[0]
            self.assertEqual({line.split()[0] for line in module_rows.splitlines() if line.startswith("  ") and
                              not line.startswith("   ")}, MODULES)

    def test_help_flags_print_on_stdout_and_exit_0(self):
        for flag in ("--help", "-h"):
            proc = self.run_bin(flag)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertEqual(proc.stderr, "")
            for section in ("Usage", "Options", "Examples"):
                self.assertIn(section, proc.stdout)
            for command in COMMANDS:
                self.assertRegex(proc.stdout, rf"(?m)^  {command}\b")
            self.assertIn('"<request>" --live', proc.stdout)

    def test_no_argument_and_unknown_command_stay_errors(self):
        for args in ([], ["frobnicate"], ["frobnicate", "--help"]):
            proc = self.run_bin(*args)
            self.assertEqual(proc.returncode, 2, proc.stdout)
            self.assertEqual(proc.stdout, "")
            self.assertIn("Usage", proc.stderr)
            if args:
                self.assertIn("unknown command: frobnicate", proc.stderr)

    def test_every_command_has_its_own_help(self):
        for command in COMMANDS:
            for flag in ("--help", "-h"):
                with self.subTest(command=command, flag=flag):
                    proc = self.run_bin(command, flag)
                    self.assertEqual(proc.returncode, 0, proc.stderr)
                    self.assertIn(f"opensurface {command}", proc.stdout)
                    self.assertIn("Usage", proc.stdout)
                    self.assertIn("Examples", proc.stdout)
        for args in (["hello", "--live", "--help"], ["--live", "-h"]):
            proc = self.run_bin(*args)
            self.assertEqual(proc.returncode, 0, proc.stderr)
            self.assertIn('opensurface "<request>" --live', proc.stdout)
            self.assertIn("OPENROUTER_API_KEY", proc.stdout)

    def test_asking_for_help_runs_nothing(self):
        widgets = self.folder / "widgets"
        widgets.mkdir()
        (widgets / "demo.owidget").write_text("{}", encoding="utf-8")
        self.save(display={"theme": "light"})
        for args in (["setup", "--help"], ["setup", "--yes", "-h"], ["reset", "--all", "--widgets", "--yes", "-h"],
                     ["unpin", "demo", "--help"], ["edit", "demo", "x", "--help"]):
            self.assertEqual(self.run_bin(*args).returncode, 0, args)
        self.assertEqual(self.saved(), {"display": {"theme": "light"}})
        self.assertTrue((widgets / "demo.owidget").exists())

    def test_descriptions_are_aligned_and_lines_fit_80_columns(self):
        out = self.run_bin("--help").stdout
        columns = {len(m.group(0)) for m in re.finditer(r"(?m)^  (?:%s)\b.*?\s{2,}(?=\S)" % "|".join(COMMANDS), out)}
        self.assertEqual(len(columns), 1, out)
        for args in (["--help"], *([c, "--help"] for c in COMMANDS), ["--live", "--help"]):
            for line in self.run_bin(*args).stdout.splitlines():
                self.assertLessEqual(len(line), 80, f"{args}: {line!r}")


class HelpWidth(CliCase):
    """The help follows the width of the terminal (60 to 100 columns), 80 when it is not one."""

    @staticmethod
    def plain(text):
        return re.sub(r"\x1b\[[0-9;]*m", "", text).replace("\r\n", "\n")

    def test_the_help_fits_the_width_of_the_terminal(self):
        for columns in (60, 72, 100):
            for page in ("demo", "--live", "edit"):
                with self.subTest(columns=columns, page=page):
                    text = self.plain(self.on_a_terminal(page, "--help", columns=columns))
                    self.assertIn("Usage", text)
                    self.assertLessEqual(max(len(line) for line in text.splitlines()), columns, text)
        wide = self.plain(self.on_a_terminal("demo", "--help", columns=100)).splitlines()
        narrow = self.plain(self.on_a_terminal("demo", "--help", columns=60)).splitlines()
        self.assertLess(len(wide), len(narrow))

    def test_a_very_wide_or_unknown_terminal_is_kept_to_a_readable_width(self):
        text = self.plain(self.on_a_terminal("demo", "--help", columns=200))
        self.assertLessEqual(max(len(line) for line in text.splitlines()), 100)
        text = self.plain(self.on_a_terminal("demo", "--help", columns=20))
        self.assertLessEqual(max(len(line) for line in text.splitlines()), 60)
        piped = self.run_bin("demo", "--help").stdout
        self.assertLessEqual(max(len(line) for line in piped.splitlines()), 80)
        self.assertIn("with chunk\nand byte counters.", piped)

    def test_the_sentence_about_counters_is_not_cut_into_fragments(self):
        piped = self.run_bin("demo", "--help").stdout
        about = piped.split("\n\n")[1]
        self.assertNotIn("chunk\nand\nbyte", piped)
        self.assertEqual(len(about.splitlines()), 2, about)


class Appearance(CliCase):
    def test_a_pipe_gets_no_escape_sequence(self):
        for args in (["--help"], ["doctor"], ["setup", "--yes"]):
            proc = self.run_bin(*args)
            self.assertNotIn(ESC, proc.stdout + proc.stderr, args)

    def test_a_terminal_gets_color(self):
        for args in (["--help"], ["doctor"], ["setup", "--yes"]):
            self.assertIn(ESC + "[", self.on_a_terminal(*args), args)

    def test_no_color_and_dumb_terminals_are_respected(self):
        for env in ({"NO_COLOR": "1"}, {"TERM": "dumb"}):
            for args in (["--help"], ["doctor"], ["setup", "--yes"]):
                self.assertNotIn(ESC, self.on_a_terminal(*args, **env), (env, args))
        self.assertIn(ESC, self.on_a_terminal("--help", NO_COLOR=""))  # empty means unset (no-color.org)

    def test_ascii_only_without_a_utf8_locale(self):
        for locale in ({"LANG": "C"}, {"LANG": "fr_FR.ISO-8859-1"}, {"LANG": "C.UTF-8", "LC_ALL": "POSIX"},
                       {"LANG": None}):
            for args in (["--help"], ["setup", "--help"], ["doctor"], ["setup", "--yes"]):
                proc = self.run_bin(*args, **locale)
                self.assertTrue((proc.stdout + proc.stderr).isascii(), (locale, args))
        self.assertFalse(self.run_bin("--help").stdout.isascii())


# Answers of the interactive wizard, in order. Every test that changes the order changes these.
def answers(*model_step, idle="", confirm="1", test="1", tools="", theme="", scale="", ics="", save="1"):
    return "\n".join(["", *model_step, idle, confirm, test, tools, theme, scale, ics, save]) + "\n"


class Setup(CliCase):
    def test_enter_everywhere_keeps_the_defaults_in_four_numbered_steps(self):
        proc = self.run_bin("setup", stdin=answers("", "", ""))  # provider, URL, model
        self.assertEqual(proc.returncode, 0, proc.stdout)
        for step in ("Step 1/4", "Step 2/4", "Step 3/4", "Step 4/4"):
            self.assertIn(step, proc.stdout)
        self.assertIn(f"API URL [{OPENAI}]", proc.stdout)
        self.assertIn("Model [gpt-4o-mini]", proc.stdout)
        self.assertEqual(self.saved()["llm"], {"url": OPENAI, "model": "gpt-4o-mini"})

    def test_openrouter_preset_has_no_model_and_no_header_by_default(self):
        proc = self.run_bin("setup", stdin=answers("1", "", "vendor/model-x", "", ""))  # empty model first
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("A model name is required", proc.stdout)
        self.assertIn("LLM API destination host: openrouter.ai", proc.stdout)
        self.assertEqual(self.saved()["llm"], {"url": OPENROUTER, "model": "vendor/model-x"})

    def test_openrouter_headers_are_saved_when_typed_and_kept_on_enter(self):
        proc = self.run_bin("setup", stdin=answers("1", "vendor/m", "https://example.org", "My app"))
        self.assertEqual(proc.returncode, 0, proc.stdout)
        expected = {"url": OPENROUTER, "model": "vendor/m", "referer": "https://example.org", "title": "My app"}
        self.assertEqual(self.saved()["llm"], expected)
        self.assertEqual(self.run_bin("setup", stdin=answers("", "", "", "")).returncode, 0)
        self.assertEqual(self.saved()["llm"], expected)
        self.assertEqual(self.run_bin("setup", "--yes").returncode, 0)
        self.assertEqual(self.saved()["llm"], expected)
        self.assertEqual(self.run_bin("setup", stdin=answers("", "", "-", "-")).returncode, 0)
        self.assertEqual(self.saved()["llm"], {"url": OPENROUTER, "model": "vendor/m"})

    def test_leaving_openrouter_drops_its_headers(self):
        self.save(llm={"url": OPENROUTER, "model": "vendor/m", "title": "My app"})
        proc = self.run_bin("setup", stdin=answers("2", OPENAI, "gpt-4o-mini"))
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertEqual(self.saved()["llm"], {"url": OPENAI, "model": "gpt-4o-mini"})

    def test_local_preset_proposes_localhost_and_stays_local(self):
        url = "http://127.0.0.1:8080/v1/chat/completions"
        proc = self.run_bin("setup", stdin=answers("3", "https://api.example.com/v1", url, "local-model"))
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertRegex(proc.stdout, r"API URL \[http://localhost:\d+/v1/chat/completions\]")
        self.assertIn("not a local address", proc.stdout)
        self.assertEqual(self.saved()["llm"], {"url": url, "model": "local-model"})

    def test_invalid_values_are_explained_and_asked_again(self):
        stdin = "\n".join(["", "7", "two", "2", "http://example.com/x", OPENAI, "gpt-4o-mini", "", "1", "1",
                           "9", "1", "", "huge", "99", "1.5", "/no/such/file.ics", "-", "1"]) + "\n"
        proc = self.run_bin("setup", stdin=stdin)
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertEqual(proc.stdout.count("Please enter a number from 1 to 3."), 2)
        self.assertIn("refused LLM API URL (host: example.com)", proc.stdout)
        self.assertIn("Please enter a number from 1 to 2.", proc.stdout)
        self.assertEqual(proc.stdout.count("Please enter auto or a number from 0.5 to 8."), 2)
        self.assertIn("unreadable .ics file: /no/such/file.ics", proc.stdout)
        self.assertEqual(self.saved()["display"]["scale"], 1.5)
        self.assertEqual(self.saved()["calendar"]["icsPath"], "")

    def test_a_referer_must_be_a_web_address(self):
        proc = self.run_bin("setup", stdin=answers("1", "vendor/m", "example.org", "https://example.org", ""))
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("HTTP-Referer must start with http:// or https://", proc.stdout)
        self.assertEqual(self.saved()["llm"]["referer"], "https://example.org")

    def test_the_summary_comes_before_the_write(self):
        proc = self.run_bin("setup", stdin=answers("1", "vendor/m", "", "", save="2"))
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertLess(proc.stdout.index("Summary"), proc.stdout.index("Save this configuration?"))
        summary = proc.stdout[proc.stdout.index("Summary"):]
        for text in ("OpenRouter", OPENROUTER, "vendor/m", "HTTP-Referer", "(none)", "OPENSURFACE_LLM_API_KEY"):
            self.assertIn(text, summary)
        self.assertIn("Setup cancelled: nothing was saved.", summary)
        self.assertIsNone(self.saved())

    def test_end_of_input_without_the_required_model_saves_nothing(self):
        proc = self.run_bin("setup", stdin="\n1\n")
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn("Setup cancelled: nothing was saved.", proc.stdout)
        self.assertIsNone(self.saved())

    def test_the_openrouter_key_is_named_only_for_openrouter(self):
        no_key = {"OPENSURFACE_LLM_API_KEY": None, "OPENROUTER_API_KEY": OR_KEY}
        proc = self.run_bin("setup", stdin=answers("1", "vendor/m", "", ""), **no_key)
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("OPENROUTER_API_KEY", proc.stdout)
        self.assertIn("The API key in OPENROUTER_API_KEY will be sent to this host", proc.stdout)
        proc = self.run_bin("setup", stdin=answers("2", OPENAI, "gpt-4o-mini"), **no_key)
        self.assertNotIn("OPENROUTER_API_KEY", proc.stdout)
        self.assertIn("MISSING", proc.stdout)

    def test_an_environment_url_that_wins_over_the_file_is_said(self):
        proc = self.run_bin("setup", "--yes", OPENSURFACE_LLM_API_URL=OPENROUTER)
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("OPENSURFACE_LLM_API_URL is set and wins", proc.stdout)

    def test_non_interactive_asks_nothing_and_keeps_the_exit_codes(self):
        for flag in ("--yes", "--non-interactive"):
            proc = self.run_bin("setup", flag)
            self.assertEqual(proc.returncode, 0, proc.stdout)
            self.assertNotIn("Your choice", proc.stdout)
            self.assertNotIn("Enter to continue", proc.stdout)
        self.assertEqual(self.run_bin("setup", "--nope").returncode, 2)


class SetupIdleTimeout(CliCase):
    """Step 1 also asks for the LLM idle timeout (llm.idle_timeout_seconds, 1 to 600, default 30)."""

    def test_the_question_names_the_default_and_the_range(self):
        proc = self.run_bin("setup", stdin=answers("", "", ""))
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("Idle timeout in seconds, 1 to 600 [30]", proc.stdout)
        self.assertIn("Idle timeout", proc.stdout[proc.stdout.index("Summary"):])
        self.assertEqual(self.saved()["llm"], {"url": OPENAI, "model": "gpt-4o-mini"})  # the default is not stored

    def test_a_typed_value_is_saved_kept_on_enter_and_removed_when_back_to_the_default(self):
        self.assertEqual(self.run_bin("setup", stdin=answers("", "", "", idle="45")).returncode, 0)
        self.assertEqual(self.saved()["llm"]["idle_timeout_seconds"], 45)
        proc = self.run_bin("setup", stdin=answers("", "", ""))
        self.assertIn("Idle timeout in seconds, 1 to 600 [45]", proc.stdout)
        self.assertEqual(self.saved()["llm"]["idle_timeout_seconds"], 45)
        self.assertEqual(self.run_bin("setup", "--yes").returncode, 0)
        self.assertEqual(self.saved()["llm"]["idle_timeout_seconds"], 45)
        self.assertEqual(self.run_bin("setup", stdin=answers("", "", "", idle="30")).returncode, 0)
        self.assertNotIn("idle_timeout_seconds", self.saved()["llm"])

    def test_the_value_survives_changing_the_provider_and_the_headers(self):
        self.save(llm={"url": OPENROUTER, "model": "vendor/m", "idle_timeout_seconds": 90})
        proc = self.run_bin("setup", stdin=answers("2", OPENAI, "gpt-4o-mini"))
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertEqual(self.saved()["llm"], {"url": OPENAI, "model": "gpt-4o-mini", "idle_timeout_seconds": 90})

    def test_invalid_values_are_explained_and_asked_again(self):
        stdin = "\n".join(["", "", "", "", "0", "601", "abc", "1.5", "-4", "12", "1", "1", "", "", "", "", "1"]) + "\n"
        proc = self.run_bin("setup", stdin=stdin)
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertEqual(proc.stdout.count("Please enter a whole number of seconds from 1 to 600."), 5)
        self.assertEqual(self.saved()["llm"]["idle_timeout_seconds"], 12)

    def test_the_end_of_the_input_does_not_loop_on_the_question(self):
        proc = self.run_bin("setup", stdin="\n".join(["", "", "", "", "0"]) + "\n")  # then end of input
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertIn("Setup cancelled: nothing was saved.", proc.stdout)
        self.assertIsNone(self.saved())

    def test_doctor_and_the_configuration_agree(self):
        self.save(llm={"url": OPENAI, "model": "gpt-4o-mini", "idle_timeout_seconds": 77})
        proc = self.run_bin("doctor")
        self.assertIn("LLM idle timeout: 77 s", proc.stdout)
        self.assertIn("llm.idle_timeout_seconds", proc.stdout)

    def test_setup_and_doctor_name_the_stream_option(self):
        setup = self.run_bin("setup", stdin=answers("", "", "")).stdout
        self.assertIn("--live --stream", setup[setup.index("Configuration written"):])
        self.assertIn("--timeout N", setup[setup.index("Configuration written"):])
        self.assertIn("--live --stream", self.run_bin("doctor").stdout)
        for page in ("--live", "demo"):
            self.assertIn("--stream", self.run_bin(page, "--help").stdout)

    def test_the_help_names_the_option_and_the_setting(self):
        for page in ("--live", "edit", "setup", "doctor"):
            with self.subTest(page=page):
                text = self.run_bin(page, "--help").stdout
                self.assertIn("--timeout" if page in ("--live", "edit") else "idle", text)
        text = self.run_bin("--live", "--help").stdout
        self.assertIn("1 to 600", text)
        self.assertIn("llm.idle_timeout_seconds", text)


class Doctor(CliCase):
    def rows(self, out):
        return {m.group(2): m.group(1) for m in re.finditer(r"(?m)^(OK|WARN|FAIL)\s+([\w-]+)\s", out)}

    def test_a_healthy_configuration_is_a_table_of_ok(self):
        proc = self.run_bin("doctor")
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertRegex(proc.stdout, r"(?m)^STATUS\s+MODULE\s+DETAIL")
        self.assertEqual(self.rows(proc.stdout), dict.fromkeys(MODULES, "OK"))
        self.assertIn("12 checks: 12 OK, 0 WARN, 0 FAIL", proc.stdout)
        self.assertNotIn("repair:", proc.stdout)
        columns = {line.index(line.split(None, 2)[2]) for line in proc.stdout.splitlines()
                   if re.match(r"(OK|WARN|FAIL)\s", line)}
        self.assertEqual(len(columns), 1, proc.stdout)

    def test_every_failure_has_its_repair_line_under_it(self):
        self.save(display={"theme": "blue"}, calendar={"icsPath": "/no/such/file.ics"})
        proc = self.run_bin("doctor", OPENSURFACE_LLM_API_KEY=None)
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertEqual([k for k, v in self.rows(proc.stdout).items() if v == "FAIL"],
                         ["llm", "display", "calendar-file"])
        lines = proc.stdout.splitlines()
        for i, line in enumerate(lines):
            if line.startswith("FAIL"):
                self.assertRegex(lines[i + 1], r"^\s+repair: \S")
        self.assertIn("12 checks: 9 OK, 0 WARN, 3 FAIL", proc.stdout)

    def test_an_environment_override_is_a_warning_with_exit_0(self):
        proc = self.run_bin("doctor", OPENSURFACE_LLM_API_URL="https://api.example.com/v1")
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertEqual(self.rows(proc.stdout)["llm"], "WARN")
        self.assertIn("OPENSURFACE_LLM_API_URL", proc.stdout)
        proc = self.run_bin("doctor", OPENSURFACE_LLM_API_URL="http://api.example.com/v1")
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertIn("refused", proc.stdout)

    def test_disabled_system_tools_are_a_warning(self):
        self.save(tools={"system": False, "clock": False})
        proc = self.run_bin("doctor")
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertEqual(self.rows(proc.stdout)["system-tools"], "WARN")

    def test_the_openrouter_key_counts_for_openrouter_only(self):
        no_key = {"OPENSURFACE_LLM_API_KEY": None, "OPENROUTER_API_KEY": OR_KEY}
        self.save(llm={"url": OPENROUTER, "model": "vendor/m"})
        proc = self.run_bin("doctor", **no_key)
        self.assertEqual(proc.returncode, 0, proc.stdout)
        self.assertEqual(self.rows(proc.stdout)["llm"], "OK")
        self.assertIn("OPENROUTER_API_KEY", proc.stdout)
        self.save(llm={"url": OPENAI, "model": "m"})
        proc = self.run_bin("doctor", **no_key)
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertNotIn("OPENROUTER_API_KEY", proc.stdout)

    def test_a_broken_config_file_is_a_failing_row(self):
        (self.folder / "config.json").write_text("{", encoding="utf-8")
        proc = self.run_bin("doctor")
        self.assertEqual(proc.returncode, 1, proc.stdout)
        self.assertEqual(self.rows(proc.stdout)["config"], "FAIL")
        self.assertIn("repair: opensurface reset --all", proc.stdout)


if __name__ == "__main__":
    unittest.main()
