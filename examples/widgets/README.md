# Example widgets

Eight `.owidget` files for `opensurface pin` / `run`. They are data: an OpenUI Lang source, a prompt and a
window size. They call named host tools only and carry no URL.

```
./build/opensurface pin examples/widgets/02-weather.owidget     # save in the config dir and open a floating window
./build/opensurface run examples/widgets/06-todo.owidget        # open it without saving
```

| File | Tools | Connector to enable |
|---|---|---|
| `01-system` | `clock.now`, `system.cpu`, `system.memory`, `system.disk` | none (always real data) |
| `02-weather` | `weather.now` | `weather` |
| `03-news` | `news.latest` | `news` |
| `04-github-versions` | `github.releases` | `github` |
| `05-calendar` | `calendar.next` | `calendar-link` (or a local ICS file in `config.json`) |
| `06-todo` | `todo.list`, `todo.add`, `todo.toggle`, `todo.remove`, `todo.clear_done` | `todo` |
| `07-notepad` | `notes.read`, `notes.write` | `notes` |
| `08-card` | `clock.now`, `weather.now`, `calendar.next`, `todo.list`, `news.latest` | any of them (each section has its own badge) |

## SAMPLE, LIVE, STALE

Each connector widget starts from sample data (`sample: true` in the `Query` default) and shows a **SAMPLE**
badge. As soon as the connector answers, the badge becomes **LIVE**; if the last refresh failed and old
data is shown, **STALE**. A widget that stays on SAMPLE means the connector is off, misconfigured or still
fetching: run `connectors list` and `connectors test <module>` (see `host/CONNECTORS.md`).

The widgets `Query` every 5 seconds; the host answers from its cache and refreshes at the connector's own
interval (60 s at the least), so this does not mean a request every 5 seconds.

## Tests

`build/host/widgets_test` checks every file (pin validity, known tools, no URL, SAMPLE when unconfigured,
data when configured, the todo buttons) and `python3 host/tests/test_widgets_gui.py` types and clicks into
the todo and notepad widgets on a private Xvfb.
