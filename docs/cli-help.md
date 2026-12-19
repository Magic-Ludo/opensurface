# Command help, as printed by the binary

Every page below is the unedited output of `opensurface <page> --help` (`opensurface --help` for the first),
from the binary built at commit `7beae10` with a fresh configure and build, run with an empty environment
apart from `PATH`, a temporary `HOME` and `LANG=C.UTF-8`, stdout on a pipe (no colour, lines wrapped at 80
columns). Each command exited 0. A missing or unknown command prints the help on stderr and exits 2.

## `opensurface --help`

```text
OpenSurface — native C++/FLTK widgets from OpenUI Lang

Usage
  opensurface <command> [arguments] [options]
  opensurface "<request>" --live [options]

Widgets (no network)
  demo [scene]             Replay the example scenes (REPLAY badge)
  pin <scene|file>         Save a widget and open it in its own window
  run <file.owidget>       Reopen a saved widget
  list                     List the pinned widgets
  unpin <name>             Delete a pinned widget

Language model (network, through curl)
  "<request>" --live       Stream a new widget into a conversation window
  edit <name> "<change>"   Patch a pinned widget, validated before saving

Configuration
  setup                    Guided configuration in 4 steps
  doctor                   Check the configuration, with repair hints
  reset                    Restore modules to their defaults

Modules
  llm              LLM (URL, model, key from an environment variable)
  system-tools     Read-only host tools (system.*, clock.now)
  display          Display (scale, theme)
  calendar-file    Local .ics calendar (calendar.next tool, no RRULE)
  clock            Clock (clock.now: time, date, weekday, UTC offset)
  weather          Weather (Open-Meteo, city or coordinates)
  news             News (RSS/Atom feed)
  github           GitHub releases and commits (public Atom feeds)
  calendar-link    Calendar link (.ics URL from an environment variable, TZID
                   and RRULE)
  todo             Todo list (todo.json in the config directory)
  notes            Notepad (notes.json in the config directory)
  json-source      Generic JSON source (URL from an environment variable, values
                   by path)

Options
  --library FILE           Component library (alias --lib)
  --scale X                Display scale, e.g. 1.5
  --system-frame           Window-manager border (--no-system-frame refuses it)
  --timeout N              Idle timeout of the model, 1 to 600 s (--live, edit)
  --stream                 Show the text as it streams, on stderr (--live, demo)
  -h, --help               This help, or the help of one command

Examples
  opensurface demo
  opensurface pin 01-system-monitor
  opensurface "A system monitor" --live
  opensurface edit 01-system-monitor "Add a disk gauge"
  opensurface edit --help

The API key is read from the environment variable OPENSURFACE_LLM_API_KEY (for
openrouter.ai only, OPENROUTER_API_KEY is the fallback).
```

## `opensurface demo --help`

```text
Usage
  opensurface demo [scene] [options]
  opensurface demo --selftest [scene]
  opensurface demo --selftest-core [scene]

Replays the OpenUI Lang stream of the playlist scenes (REPLAY badge) with chunk
and byte counters. The system metrics shown are real. No network.

Keys: Space pause, R replay, N next scene, P previous scene, + and - speed.

Options
  --seed N           Seed of the random chunking
  --chunk MIN:MAX    Chunk sizes of the replayed stream (default 8:32)
  --speed x0.25..x8  Start speed: x0.25 x0.5 x1 x2 x4 x8 (x1 = about 200
                     bytes/s)
  --scenes DIR       Folder of the scenes (its playlist.json is used when
                     present)
  --playlist FILE    Play the scenes listed in that playlist file
  --no-playlist      Play every scene folder in name order instead
  --library FILE     Component library (alias --lib)
  --scale X          Display scale (else OPENSURFACE_SCALE, config, auto)
  --stream           Write the replayed source text to stderr as it streams,
                     with chunk and byte counts
  --selftest         Check the rendering (needs a display)
  --selftest-core    Check the parsing only (no display)

Examples
  opensurface demo
  opensurface demo system-monitor --speed x2
  opensurface demo --stream
```

## `opensurface pin --help`

```text
Usage
  opensurface pin <scene|file.oui|file.owidget> [options]

Saves the widget in the config directory, then opens it in a window of its own
(a separate process). No network.

Options
  --scenes DIR       Folder of the scenes
  --library FILE     Component library (alias --lib)
  --scale X          Display scale (else OPENSURFACE_SCALE, config, auto)
  --system-frame     Window-manager border (automatic under WSL)
  --no-system-frame  Refuse that border

Examples
  opensurface pin 01-system-monitor
  opensurface pin my-widget.oui --scale 1.5
```

## `opensurface run --help`

```text
Usage
  opensurface run <file.owidget> [options]

Reopens a saved widget. The file is checked every second and reloaded when it
changes (typed input is lost). No network.

Options
  --library FILE     Component library (alias --lib)
  --scale X          Display scale (else OPENSURFACE_SCALE, config, auto)
  --system-frame     Window-manager border (automatic under WSL)
  --no-system-frame  Refuse that border

Examples
  opensurface run ~/.config/opensurface/widgets/NAME.owidget
```

## `opensurface list --help`

```text
Usage
  opensurface list [--library FILE]

Lists the pinned widgets: name, theme and request. No network.

Options
  --library FILE  Component library (alias --lib)

Examples
  opensurface list
```

## `opensurface unpin --help`

```text
Usage
  opensurface unpin <name|scene path|file.owidget>

Deletes a pinned widget. A wrong name lists the valid ones. No network.

Examples
  opensurface unpin 01-system-monitor
```

## `opensurface edit --help`

