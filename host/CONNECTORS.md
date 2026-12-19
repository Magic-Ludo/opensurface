# Connectors

Connectors give widgets live data (weather, news, GitHub releases, a calendar link, a to-do list, a
notepad, one JSON value from a URL) **without letting a widget touch the network**. Each connector is
a module of the host registry (`host/modules.*`): it has configuration fields, a diagnostic and a
connection test. A widget only calls a **named host tool** (`weather.now`, `news.latest`, ...) through
`Query(...)` / `Mutation(...)`; it never chooses a URL, a path or a command.

Everything here is data in, data out: no WebView, no compilation, no shell, no script execution.

## Where things are

| What | Where |
|---|---|
| configuration | `<config dir>/connectors.json` (the CLI's config dir: `$XDG_CONFIG_HOME/opensurface`, `~/.config/opensurface`, or `%APPDATA%\opensurface`) |
| to-do list / notes | `<config dir>/todo.json`, `<config dir>/notes.json` |
| tools | `host/connectors.cpp` (hub), `host/connectors_store.cpp` (todo, notes) |
| transport | `host/net.*` (curl subprocess, hardened) |
| parsers | `host/feeds.*` (RSS/Atom), `host/ics.*` (iCalendar) |
| hand tool | `build/connectors` (list, set, test, call) |
| example widgets | `examples/widgets/*.owidget` |

`connectors.json` is separate from `config.json` because the CLI drops fields it does not know.

## The private-URL rule

A private link (a calendar's secret address, a private feed) is a secret. **The configuration keeps
the NAME of an environment variable, never the URL or its content.**

```
export MY_CALENDAR_URL='https://calendar.example.org/private/abcdef/basic.ics'   # in the shell that starts opensurface
connectors set calendar-link urlEnv MY_CALENDAR_URL
connectors enable calendar-link
connectors test calendar-link
```

- `set ... urlEnv <value>` refuses anything that looks like a URL and does not echo it.
- `calendar-link` and `json-source` have no `url` field at all. `news` accepts a plain `url` only when it
  looks public (no `token`, `key`, `secret`, `auth`, `sig`, `private`, `session`, `credential` in the
  query); otherwise use `urlEnv`.
- No message, status, log, tool result or error ever contains the URL, its query string or the variable's
  value: messages carry the host name only. The `LLM` key variables (`OPENSURFACE_LLM_API_KEY`,
  `OPENROUTER_API_KEY`) cannot be named as a `urlEnv`, and are removed from curl's environment.

## Common rules

- **https only.** `http` is accepted only for `localhost`, `127.0.0.1` and `::1` (tests).
- Credentials in a URL (`user:pass@host`) are refused.
- **Redirects**: at most 3, only to the same scheme, host and port. Anything else is an error.
- **Size cap**: `network.maxBytes` (default 1 MiB, 16 KiB to 4 MiB), enforced by curl and again by the host.
- **Timeouts**: `network.connectTimeoutSec` (default 5, 1 to 30), `network.totalTimeoutSec` (default 15, 2 to 60;
  the whole call, redirects included). curl runs with `-q` (no `.curlrc`), no proxy for loopback.
- **Refresh >= 60 s** (`refreshSeconds` below 60 is refused). A widget may `Query` every few seconds: the
  hub answers from its cache and fetches in the background, so the UI is never blocked for more than the
  first call's grace period (~0.8 s).
- **Errors**: after a failure the next attempt waits `max(Retry-After, min(30 min, 60 s * 2^(failures-1)))`.
  Old data is kept and flagged `stale: true`.
- Tool results carry `status` (`ok`, `error`, ...), `sample`, `stale`, `updatedAt`. A tool that has no data yet
  (not configured, first fetch pending, failure with nothing cached) is **not answered**: the `Query` keeps
  its default value, which the example widgets mark `sample: true` and show with a **SAMPLE** badge.
- A tool refuses any argument it does not define (a widget cannot pass `url`, `path`, ...). A refused call
  makes no request.

## Modules

`connectors.json` holds one object per module id plus an optional `network` object. Unknown fields are refused.

### clock
No configuration. `clock.now` returns `{iso, date, text, hour, minute, second, unixSeconds, utcOffsetMinutes, weekday, zone}`.

### weather (Open-Meteo)
```json
{"weather": {"enabled": true, "city": "Paris", "units": "metric", "refreshSeconds": 600}}
```
`latitude` + `longitude` replace `city` (no geocoding request). `units`: `metric` or `imperial`
(Fahrenheit, mph, inch). The city is resolved once through Open-Meteo's geocoding API and kept in memory.
Tool `weather.now` returns `{city, country, region, latitude, longitude, temperature, apparent, humidity, windSpeed,
precipitation, code, description, unit, windUnit, precipitationUnit, observedAt, high, low, forecast: [{date, high,
low, code, description}] (3 days), attribution, ...}`.

Open-Meteo's free API is for **non-commercial use**, limited to 600 calls/minute, 5000/hour, 10000/day, and requires
attribution (CC BY 4.0): the tool returns the attribution text and the example widgets show it.
`baseUrl` / `geocodingBaseUrl` exist for tests (loopback or https only).

### news (RSS 2.0, RSS 1.0/RDF, Atom)
```json
{"news": {"enabled": true, "urlEnv": "MY_FEED_URL", "maxItems": 8}}
```
Tool `news.latest`: `{title, items: [{title, link, published, date, time, summary}], count, ...}`. HTML in titles
and summaries is reduced to text; entities are decoded; DOCTYPE and external entities are ignored (no expansion);
`javascript:` and other non-http(s) links are dropped.

### github (public releases and commits)
```json
{"github": {"enabled": true, "repos": ["owner/name", "owner/other@develop"], "maxItems": 5}}
```
Up to 5 repositories. Uses the public Atom feeds `https://github.com/<owner>/<name>/releases.atom` and
`.../commits/<branch>.atom` (branch `main` unless given after `@`). No token, no API call, public repositories
only. Tools `github.releases` and `github.commits`: `{items: [{repo, title, link, published, date, time, author, summary}],
count, partialErrors, ...}` merged across repositories, newest first. One failing repository does not hide the others
(`partialErrors`).

### calendar-link (ICS over a link)
```json
{"calendar-link": {"enabled": true, "urlEnv": "MY_CALENDAR_URL"}}
```
Extends the existing `calendar.next` tool: events of the local ICS file (`config.json` `calendar.icsPath`) and of the
link are merged, sorted, limited to 5. Result: `{events: [{summary, start, end, location, date, time, allDay, startUnix,
endUnix}], count, source: "file"|"link"|"both", status, sample, stale}`. `calendar.next` still refuses any argument.

Supported: `DTSTART`/`DTEND` as UTC, floating, `TZID` (resolved from the file's own `VTIMEZONE`, standard/daylight
rules with `RRULE`), `VALUE=DATE` all-day events, `DURATION`, `STATUS:CANCELLED`, `EXDATE`, `RDATE`, `RECURRENCE-ID`
overrides, and `RRULE` with `FREQ=DAILY|WEEKLY|MONTHLY|YEARLY`, `INTERVAL`, `COUNT`, `UNTIL`, `BYDAY` (with ordinals
such as `-1FR` for monthly), `BYMONTHDAY`, `BYMONTH`, `WKST`. Recurrences are expanded up to 400 days ahead.

**Not supported** (the event is shown once, at its first occurrence, and counted in the report): `BYSETPOS`,
`BYYEARDAY`, `BYWEEKNO`, `BYHOUR/BYMINUTE/BYSECOND`, `FREQ=HOURLY|MINUTELY|SECONDLY`, and `FREQ=YEARLY` with `BYDAY`
but no `BYMONTH`. A `TZID` with no `VTIMEZONE` in the file (including Windows zone names) is read as the machine's
local time and marked `approximate`.

### todo
```json
{"todo": {"enabled": true, "maxItems": 100}}
```
Stored in `todo.json` (atomic write, at most `maxItems` <= 500, text <= 200 characters, UTF-8 only, ids never reused).
Tools: `todo.list`, `todo.add {text}`, `todo.toggle {id}`, `todo.remove {id}`, `todo.clear_done`. A corrupt file is
reported and **never overwritten**.

### notes
```json
{"notes": {"enabled": true, "maxBytes": 16384}}
```
Stored in `notes.json`. Tools: `notes.read`, `notes.write {text}` (<= `maxBytes` <= 65536; tab and newline allowed,
other control characters refused).

### json-source (level 2: one JSON value from a URL)
```json
{"json-source": {"enabled": true, "urlEnv": "MY_JSON_URL",
                 "values": {"users": "stats.users", "first": "items[0].name"}}}
```
Up to 16 named values, each a path of at most 8 segments (`a.b[0].c`, optional leading `$.`). Tool `json.values`:
`{values: {users: 42, first: "x"}, missing: [names not found], ...}`. Only strings, numbers and booleans are
returned: an object or array at the path counts as missing; strings are sanitized and cut at 200 characters.

## Tools and the model

The system prompt lists enabled tools from the host registry with their argument objects and
statement types. A model reads a tool through `Query` with `{}`. It declares `todo.add` and
`notes.write` with `{text: string}`, `todo.toggle` and `todo.remove` with `{id: integer}`, and
`todo.clear_done` with `{}` as `Mutation` statements. A button can run a write with `@Run` and
then rerun the read query to refresh the view. A disabled connector's tools answer `tool-not-found`.

The setup TUI edits connector settings on its Modules screen. **Test connection** probes the
selected settings, and **Review & Save** writes them to `connectors.json`. In a terminal command,
`opensurface doctor --test-connection` probes enabled connectors. `opensurface reset <module>`
restores the module's settings.

## The `connectors` tool

```
connectors [--config-dir DIR] list                      state of every module (no network)
connectors show [module]                                configuration (names only)
connectors set <module> <field> <value> [--string]      JSON value when it parses, else text
connectors unset <module> [field]
connectors enable|disable <module>
connectors test [module ...]                            one real request per enabled network module
connectors call <tool> [json-args] [--wait]             prints the result as JSON
connectors fetch --url-env VAR [--connect-timeout N] [--max-time N] [--max-bytes N]
```

`test` prints `PASS <module>: ...` / `FAIL <module>: ...` with a `fix:` line; the exit code is 1 on any failure.
`call --wait` waits up to 25 s for the first answer (without it, a first call returns after ~0.8 s and prints
`{"ok":false,...}` if nothing has arrived yet).

## Tests (no real network)

| Gate | Command |
|---|---|
| unit: parsers, ICS, config, hub with a fake transport, stores | `build/host/connectors_test` |
| transport and modules against a local fake HTTP server (slow, oversized, redirects, 429/5xx, RSS/Atom/ICS/JSON) | `python3 host/tests/test_connectors.py` |
| example widgets: pin-valid, SAMPLE badge, data when configured, todo editing | `build/host/widgets_test` |
| the todo and notepad widgets clicked on a private Xvfb | `python3 host/tests/test_widgets_gui.py` |
