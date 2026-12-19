#!/usr/bin/env python3
"""Connector integration tests against a local fake server (no real network).

OPENSURFACE_CONNECTORS points at the `connectors` executable (default build/connectors).
Each test uses its own temporary config directory. Secrets used here are dummies.
"""
import json
import os
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fake_http_server import FakeServer  # noqa: E402

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
BIN = os.environ.get("OPENSURFACE_CONNECTORS", os.path.join(ROOT, "build", "connectors"))
DUMMY_TOKEN = "dummy-token-1234567890"


class Base(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = FakeServer().start()

    @classmethod
    def tearDownClass(cls):
        cls.server.stop()

    def setUp(self):
        self.cfg = tempfile.TemporaryDirectory()
        self.addCleanup(self.cfg.cleanup)
        self.env = {k: v for k, v in os.environ.items()
                    if not k.lower().endswith("_proxy") and k != "OPENSURFACE_LLM_API_KEY"}
        self.env["XDG_CONFIG_HOME"] = self.cfg.name
        self.env["HOME"] = self.cfg.name

    def run_cli(self, *args, env=None, timeout=60):
        e = dict(self.env)
        e.update(env or {})
        t0 = time.time()
        p = subprocess.run([BIN, "--config-dir", self.cfg.name, *args], capture_output=True, text=True,
                           env=e, timeout=timeout)
        p.elapsed = time.time() - t0
        return p

    def fetch(self, path, extra=(), env=None):
        url = self.server.base + path
        e = {"TEST_URL": url}
        e.update(env or {})
        p = self.run_cli("fetch", "--url-env", "TEST_URL", *extra, env=e)
        line = p.stdout.strip().splitlines()[0] if p.stdout.strip() else "{}"
        try:
            p.result = json.loads(line)
        except json.JSONDecodeError:
            p.result = {}
        return p

    def set(self, module, field, value):
        p = self.run_cli("set", module, field, value)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)

    def call(self, tool, args="{}", env=None, wait=True):
        a = ["call", tool, args]
        if wait:
            a.append("--wait")
        p = self.run_cli(*a, env=env)
        try:
            p.result = json.loads(p.stdout.strip().splitlines()[-1])
        except (json.JSONDecodeError, IndexError):
            p.result = None
        return p

    def conn_test(self, module, env=None):
        p = self.run_cli("test", module, env=env)
        return p