```text
Usage
  opensurface edit <name> "<instruction>" [--library FILE] [--timeout N]

Asks the model for a patch of the widget and validates it (one correction turn).
The previous version is kept in <name>.owidget.bak. Nothing is written when the
result is not valid, or when the answer breaks off.

Options
  --library FILE  Component library (alias --lib)
  --timeout N     Seconds without data before giving up, 1 to 600 (else
                  llm.idle_timeout_seconds, default 30)

Examples
  opensurface edit 01-system-monitor "Add a disk gauge"

Exit codes
  0    Saved
  1    Patch refused
  2    Usage, widget or file
  3    API key missing, or URL or header refused
  4-6  The call failed (network, HTTP status or broken stream)
```

## `opensurface --live --help`

```text
Usage
  opensurface "<request>" --live [options]

Streams a widget into a window that stays a conversation: an action of the
widget is sent back to the model. Uses the network through curl.

A request waits up to 10 s to connect, then lives as long as data keeps
arriving: it stops after N seconds without one byte (an SSE comment counts), and
never lasts more than 600 s. N is llm.idle_timeout_seconds, a whole number from
1 to 600 (default 30): set it in opensurface setup, or for one run with
--timeout N.

  OPENSURFACE_LLM_API_KEY  API key, from the environment only
  OPENROUTER_API_KEY       Fallback, read for openrouter.ai and no other host
  OPENSURFACE_LLM_API_URL  Wins over the configured URL
  OPENSURFACE_LLM_MODEL    Wins over the configured model

Options
  --library FILE     Component library (alias --lib)
  --scale X          Display scale (else OPENSURFACE_SCALE, config, auto)
  --system-frame     Window-manager border (automatic under WSL)
  --no-system-frame  Refuse that border
  --timeout N        Seconds without data before giving up, 1 to 600 (else
                     llm.idle_timeout_seconds, default 30)
  --stream           Write the model's text to stderr as it arrives, with chunk
                     and byte counts

Examples
  opensurface "A system monitor" --live
  opensurface "A clock" --live --stream

Exit codes
  0    Window closed
  2    Usage or library
  3    API key missing, or URL or header refused
  4-6  The first call failed (network, HTTP status, idle timeout or broken
       stream)
```

## `opensurface setup --help`

```text
Usage
  opensurface setup [--yes | --non-interactive] [--test-connection]

Configures in 4 steps: language model (OpenRouter, a compatible URL or a local
server, with the idle timeout), host tools, display, calendar. Writes
config.json, never a key.

Modules
  llm              LLM (URL, model, key from an environment variable)
  system-tools     Read-only host tools (system.*, clock.now)
  display          Display (scale, theme)
  calendar-file    Local .ics calendar (calendar.next tool, no RRULE)
  clock            Clock (clock.now: time, date, weekday, UTC offset)
  weather          Weather (Open-Meteo, city or coordinates)
  news             News (RSS/Atom feed)
  github           GitHub releases and commits (public Atom feeds)
  calendar-link    Calendar link (.ics URL from an environment variable, TZID
                   and RRULE)
  todo             Todo list (todo.json in the config directory)
  notes            Notepad (notes.json in the config directory)
  json-source      Generic JSON source (URL from an environment variable, values
                   by path)

Options
  --yes              Keep the current values and ask nothing
  --non-interactive  Same as --yes
  --test-connection  Test the model and enabled connectors

Examples
  opensurface setup
  opensurface setup --yes

Exit codes
  0    Configuration written
  1    Cancelled or not written
  2    Usage
```

## `opensurface doctor --help`

```text
Usage
  opensurface doctor [--test-connection]

Checks every module and prints one row each: OK, WARN or FAIL, with a repair
line under each failure, then shows the LLM idle timeout. Changes nothing.

Modules
  llm              LLM (URL, model, key from an environment variable)
  system-tools     Read-only host tools (system.*, clock.now)
  display          Display (scale, theme)
  calendar-file    Local .ics calendar (calendar.next tool, no RRULE)
  clock            Clock (clock.now: time, date, weekday, UTC offset)
  weather          Weather (Open-Meteo, city or coordinates)
  news             News (RSS/Atom feed)
  github           GitHub releases and commits (public Atom feeds)
  calendar-link    Calendar link (.ics URL from an environment variable, TZID
                   and RRULE)
  todo             Todo list (todo.json in the config directory)
  notes            Notepad (notes.json in the config directory)
  json-source      Generic JSON source (URL from an environment variable, values
                   by path)

Options
  --test-connection  Test the connections of enabled connectors

Examples
  opensurface doctor
  opensurface doctor --test-connection

Exit codes
  0    No failure (warnings allowed)
  1    At least one failure
  2    Usage
```

## `opensurface reset --help`

```text
Usage
  opensurface reset <module | --all | --failed> [--widgets] [--yes]

Restores each selected module's configuration defaults. Environment variables
are never changed.

Modules
  llm              LLM (URL, model, key from an environment variable)
  system-tools     Read-only host tools (system.*, clock.now)
  display          Display (scale, theme)
  calendar-file    Local .ics calendar (calendar.next tool, no RRULE)
  clock            Clock (clock.now: time, date, weekday, UTC offset)
  weather          Weather (Open-Meteo, city or coordinates)
  news             News (RSS/Atom feed)
  github           GitHub releases and commits (public Atom feeds)
  calendar-link    Calendar link (.ics URL from an environment variable, TZID
                   and RRULE)
  todo             Todo list (todo.json in the config directory)
  notes            Notepad (notes.json in the config directory)
  json-source      Generic JSON source (URL from an environment variable, values
                   by path)

Options
  --all      Every module
  --failed   Only the modules that fail in doctor
  --widgets  Also delete the pinned .owidget files (listed first)
  --yes      Do not ask for confirmation

Examples
  opensurface reset display
  opensurface reset --failed --yes

Exit codes
  0    Done
  1    Cancelled or failed
  2    Usage
```