class TestTransport(Base):
    def test_ok_response(self):
        p = self.fetch("/ok")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        self.assertEqual(p.result["error"], "none")
        self.assertEqual(p.result["status"], 200)
        self.assertEqual(p.result["bytes"], 5)

    def test_connection_refused_is_a_transport_error(self):
        p = self.run_cli("fetch", "--url-env", "TEST_URL", env={"TEST_URL": "http://127.0.0.1:1/x"})
        self.assertNotEqual(p.returncode, 0)
        self.assertEqual(json.loads(p.stdout.splitlines()[0])["error"], "transport")

    def test_total_timeout_on_slow_answer(self):
        p = self.fetch("/slow?s=6", ["--max-time", "2"])
        self.assertNotEqual(p.returncode, 0)
        self.assertEqual(p.result["error"], "timeout")
        self.assertLess(p.elapsed, 5.5, "the total timeout must cut the request")

    def test_total_timeout_when_headers_stall(self):
        p = self.fetch("/hang-headers", ["--max-time", "2"])
        self.assertEqual(p.result["error"], "timeout")
        self.assertLess(p.elapsed, 5.5)

    def test_connect_timeout_on_unroutable_address(self):
        # 10.255.255.1 is normally a black hole; some sandboxes refuse at once. Either way the
        # call must end quickly and never succeed. http is only allowed to localhost, so use https.
        p = self.run_cli("fetch", "--url-env", "TEST_URL", "--connect-timeout", "1", "--max-time", "4",
                         env={"TEST_URL": "https://10.255.255.1/x"})
        self.assertNotEqual(p.returncode, 0)
        self.assertIn(json.loads(p.stdout.splitlines()[0])["error"], ("timeout", "transport"))
        self.assertLess(p.elapsed, 8)

    def test_body_too_large_with_content_length(self):
        p = self.fetch("/big?mb=6&cl=1", ["--max-bytes", "1048576"])
        self.assertEqual(p.result["error"], "too-large")

    def test_body_too_large_without_content_length(self):
        p = self.fetch("/big?mb=6&cl=0", ["--max-bytes", "1048576"])
        self.assertEqual(p.result["error"], "too-large")
        self.assertLess(p.elapsed, 20)

    def test_redirect_inside_the_host_is_followed(self):
        for path in ("/redir", "/redir-abs"):
            p = self.fetch(path)
            self.assertEqual(p.result["error"], "none", path + p.stdout)
            self.assertEqual(p.result["bytes"], 5)

    def test_redirect_to_another_host_is_refused(self):
        p = self.fetch("/redir-other")
        self.assertEqual(p.result["error"], "redirect")
        self.assertIn("localhost", p.result["message"])  # the host only
        self.assertNotIn("/ok", p.result["message"])

    def test_redirect_to_another_scheme_is_refused(self):
        self.assertEqual(self.fetch("/redir-scheme").result["error"], "redirect")

    def test_redirect_loop_is_cut(self):
        self.assertEqual(self.fetch("/redir-loop").result["error"], "redirect")

    def test_http_errors_report_status_and_retry_after(self):
        p = self.fetch("/e429")
        self.assertEqual(p.result["error"], "http")
        self.assertEqual(p.result["status"], 429)
        self.assertEqual(p.result["retryAfter"], 7)
        p = self.fetch("/e503")
        self.assertEqual((p.result["error"], p.result["status"]), ("http", 503))
        self.assertEqual(self.fetch("/e404").result["status"], 404)
        self.assertEqual(self.fetch("/e500").result["status"], 500)

    def test_remote_http_url_is_refused_before_any_request(self):
        p = self.run_cli("fetch", "--url-env", "TEST_URL", env={"TEST_URL": "http://example.com/x"})
        self.assertEqual(json.loads(p.stdout.splitlines()[0])["error"], "bad-url")
        self.assertIn("example.com", p.stdout)

    def test_credentials_in_url_are_refused_and_never_echoed(self):
        p = self.run_cli("fetch", "--url-env", "TEST_URL",
                         env={"TEST_URL": "https://user:%s@example.com/x" % DUMMY_TOKEN})
        self.assertEqual(json.loads(p.stdout.splitlines()[0])["error"], "bad-url")
        self.assertNotIn(DUMMY_TOKEN, p.stdout + p.stderr)

    def test_private_url_never_printed(self):
        p = self.fetch("/ok?token=" + DUMMY_TOKEN)
        self.assertEqual(p.result["error"], "none")
        self.assertNotIn(DUMMY_TOKEN, p.stdout + p.stderr)
        p = self.fetch("/e404?token=" + DUMMY_TOKEN)
        self.assertNotIn(DUMMY_TOKEN, p.stdout + p.stderr)

    def test_missing_env_variable_is_reported_by_name_only(self):
        p = self.run_cli("fetch", "--url-env", "NO_SUCH_URL_VARIABLE")
        self.assertNotEqual(p.returncode, 0)
        self.assertIn("NO_SUCH_URL_VARIABLE", p.stdout + p.stderr)

    @unittest.skipUnless(sys.platform.startswith("linux"), "needs /proc")
    def test_curl_does_not_inherit_secrets_or_see_the_url_in_argv(self):
        # Hold the request open and inspect the curl child: no URL, no token in argv, and the
        # key variables absent from its environment.
        import subprocess as sp
        e = dict(self.env)
        e.update({"TEST_URL": self.server.base + "/slow?s=3&token=" + DUMMY_TOKEN,
                  "OPENSURFACE_LLM_API_KEY": "dummy-llm-key-xyz", "OPENROUTER_API_KEY": "dummy-or-key-xyz"})
        proc = sp.Popen([BIN, "--config-dir", self.cfg.name, "fetch", "--url-env", "TEST_URL", "--max-time", "6"],
                        stdout=sp.PIPE, stderr=sp.PIPE, env=e, text=True)
        seen = None
        deadline = time.time() + 3
        while time.time() < deadline and seen is None:
            for pid in os.listdir("/proc"):
                if not pid.isdigit():
                    continue
                try:
                    with open("/proc/%s/status" % pid) as f:
                        st = f.read()
                    if "PPid:\t%d\n" % proc.pid not in st:
                        continue
                    with open("/proc/%s/cmdline" % pid, "rb") as f:
                        cmd = f.read().decode(errors="replace")
                    with open("/proc/%s/environ" % pid, "rb") as f:
                        envb = f.read().decode(errors="replace")
                    seen = (cmd, envb)
                except OSError:
                    pass
            time.sleep(0.05)
        out, err = proc.communicate(timeout=20)
        self.assertIsNotNone(seen, "curl child not observed")
        cmd, envb = seen
        self.assertIn("curl", cmd)
        self.assertNotIn(DUMMY_TOKEN, cmd)
        self.assertNotIn("127.0.0.1", cmd)
        self.assertIn("-q", cmd.split("\0")[:3])
        self.assertNotIn("dummy-llm-key-xyz", envb)
        self.assertNotIn("dummy-or-key-xyz", envb)
        self.assertNotIn("TEST_URL", envb)  # the variable holding the private URL is scrubbed too
        self.assertNotIn(DUMMY_TOKEN, out + err)


class TestConnectorsEndToEnd(Base):
    """The real transport (curl) and the `connectors` tool against the fake server."""

    def configure(self, **sections):
        for module, fields in sections.items():
            for k, v in fields.items():
                self.set(module, k, json.dumps(v) if not isinstance(v, str) else v)
            self.set(module, "enabled", "true")

    def test_every_module_connection_test_passes(self):
        b = self.server.base
        self.configure(
            weather={"city": "Testville", "baseUrl": b, "geocodingBaseUrl": b},
            news={"urlEnv": "NEWS_URL"},
            github={"repos": ["o/r"], "baseUrl": b},
            **{"calendar-link": {"urlEnv": "CAL_URL"}},
            **{"json-source": {"urlEnv": "J_URL", "values": {"n": "count", "label": "nested.items[1].label"}}},
            todo={}, notes={})
        env = {"NEWS_URL": b + "/rss", "CAL_URL": b + "/ics", "J_URL": b + "/json"}
        p = self.run_cli("test", env=env)
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        for module in ("weather", "news", "github", "calendar-link", "json-source", "todo", "notes"):
            self.assertIn("PASS %s:" % module, p.stdout)
        self.assertIn("Testville", p.stdout)

    def test_connection_test_reports_http_errors(self):
        b = self.server.base
        self.configure(news={"urlEnv": "NEWS_URL"})
        for path, needle in (("/e429", "429"), ("/e503", "503"), ("/e404", "404"), ("/e500", "500")):
            p = self.run_cli("test", "news", env={"NEWS_URL": b + path})
            self.assertEqual(p.returncode, 1, path)
            self.assertIn("FAIL news:", p.stdout)
            self.assertIn(needle, p.stdout)
            self.assertIn("fix:", p.stdout)

    def test_connection_test_fails_on_a_page_that_is_not_a_feed(self):
        self.configure(news={"urlEnv": "NEWS_URL"})
        p = self.run_cli("test", "news", env={"NEWS_URL": self.server.base + "/ok"})
        self.assertEqual(p.returncode, 1)
        self.assertIn("not an RSS or Atom feed", p.stdout)

    def test_slow_service_is_cut_by_the_total_timeout(self):
        self.configure(news={"urlEnv": "NEWS_URL"})
        self.set("network", "totalTimeoutSec", "2")
        p = self.run_cli("test", "news", env={"NEWS_URL": self.server.base + "/slow?s=7"})
        self.assertEqual(p.returncode, 1)
        self.assertIn("timed out", p.stdout)
        self.assertLess(p.elapsed, 6)

    def test_oversized_answer_is_refused(self):
        self.configure(news={"urlEnv": "NEWS_URL"})
        self.set("network", "maxBytes", "16384")
        p = self.run_cli("test", "news", env={"NEWS_URL": self.server.base + "/big?mb=2&cl=0"})
        self.assertEqual(p.returncode, 1)
        self.assertIn("larger than the allowed size", p.stdout)

    def test_redirects_stay_inside_the_host(self):
        self.configure(news={"urlEnv": "NEWS_URL"})
        p = self.run_cli("test", "news", env={"NEWS_URL": self.server.base + "/redir-other"})
        self.assertEqual(p.returncode, 1)
        self.assertIn("redirect", p.stdout)
        self.assertNotIn("/ok", p.stdout)

    def test_unset_variable_is_reported_by_name(self):
        self.configure(**{"calendar-link": {"urlEnv": "CAL_URL"}})
        p = self.run_cli("test", "calendar-link")
        self.assertEqual(p.returncode, 1)
        self.assertIn("CAL_URL", p.stdout)
        self.assertIn("not set", p.stdout)

    def test_private_url_never_reaches_the_config_or_any_output(self):
        token = "dummy-private-token-abcdef"
        url = self.server.base + "/ics?token=" + token
        self.configure(**{"calendar-link": {"urlEnv": "CAL_URL"}})
        outputs = []
        for args in (("list",), ("show",), ("test", "calendar-link"), ("call", "calendar.link", "{}", "--wait"),
                     ("call", "connectors.status")):
            p = self.run_cli(*args, env={"CAL_URL": url})
            outputs.append(p.stdout + p.stderr)
        self.assertIn("PASS calendar-link", outputs[2])
        for o in outputs:
            self.assertNotIn(token, o)
        with open(os.path.join(self.cfg.name, "connectors.json")) as f:
            saved = f.read()
        self.assertNotIn(token, saved)
        self.assertNotIn("http", saved)
        self.assertIn("CAL_URL", saved)

    def test_a_url_is_refused_where_a_variable_name_is_expected(self):
        for mod in ("news", "calendar-link", "json-source"):
            p = self.run_cli("set", mod, "urlEnv", "https://example.com/feed?token=dummy-secret-1")
            self.assertEqual(p.returncode, 1, mod)
            self.assertNotIn("dummy-secret-1", p.stdout + p.stderr)
        p = self.run_cli("set", "calendar-link", "url", "https://example.com/x.ics")
        self.assertEqual(p.returncode, 1)
        self.assertFalse(os.path.exists(os.path.join(self.cfg.name, "connectors.json")))

    def test_refresh_below_sixty_seconds_is_refused(self):
        p = self.run_cli("set", "weather", "refreshSeconds", "30")
        self.assertEqual(p.returncode, 1)
        self.assertIn("60", p.stderr)

    def test_weather_tool(self):
        b = self.server.base
        self.configure(weather={"city": "Testville", "baseUrl": b, "geocodingBaseUrl": b})
        p = self.call("weather.now")
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        r = p.result
        self.assertEqual((r["city"], r["temperature"], r["code"], r["description"]), ("Testville", 7.4, 61, "Slight rain"))
        self.assertEqual(len(r["forecast"]), 3)
        self.assertFalse(r["sample"])
        q = self.server.queries
        self.assertTrue(any("name=Testville" in x and "count=1" in x for x in q.get("/v1/search", [])))
        self.assertTrue(any("current=temperature_2m" in x and "timezone=auto" in x for x in q.get("/v1/forecast", [])))

    def test_city_not_found_gives_no_data_and_a_clear_status(self):
        # /geo-none answers without `results`; point the geocoder base at a path that serves it.
        self.configure(weather={"city": "Nowhere", "baseUrl": self.server.base, "geocodingBaseUrl": self.server.base + "/zz"})
        p = self.call("weather.now")
        self.assertEqual(p.returncode, 1)
        self.assertIn("error", p.stdout)

    def test_news_and_github_and_json_tools(self):
        b = self.server.base
        self.configure(news={"urlEnv": "NEWS_URL", "maxItems": 3}, github={"repos": ["o/r"], "baseUrl": b},
                       **{"json-source": {"urlEnv": "J_URL", "values": {"n": "count", "label": "nested.items[1].label", "gone": "x.y"}}})
        env = {"NEWS_URL": b + "/redir", "J_URL": b + "/json"}  # /redir -> /ok is not a feed: use /rss below
        p = self.call("news.latest", env={"NEWS_URL": b + "/rss"})
        self.assertEqual(p.result["count"], 3)
        self.assertEqual(p.result["items"][0]["title"], "First story & more")
        p = self.call("github.releases")
        self.assertEqual(p.result["items"][0]["title"], "v2.0.0")
        self.assertEqual(p.result["items"][0]["repo"], "o/r")
        p = self.call("github.commits")
        self.assertEqual(p.result["items"][0]["title"], "Fix the thing")
        p = self.call("json.values", env=env)
        self.assertEqual(p.result["values"]["n"], 42)
        self.assertEqual(p.result["values"]["label"], "eight")
        self.assertIsNone(p.result["values"]["gone"])
        self.assertEqual(p.result["missing"], ["gone"])

    def test_feed_redirect_inside_the_host_is_followed(self):
        # /redir goes to /ok which is not a feed; this proves the redirect was followed (the error is about content).
        self.configure(news={"urlEnv": "NEWS_URL"})
        p = self.run_cli("test", "news", env={"NEWS_URL": self.server.base + "/redir"})
        self.assertIn("not an RSS or Atom feed", p.stdout)

    def test_calendar_link_expands_a_weekly_rule(self):
        self.configure(**{"calendar-link": {"urlEnv": "CAL_URL"}})
        p = self.call("calendar.link", env={"CAL_URL": self.server.base + "/ics"})
        self.assertEqual(p.returncode, 0, p.stdout + p.stderr)
        titles = [e["summary"] for e in p.result["events"]]
        self.assertIn("Weekly standup", titles)
        weekly = [e for e in p.result["events"] if e["summary"] == "Weekly standup"]
        self.assertGreaterEqual(len(weekly), 2)
        self.assertLess(weekly[0]["startUnix"], weekly[1]["startUnix"])
        self.assertGreater(weekly[0]["startUnix"], time.time() - 8 * 86400)

    def test_calendar_link_with_a_tzid_event(self):
        self.configure(**{"calendar-link": {"urlEnv": "CAL_URL"}})
        p = self.call("calendar.link", env={"CAL_URL": self.server.base + "/ics-tzid"})
        self.assertEqual(p.result["events"][0]["start"], "2031-07-15T12:00:00Z")

    def test_todo_and_notes_through_the_tool(self):
        self.configure(todo={}, notes={})
        p = self.call("todo.add", json.dumps({"text": "Buy milk"}))
        self.assertTrue(p.result["ok"])
        p = self.call("todo.add", json.dumps({"text": "Call Bob"}))
        p = self.call("todo.toggle", json.dumps({"id": 1}))
        self.assertTrue(p.result["items"][0]["done"])
        p = self.call("todo.list")
        self.assertEqual((p.result["count"], p.result["openCount"], p.result["doneCount"]), (2, 1, 1))
        p = self.call("todo.remove", json.dumps({"id": 2}))
        self.assertEqual(p.result["count"], 1)
        self.assertFalse(self.call("todo.add", json.dumps({"text": "x", "path": "/etc/passwd"})).result["ok"])
        p = self.call("notes.write", json.dumps({"text": "hello\nworld"}))
        self.assertTrue(p.result["ok"])
        self.assertEqual(self.call("notes.read").result["text"], "hello\nworld")
        self.assertFalse(self.call("notes.write", json.dumps({"text": "x" * 20000})).result["ok"])
        self.assertTrue(os.path.exists(os.path.join(self.cfg.name, "todo.json")))
        self.assertFalse(any(n.endswith(".tmp") for n in os.listdir(self.cfg.name)))

    def test_widget_arguments_are_refused_for_network_tools(self):
        b = self.server.base
        self.configure(weather={"city": "Testville", "baseUrl": b, "geocodingBaseUrl": b})
        before = sum(self.server.hits.values())
        p = self.call("weather.now", json.dumps({"url": "https://evil.example/"}))
        self.assertEqual(p.returncode, 1)
        self.assertEqual(sum(self.server.hits.values()), before, "a refused call must not reach the network")

    def test_disabled_connector_is_not_answered(self):
        p = self.call("weather.now")
        self.assertEqual(p.returncode, 1)
        self.assertIn('"answered":false', p.stdout)

    def test_unknown_field_and_bad_values_are_refused(self):
        self.assertEqual(self.run_cli("set", "weather", "token", "x").returncode, 1)
        self.assertEqual(self.run_cli("set", "weather", "units", "kelvin").returncode, 1)
        self.assertEqual(self.run_cli("set", "github", "repos", '["../etc"]').returncode, 1)
        self.assertEqual(self.run_cli("set", "news", "maxItems", "99").returncode, 1)


if __name__ == "__main__":
    unittest.main(verbosity=2)
