# OpenUI Lang spec coverage (audit of 2026-12-17, updated 2026-12-18)

Scope: `spec/language.md` (sections 1 to 10) and `spec/prompt.md` (sections 2 to 7) of
`thesysdev/openui` at commit `59610d094a9075381c594b40d3d3753655df537e`, and the library
`packages/react-ui/src/genui-lib/` at the same commit.
`fixtures/upstream-1.0` is identical to `spec/fixtures/1.0` (`diff -rq` shows no difference).

Audited code. Two layers, kept apart on purpose:

- **Proof re-run 2026-12-18 at commit `7beae101a2082fea04d7d1701f4139b69eba90b0`** (`wave15-integ`, which
  adds the idle timeout, `--stream` and the help wrapping to the code below). Only the eight ids P4.1, P4.3,
  L6.9, L6.10, L6.16, L6.21, L8.13 and P6.2 were checked again: for each, the test that proves it was
  run in the 36-gate run and the lines it printed are quoted in the row (in the "Re-run at `7beae10`"
  sentence). No other row was re-read, and the gates table counts below are those of that run.
- **Updated 2026-12-18, commit `f3f5e909d650bd054b15017beaa549571fc64405`** (`wave15-integ`, the
  integration of the demo, render, connectors and CLI branches). Re-read against that commit: the rows
  listed in "Update of 2026-12-18" below, the `Table`, `Tabs`, `TabItem`, `Accordion`,
  `AccordionItem`, `PieChart` rows, the ten other component rows named in that section, the component
  counts, and the gates table. Their proof is a test or a command given in the row.
- **Everything else** (every other row, every `file:line` reference, every check count quoted inside a
  row) dates from the 2026-12-17 audit of commit `b25e9a559f7aa76d0c9b7749805e526ee387fe74` plus the
  then-uncommitted working-tree changes, and was **not read again**. Line numbers have moved since
  (waves 12 to 15 changed `cli/`, `host/`, `renderer/` and `scenes-upstream/`); a count such as
  "41 checks" inside an old row is the count of that day, the current counts are in the gates table.
  The documentation pass of 2026-12-18 changed documents and scripts only; no code was fixed.

Method of the 2026-12-16/17 audit (the rows named in the update section were redone the same way on
2026-12-18): each row was re-read against the code of the day, then proved
by an executed repository gate, an executed repository test, a cited `file:line`, or a throwaway
probe whose input and observed output are in the appendix. No row is left without proof.

## Summary

- Conformance still passes (59 cases, 0 failures), and level 2 still runs on `openui::Session`;
  the FLTK renderer now delegates every click to that same `Session`
  (`renderer/fltk/openui_fltk.cpp:487` `buildSession`, `renderer/fltk/openui_fltk.cpp:556`
  `executeAction`), so the old core/renderer split for actions, forms and mutations is closed.
- **None of the six crash inputs K1 to K6 crashes any more.** Each degrades to an error value
  under the bounds in `core/include/openui/core.hpp:142` and `docs/limits.md` (see "Crashes").
- The renderer registers 49 component names: 48 of the 82 names of `openuiLibrary` (measured by
  `components_report`, 48 registered, 34 not), plus `Metric`, which exists only in the fixtures
  library. Under the strict rule below, the 82 names are **22 faithful, 26 partial, 34 not rendered**
  (see "Upstream library" for the calculation; 22 / 26 / 38 on the 86-name union).
- Scenes: `scenes-upstream/` holds **5 upstream scenes** (`01-dashboard` to `05-system-monitor`) and
  **4 scenes written for this project** (`06-collections` to `09-task-board`). They are never
  presented as nine upstream scenes in this document.
- What still blocks full coverage, in order: the missing error object fields and error emission
  (L8.17, L8.18, P4.9), query dependency waiting, `query-cycle` and the `__openui_*` keys
  (L6.3 to L6.7, L8.6), `tool-error`/`mcp-error` (L8.14), and the 34 unrendered components (38 with the four chat-library names).

Row counts of the matrices below (counted automatically; one row may group several rules):

| Status | language.md | prompt.md |
|---|---|---|
| tested | 79 | 21 |
| untested | 16 | 2 |
| partial | 13 | 4 |
| absent | 12 | 1 |
| n/a | 1 | 3 |
| **rows** | 121 | 31 |

## Gates executed for this document

Two runs. **Current**: 2026-12-18, commit `f3f5e90` (documents and scripts only differ from it), fresh
build directories `build-docs` (Linux, Release) and `build-win-docs` (mingw, full build, no `--target`),
Xvfb on `:99` (free per `xdpyinfo`), `FLTK_BACKEND=x11`, produced by `scripts/run-gates.sh build-docs
--win build-win-docs`: 36 gates, 0 failed (at `7beae10`; 31 at `f3f5e90`). **Audit**: the 2026-12-17 run on `build-audit` that most rows
below were written against. In the rows, `$B` stands for `build-docs`. Raw counts, as printed:

| Gate | Current (`7beae10`) | Audit (2026-12-17) |
|---|---|---|
| `cmake --build build-docs -j` / mingw `cmake --build build-win-docs -j` | exit 0, 0 `warning:` lines / exit 0, 0 `warning:` lines | exit 0 / exit 0 |
| `conformance fixtures/upstream-1.0 --chunks 100` | 59 passed, 0 failed, 0 skipped, chunk-fuzz mismatches: 0 | same |
| `scenecheck fixtures/upstream-1.0/library.json scenes` | 7 `OK` lines, no `FAIL` | OK on 7/7 |
| `scenecheck libraries/openui-default.library.json scenes-upstream` | 9 `OK` lines, no `FAIL` | OK on 6/6 |
| `fuzz fixtures/upstream-1.0` | 2061 checks passed, 0 failed; 2000 randomized inputs, 0 crashes | same |
| `opensurface demo --selftest` (Xvfb) / `--selftest-core` (no display) | 8 scene(s), 0 failure(s); 56 / 30 demo checks, 0 failed | 7 scene(s) |
| `spike --scene scenes --selftest` | 7 scene(s), 0 with failures; Surface action checks: 14 checks, 0 failed | same |
| `spike --scene scenes-upstream --lib libraries/openui-default.library.json --selftest` | 9 scene(s), 0 with failures; Surface action checks: 14 checks, 0 failed | not in the table |
| `floatwin_selftest` | **23** check(s), 0 failure(s) | 18 check(s) |
| `components_selftest` | 676 checks, 0 failed | 556 checks |
| `prompt_test` / `conversation_test` / `config_test` / `modules_test` | 52 / 28 / 77 / 44 checks, 0 failures | 41 / 28 / 48 / 43 |
| `live_test` / `query_surface_test` | 41 / 11 checks, 0 failures | 33 / 11 |
| `host_tools_test` / `query_test` | 22 / 28 checks, 0 failures | 17 / 28 |
| `tui_test` / `connectors_test` / `widgets_test` | 118 / 275 / 162 checks, 0 failures | not in the table |
| `help_test` / `stream_test` / `transport_test` | 31 / 13 / 11 checks, 0 failures | not in the table (new gates) |
| `tests/test_edit.py` / `tests/test_live.py` | Ran 32 tests, OK / Ran 11 tests, OK | 32 / 5 |
| `tests/test_cli.py` / `tests/test_transport.py` / `tests/test_tui.py` / `tests/test_ui_language.py` | Ran 39 / 24 / 8 / 6 tests, OK | not in the table |
| `tests/test_timeouts.py` / `tests/test_stream.py` | Ran 13 / 7 tests, OK | not in the table (new gates) |
| `host/tests/test_connectors.py` / `host/tests/test_widgets_gui.py` | Ran 37 / 2 tests, OK | not in the table |

`tests/test_live.py` was also run ten times in a row on `build-docs`: 10 of 10 runs passed (11 tests
each, about 10.8 s per run).

## Update of 2026-12-18: rows advanced since the audit

The eleven ids below are the ones where wave 15 (tool-aware prompt, connectors and to-do widget, demo
playlist, renderer end-of-stream state) changed what the proof can say. A status is stated only where
it differs from before. The reports of the individual wave sessions were not available to this
update; the ids were taken from the task statement and completed from the code and the tests, so an id
that a wave report claims and that is not here has no proof in this file yet.

| ID | Before | Now | What changed, and the proof (test, command; `$B` = `build-docs`) |
|---|---|---|---|
| P4.1 | tested (41 checks) | tested | The prompt names the configured tools with their argument objects and kinds; `Mutation` is taught only when a write tool exists. `prompt_test` 52 checks, `live_test` 41 checks (`$B/cli/prompt_test`; `DISPLAY=:99 FLTK_BACKEND=x11 $B/cli/live_test`) Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| P4.3 | partial | partial | `PromptTool` gained `arguments` and `mutation`; three of the four named options exist and are tested; `inlineMode` still does not exist (`grep -rn inlineMode cli core` is empty). `$B/cli/prompt_test` Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| L6.9 | tested (`Session`) | tested (`Session`, plus the renderer through L6.10) | `$B/host/widgets_test` (162 checks, no display): the to-do and notepad widgets add, toggle, delete and save through `Mutation` + `@Run` on a `Session` and a local store Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| L6.10 | tested | tested | `python3 host/tests/test_widgets_gui.py` (2 tests): the same widgets in the FLTK renderer on a private Xvfb, XTest clicks, store checked on disk. The text drawn after the refetch is not asserted Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| L6.16 | tested | tested | `Action([@Run(addM), @Run(todos), @Reset($newText)])` in `examples/widgets/06-todo.owidget`: re-read proved on a `Session` by `widgets_test`, run in the renderer by `test_widgets_gui.py` (disk only) Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| L6.21 | tested | tested | A disabled or foreign tool is unknown to the host (`modules_test`, `connectors_test`) and a call to it is reported as `tool-not-found` with `toolName` (`prompt_test`). `$B/cli/modules_test`, `$B/host/connectors_test`, `$B/cli/prompt_test` Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| L8.13 | tested | tested | same proof as L6.21 Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| P6.2 | tested | tested | `replyErrors` reports a `Mutation` of a read tool, a `Query` of a write tool and a call to a disabled tool as `tool-not-found` objects. `$B/cli/prompt_test`, `$B/cli/conversation_test` (28 checks), `python3 tests/test_edit.py` (32 tests) Re-run at `7beae10` with the printed lines quoted in the detail row of this id below. |
| L4.9 | tested | tested | `spike --scene scenes-upstream ... --selftest` now reports 9 scenes, 0 with failures (`docs/status.md` recorded 1 of 9 failing, `03-tabs-accordion`, at `12706c4`; the renderer change `ff8d130` came after). Reached by a recorded deviation, see `Tabs` and `Accordion` |
| P6.3, L6.17 | tested (33 checks, 5 tests) | tested | Count refresh only: `live_test` 41 checks, `test_live.py` 11 tests. `$B/cli/live_test`, `python3 tests/test_live.py` |

Component rows reclassified by this update (details in the table below): `Table`, `Tabs`, `TabItem`,
`Accordion`, `AccordionItem`, `PieChart` from faithful to partial, as asked; `Button`, `Input`,
`TextArea`, `Select`, `RadioGroup`, `SwitchGroup` from faithful to partial after reading the upstream
sources (not asked; see the calculation).

## Legend

| Status | Meaning |
|---|---|
| **tested** | implemented, and at least one executed repository test above exercises it |
| **untested** | code present, no repository test verifies it (a probe may have observed it) |
| **partial** | part is missing, or a deviation from the spec was observed |
| **absent** | no code |
| **n/a** | the requirement binds the model or a library author, not this client |

References: `C:errors/005` = a case of `fixtures/upstream-1.0`; `spike:[02] ...` = a check of
`spike --scene scenes --selftest`; `Q:` = `host/tests/query_test.cpp`; `QS:` =
`host/tests/query_surface_test.cpp`; `H:` = `host/tests/host_tools_test.cpp`; `E:` =
`tests/test_edit.py`; `F:` = a named check of `tools/fuzz.cpp` (run by the `fuzz` gate);
`CS:` = a named check of `renderer/fltk/components/selftest.cpp` (run by `components_selftest`);
`S-...` = a throwaway probe outside the repository, with its input and output in the appendix.
A probe proves the behaviour of the day; it is not a regression test.

Files: `parse` = `core/src/parse.cpp`, `eval` = `core/src/eval.cpp`, `js` = `core/src/js.cpp`,
`fltk` = `renderer/fltk/openui_fltk.cpp`, `query` = `renderer/fltk/query.cpp`,
`prompt` = `cli/prompt.cpp`, `client` = `cli/client.cpp`.

## Crashes (K1 to K6): current status

Every input was re-run for this audit (`/tmp/audit_probe`, `/tmp/audit_crash`, one mode per
process, `timeout 20`). None aborts, segfaults or grows without bound any more. The bounds are
declared in `core/include/openui/core.hpp:142` (`kMaxParseDepth` 256, `kMaxRefChain` 256,
`kMaxEvalNodes` 100000, `kMaxArgs` 1024) and explained in `docs/limits.md`.

| # | Input | Status now | Observed for this audit | Fix (file:line) |
|---|---|---|---|---|
| K1 | `x = [[1]]` then `x.99999999999999999999` | fixed | probe prints `K1 SURVIVED`, root renders, no error; F:`K1 huge member index` passes | overflow-safe numeric member, `eval.cpp:326` |
| K2 | `root = ` followed by 200,000 `[` | fixed | probe prints `K2 SURVIVED hasRoot=0 errors=1 (no-root)`, exit 0; F:`K2 deep nesting survives` passes | parser depth bound, `parse.cpp:653`, degrades to `null` |
| K3 | chain of 100,000 references `a0 = a1`, `a1 = a2`, ... (probe: 5,000 links to `Text`) | fixed | probe prints `K3 SURVIVED hasRoot=1`, exit 0; F:`K3 long reference chain survives` passes | chain bound reads as unresolved, `eval.cpp:180` |
| K4 | host function (or host tool) that throws | fixed | probe prints `K4 SURVIVED ... runtime-error`; F:`K4 throwing host function` and F:`K4 throwing host tool` pass | `try/catch (...)` to `runtime-error`, `eval.cpp:733` (functions), `eval.cpp:1556` (tools) |
| K5 | `q = Query("t", {x: "\uD800"}, {})` (lone surrogate) | fixed | probe prints `K5 SURVIVED`, Session records 1 tool call, 0 errors, exit 0; F:`K5 lone surrogate replaced`, F:`K5 surrogate in query args` pass | lone surrogate stored as U+FFFD, `parse.cpp:373`; JSON conversion sanitizes, `eval.cpp:1244` |
| K6 | `aN = Stack([aN+1, aN+1])` over 18 levels (438 bytes) | fixed | probe prints `K6 SURVIVED ... runtime-error`, 0.37 s, 27,040 KiB maximum resident (`/usr/bin/time -v`); F:`K6 node budget stops expansion` passes | node budget stops the build with one `runtime-error`, `eval.cpp:224` |

No K input remains open. The rows they blocked (L1.15, L1.17, L3.14, L8.10, L10.1, L10.3) are
marked accordingly below.

## language.md

### Section 1: Grammar

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L1.1 | 1.2 `]]>openui:` marker lines accepted, only the content is rendered | tested | `parse.cpp:127` (`parseMarkers`), `parse.cpp:232` (`prepareSource` keeps the last content section) | F:`last content section wins`, F:`context section never renders`; S-markers: root text `GOOD`, the `FROM-CONTEXT` program never renders |
| L1.2 | 1.2 Fence extraction (multiple blocks, unclosed block, ``` inside a string in a block) | tested | `parse.cpp:247` | C:grammar/003, C:streaming/005, C:editing/005 (conformance gate, 59 passed) |
| L1.3 | 1.2 `openui-js` ignored, inline triple backtick, code after the tag | untested | `parse.cpp:315` (skips `openui-js`), `parse.cpp:266` (inline code is not a fence) | S-fences: program renders correctly; no repository test names this case |
| L1.4 | 1.2 A ``` line inside a string outside a block is part of the string | tested | `parse.cpp:259` (string state tracked outside blocks) | F:`fence line inside a string`; S-fence-string: `Text` value is `a\n```\nb`, not truncated |
| L1.5 | 1.2 `//` and `#` comments, except inside strings; trimming | tested | `parse.cpp:63` (`stripComments`) | C:grammar/004 (conformance gate) |
| L1.6 | 1.3 Identifiers, keywords, `$` and `@` with no other meaning (MUST NOT) | tested | `parse.cpp:395` (`tokenize`) | C:grammar/008, C:state/001 (conformance gate) |
| L1.7 | 1.3 Reserved names forbidden to libraries (MUST NOT) | absent | no check in `eval.cpp:31` (`Library::fromJson`) | code read: natives win in `eval.cpp:590` with no library-name validation |
| L1.8 | 1.3 Operators; single `&` and `\|` | untested | `parse.cpp:442` (single `&`/`\|` tokenize as `And`/`Or`) | code read; no `.oui` in the fixtures or scenes contains a single `&` or `\|` |
| L1.9 | 1.3 Strings and escapes, implicit closing | tested | `parse.cpp:458`, `parse.cpp:477` | C:grammar/005, C:streaming/006 (conformance gate) |
| L1.10 | 1.3 Numbers, the `-` rule, unknown character skipped | tested | `parse.cpp:500` | C:grammar/006 (conformance gate) |
| L1.11 | 1.4 Statements, a line without `=` skipped, continuation (brackets, strings, ternary) | tested | `parse.cpp:930` (`buildInner` via `parseProgram`) | C:entry/006, C:streaming/003, C:grammar/004 (conformance gate) |
| L1.12 | 1.4 Same boundaries in batch and in stream (MUST) | tested | `eval.cpp:1117` (`parse` = one chunk + `end`) | `conformance --chunks 100`: 5,800 chunkings, 0 mismatches |
| L1.13 | 1.4 Same boundaries for edit merging (MUST) | untested | `eval.cpp:1332` (`splitSource` reuses sections 1.2/1.4) | code read; no `editing/` case uses a multi-line ternary |
| L1.14 | 1.5 Operands, object keys, optional commas, precedence | tested | `parse.cpp:600` | C:grammar/008 (conformance gate) |
| L1.15 | 1.5 Member access and indexing | tested | `eval.cpp:318` (`member`), `eval.cpp:349` (`index`) | C:grammar/009, C:evaluation/006; K1 fixed (see Crashes) |
| L1.16 | 1.5 `$name = expr` inside an expression | untested | `eval.cpp:301` (`EK::Assign` writes the state store) | code read; no fixture or scene test exercises it |
| L1.17 | 1.6 Full grammar, only the faulty statements are lost (MUST) | tested | `parse.cpp:653` (depth bound degrades one expression to `null`) | `grammar/` fixtures (conformance gate); K2 fixed (see Crashes) |

### Section 2: Program model

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L2.1 | 2.1 Classification Query / Mutation / state / value | tested | `eval.cpp:1379` (merge scan), statement kinds in `core/src/internal.hpp` (`SK`) | C:evaluation/001, C:evaluation/012 (conformance gate) |
| L2.2 | 2.1 `inline-reserved` in value position | tested | `eval.cpp:262` | C:errors/010 (conformance gate) |
| L2.3 | 2.1 `Query` in a ternary branch: null without error | tested | `eval.cpp:276` (branches evaluated with `valuePos=false`) | F:`query in ternary branch`; S-ternary: no `inline-reserved`, child reads `null` |
| L2.4 | 2.2 Entry `root`, fallback to the root component, `no-root` | tested | `eval.cpp:973` | C:entry/001 to C:entry/007 (conformance gate) |
| L2.5 | 2.2 Entry absent during the stream: no error | untested | `eval.cpp:1001` (the `no-root`/`parse-failed` error is final-only) | code read; intermediate renders are compared for layout only (spike streaming checks), never for this error |
| L2.6 | 2.2 Fatal `no-root`: nothing is displayed (renderer side) | partial | `fltk:314` (a final result without a root keeps what is displayed) | code read of `Surface::refresh`; no repository test asserts the blanking |
| L2.7 | 2.3 References, hoisting, cycle, unresolved element removed | tested | `eval.cpp:168` (`evalRef`) | C:evaluation/003, C:errors/012 (conformance gate) |
| L2.8 | 2.3 No `required` error caused only by unresolved references during the stream (SHOULD) | tested | `eval.cpp:284` (unresolved member keeps the flag), `eval.cpp:146` (streaming errors deferred) | F:`unresolved member stays silent while streaming`; S-member-stream: snapshot has no `null-required` |
| L2.9 | 2.3 Orphans | tested | `eval.cpp:1027` | C:errors/003, C:entry/007 (conformance gate) |
| L2.10 | 2.3 Reachability through Query/Mutation arguments | untested | `eval.cpp:825` (`collectRefs` walks Query/Mutation args), `eval.cpp:1033` (non-value statements always visited) | code read; no dedicated fixture isolates this path |
| L2.11 | 2.4 The last definition wins | tested | `eval.cpp:940` (winners by last index) | C:evaluation/004 (conformance gate) |
| L2.12 | 2.4 A pending statement does not replace a complete one | untested | `core/src/internal.hpp` (`RawStmt::complete`) | code read; observable only mid-stream, no repository test covers it |

### Section 3: Evaluation

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L3.1 | 3.1 Coercions, truthiness, loose equality | tested | `js.cpp:213` (`toNumber`), `js.cpp:225` (`truthy`), `js.cpp:260` (`looseEquals`) | C:evaluation/005 (conformance gate) |
| L3.2 | 3.1 ToNumber / Number::toString identical to ECMA-262 (MUST) | partial | `js.cpp:48` (`jsNumberToString`), `js.cpp:105` (`trimJsSpace`, full ECMA white space), `js.cpp:337` (`localeCompare`) | F:`unicode spaces in number conversion` passes (S-nbsp now reads `5`); `localeCompare` stays a documented approximation, `js.cpp:281` |
| L3.3 | 3.2 Operators | tested | `eval.cpp:364` (`evalBinary`) | C:evaluation/005, C:grammar/008 (conformance gate) |
| L3.4 | 3.2 Strings, numbers, booleans in component position rendered as text | partial | `renderer/fltk/components/base.cpp:51` (`show` formats scalars), kids are synced as components only (`fltk:244`) | code read: a scalar child of a free slot is not drawn as a text widget; no selftest covers a bare literal child |
| L3.5 | 3.3 Member, pluck, `.length`, null | tested | `eval.cpp:318` | C:evaluation/006 (conformance gate) |
| L3.6 | 3.4 `@Count`, `@Sort`, `@Filter ==`, `@Sum`, `@Round` | tested | `eval.cpp:591`, `eval.cpp:610`, `eval.cpp:632`, `eval.cpp:664` | C:streaming/001, C:evaluation/008; spike scene checks (conformance + spike gates) |
| L3.7 | 3.4 `@First @Last @Avg @Min @Max @Abs @Floor @Ceil`, other `@Filter` operators | untested | `eval.cpp:592` to `eval.cpp:672` | S-natives probe conforms (appendix); no fixture isolates these operators |
| L3.8 | 3.4 Dotted paths in field arguments, `@Round` on nested lists | untested | `eval.cpp:90` (`pathGet`), `eval.cpp:577` (`roundList` recurses) | code read; no repository test covers either |
| L3.9 | 3.5 `@Each` (scope, shadowing, non-array) | untested | `eval.cpp:673` | S-each probe conforms (appendix); F:`executeAction on an @Each button` covers only the action capture (L3.10) |
| L3.10 | 3.5 A template action captures its element | tested | `eval.cpp:749` (`sourceOf` keeps `loops`), `eval.cpp:901` (`evaluateStep`) | F:`executeAction on an @Each button: the loop item is kept across steps` passes |
| L3.11 | 3.6 Host function called, `unknown-function`, null argument silent | tested | `eval.cpp:725`, `eval.cpp:745` | C:evaluation/010, C:evaluation/011, C:errors/002 (conformance gate) |
| L3.12 | 3.6 Literal arguments checked | tested | `eval.cpp:761` (`checkArgs`) | C:errors/014 (conformance gate) |
| L3.13 | 3.6 Parameter defaults | tested | `eval.cpp:773` (a missing argument takes its `default`) | F:`param default applied`; S-func-default: `@Pad("a")` now receives `w=4` |
| L3.14 | 3.6 Exception or wrong return type: `runtime-error` | tested | `eval.cpp:733` (throw), `eval.cpp:739` (return-type check) | K4 fixed; F:`K4 throwing host function` passes (see Crashes) |
| L3.15 | 3.6 During the stream, argument errors deferred | tested | `eval.cpp:149` (deferred codes), `eval.cpp:789` | F:`function arg error deferred while streaming`, F:`enum error deferred while streaming` pass |
| L3.16 | 3.6 Function-name collision forbidden (MUST NOT); purity (MUST) | n/a | no check in `eval.cpp:31` | binds the library author and the host, not this client (previous audit: s.o.) |

### Section 4: Streaming

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L4.1 | Chunked input, a valid render after each chunk (MUST) | tested | `eval.cpp:1094` (`snapshot`) | spike:[0x] streaming layout checks; CS:`valid layout after every chunk` (both gates, 0 failures) |
| L4.2 | Rules 1 and 2: completion, pending tail implicitly closed | tested | `parse.cpp:232`, auto-close in `core/src/internal.hpp` (`AutoClosed`) | C:streaming/001, C:streaming/003, C:streaming/006 (conformance gate) |
| L4.3 | Rule 4: restart from zero (MUST) | tested | `eval.cpp:925` (every build re-reads the whole buffer) | C:streaming/005 (conformance gate) |
| L4.4 | Rule 5: no filler | tested | `eval.cpp:245` (an unresolved reference element is skipped) | C:errors/012 (conformance gate) |
| L4.5 | Rule 6: no query during the stream (MUST NOT) | untested | `fltk:308` (queries run only on a final refresh), `eval.cpp:1582` (Session queries run after `finish`) | code read; no test counts tool calls mid-stream |
| L4.6 | Rule 6: state defaults initialized as they arrive, replaced if truncated | untested | `eval.cpp:946` (defaults computed per build, frozen only at finalize, `eval.cpp:954`) | code read; no repository test streams a truncated default |
| L4.7 | Rule 7: the end of the stream finalizes the tail | tested | `eval.cpp:1095` (`end`) | every conformance case (gate, 59 passed) |
| L4.8 | Rule 7: chunks after the end open a new stream | tested | `eval.cpp:1083` (`feed` after `ended` clears the program), `fltk:258` (same for the fed program text) | F:`chunks after end open a new stream`; S-after-end: the second build holds no old root |
| L4.9 | Final result equal to the batch parse (MUST) | tested | `eval.cpp:1117` | `conformance --chunks 100`, 0 mismatches; spike final-rendering checks, now on the nine `scenes-upstream` scenes too (`spike --scene scenes-upstream --lib libraries/openui-default.library.json --selftest`: 9 scenes, 0 with failures, `03-tabs-accordion` included). That scene passes because `Tabs`/`Accordion` return to their first item when the stream ends, which is a recorded deviation from upstream (see the `Tabs` and `Accordion` rows) |

### Section 5: State and forms

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L5.1 | 5.1 Reactivity, undeclared `$name` created as null | tested | `eval.cpp:310` (`evalState`) | C:state/001; CS state-follows checks (both gates) |
| L5.2 | 5.1 A default is computed once | tested | `eval.cpp:868` (`frozenDefaults`), `eval.cpp:954` | F:`state default computed once`; S-state-default: a later final build still reads `$b = 2` after `setState("$a", 10)` |
| L5.3 | 5.1 A query result reads null inside a default | tested | `eval.cpp:179` (`defaultsMode` query reads null) | F:`query reads null in a state default`; S-query-default: `$s` reads null, not the defaults `{n: 7}` |
| L5.4 | 5.1 A user value is never overwritten (MUST NOT) | tested | `eval.cpp:929` (user set wins over the default) | C:state/002; spike typing checks (both gates) |
| L5.5 | 5.1 Host-persisted state applied; no key deleted on re-parse | untested | `eval.cpp:1104` (`clearState` is explicit), `cli/pin.cpp` reload path | code read; F:`setState restores what the user typed` covers the Session half only |
| L5.6 | 5.2 Two-way binding | tested | `eval.cpp:542` (binding props), `fltk:435` (`onInput`), `fltk:443` (`onChoice`), `fltk:390` (`onValue`) | C:state/002; CS choice/slider state checks (both gates) |
| L5.7 | 5.3 Grouping by form, page state | tested (`Session`) | `eval.cpp:1728` (`collectInputs`), `eval.cpp:1881` (`formStateFor`) | C:state/003, C:state/004 (conformance gate) |
| L5.8 | 5.3 Form state in the renderer events | tested | `fltk:506` (`runAction` delegates to `Session::executeAction`) | spike:`valid form: the event carries formName and formState`; CS form-send checks (both gates) |
| L5.9 | 5.3 Typing kept across parses | partial | in-place sync keeps widgets (`fltk:218`); a `run` reload loses input in progress (`README.md` "Command status", `cli/pin.cpp` reload) | CS:`a refresh keeps the typed text` passes; the reload loss is documented product behaviour, still a deviation from keeping the entry |
| L5.10 | 5.4 Validation rules | tested | `js.cpp:406` (`validateField`) | C:state/005, 19 rule checks (conformance gate) |
| L5.11 | 5.4 A form is sent only when every field passes; the error is shown | tested | `eval.cpp:1807` (`invalidFields`), `eval.cpp:1989` (blocked before the first step), `fltk:398` (`showFieldErrors`) | F:`invalid form submission is blocked`, F:`a blocked form lists every failing field`; spike invalid-form checks; CS validation checks (all gates) |

### Section 6: Data and actions

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L6.1 | 6.1 Query runs at end of stream, defaults before the result | tested | `query.cpp` (`executePending`), `fltk:308` | Q:`mount applies the fake result`, Q:`defaults stay visible` (query gate, 28 checks) |
| L6.2 | 6.1 Re-run when a `$` in the arguments changes | tested | `query.cpp` (`beginFetches` key change), `eval.cpp:1582` (`runQueries` passes) | C:actions/006; Q:`changed args begin a new fetch` (both gates) |
| L6.3 | 6.1 A dependent query waits for the other result | partial | `eval.cpp:1582` (up to 8 passes, no waiting), `query.cpp` (`beginFetches` fetches every changed key) | S-order probe: calls are `first {}`, `second {id:0}`, `second {id:7}` — the final value is right, the stale call still happens |
| L6.4 | 6.1 A failure blocks the dependent queries | absent | same code as L6.3 | S-order probe, failure case: after `first` returns `tool-not-found`, `second {id:0}` is still called |
| L6.5 | 6.1 `query-cycle` | absent | no occurrence in `core/`, `renderer/`, `cli/`, `host/` (`grep -rn query-cycle` is empty) | S-cycle probe: two mutually dependent queries produce no error |
| L6.6 | 6.1 Stale result discarded | tested | `query.cpp` (`completeFetch` generation + key check) | Q:`stale result is discarded` (query gate) |
| L6.7 | 6.1 `__openui_loading`, `__openui_refetching`, `__openui_errors` keys | absent | no occurrence (`grep -rn __openui_` is empty) | code read; query state is exposed only as the query value itself |
| L6.8 | 6.1 Refresh interval | partial | `query.cpp` (`refreshIntervalFor` honours `ToolCallSpec::refreshSeconds`), `query.cpp` (`nextRefreshSeconds` = smallest positive), `fltk:297` (`runQueriesNow` forces every query) | Q: refresh-interval checks pass; the timer still wakes at the smallest interval and force-refetches all queries, so per-query cadence is not honoured |
| L6.9 | 6.2 Mutation: `@Run` only, `{status,data,error}` | tested (`Session`, and through the FLTK renderer, see L6.10) | `eval.cpp:1606` (`runMutation`) | C:actions/007, C:actions/008 (conformance gate); `widgets_test` (162 checks, no display, local store behind a fake transport) drives `examples/widgets/06-todo.owidget` on an `openui::Session`: "todo: Add stores the task", "todo: the task is on disk", "todo: Delete removes the first row's task", "todo: Clear done tasks removes the ticked ones", "notepad: Save stores the text". Commands: `$B/conformance fixtures/upstream-1.0 --chunks 100`; `$B/host/widgets_test` Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `$B/host/widgets_test` printed `PASS widgets_test: 162 checks, 0 failures` (it prints only failures; the checks are named in `host/tests/widgets_test.cpp:236-263`: `todo: Add stores the task`, `todo: Delete removes the first row's task`, `todo: Clear done tasks removes the ticked ones`, `notepad: Save stores the text`); `conformance` printed `PASS actions/007-mutation-run  (level 1 + 2)`; both spike runs printed `PASS [Surface actions (Session)] @Run runs the mutation tool once`. |
| L6.10 | 6.2 Mutations in the renderer | tested | `fltk:506` (delegation), outcomes applied at `fltk:598` | spike:`@Run runs the mutation tool once`, spike:`rendered status becomes success` (spike gate); `python3 host/tests/test_widgets_gui.py` (2 tests, OK): `test_todo_widget_adds_ticks_and_deletes` opens `examples/widgets/06-todo.owidget` with `opensurface run` on a private Xvfb, types and clicks with XTest, and checks `todo.json` after each of Add, Delete and Done; `test_notepad_widget_saves_the_typed_text` does the same for Save. What these two tests do not assert: the text drawn after the refetch (only the store on disk is read) Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `python3 host/tests/test_widgets_gui.py`: `Ran 2 tests in 7.245s`, `OK` (`test_todo_widget_adds_ticks_and_deletes`, `test_notepad_widget_saves_the_typed_text`); both spike runs printed `PASS [Surface actions (Session)] @Run of a mutation: the rendered status becomes success`. The text drawn after the refetch is still not asserted. |
| L6.11 | 6.2 Second run refused while `loading` | untested | `eval.cpp:1608` (`runningMutations` guard) | code read; tools are synchronous, so `loading` is never observable in a test |
| L6.12 | 6.3 `Action`, single action, raw list = data | tested | `eval.cpp:803` (`evalActionList`), `eval.cpp:1914` (`stepsOf`) | C:actions/001, C:actions/002, C:actions/010, C:actions/011 (conformance gate) |
| L6.13 | 6.3 Order, mutation awaited, `@Set` evaluated when it runs | tested (`Session`) | `eval.cpp:1986` (`executeSteps` re-evaluates after each state change) | C:actions/001, C:actions/004, C:actions/007 (conformance gate) |
| L6.14 | 6.3 `@Set` evaluated when it runs, in the renderer | tested | same `Session` code via `fltk:556` | spike:`sequential @Set ... gives $m=2 (Session state)` and `rendered text follows ($m=2)` (spike gate) |
| L6.15 | 6.3 `@Reset` in the renderer | tested | same `Session` code via `fltk:556`; `eval.cpp:1948` | F:`@Reset after setState goes back to the declared default` (Session); the renderer runs the identical `executeAction` path (`fltk:556`) |
| L6.16 | 6.3 `@Run` of a query | tested | `eval.cpp:1952` (a query `@Run` refetches, never stops the plan) | C:actions/006 (Session); renderer outcomes applied at `fltk:620`. The to-do widget runs `Action([@Run(addM), @Run(todos), @Reset($newText)])`: `widgets_test` "todo: the list shows the new task right away" and "todo: the list is re-read and shows the tick" prove the re-read on a `Session`; `test_widgets_gui.py` runs the same actions in the renderer but only checks the store on disk. Commands: `$B/host/widgets_test`; `python3 host/tests/test_widgets_gui.py` Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `$B/host/widgets_test` 162 checks, 0 failures (the re-read is checked on a `Session` by `todo: the list shows the new task right away`, `host/tests/widgets_test.cpp:237`, and `todo: the list is re-read and shows the tick`, `:245`); `conformance` printed `PASS actions/006-query-rerun-on-state  (level 1 + 2)`; `python3 host/tests/test_widgets_gui.py` OK (2 tests). **Limit, unchanged**: no test reads the text drawn by the FLTK widgets after the refetch, so the refresh of the displayed widget is proved on the `Session` only; `live_test` has `PASS renderer: @Run reads a Query again`, which checks that an event is emitted and no action error is recorded, not the displayed text. |
| L6.17 | 6.3 `@ToAssistant`, context passed as-is | tested | `eval.cpp:1963`, forwarded at `fltk:583`; live turn built in `cli/conversation.cpp` | C:actions/003 (Session); spike:`@ToAssistant emits a continue_conversation host event`; `live_test` (41 checks at `f3f5e90`) and `test_live.py` (11 tests) exercise the live turn |
| L6.18 | 6.3 `@OpenUrl`: `open_url` event | partial | `eval.cpp:1969` (Session emits `open_url`); `fltk:577` (the renderer opens the URL itself instead of forwarding the event) | C:actions/002 covers `Session`; spike:`@OpenUrl runs the renderer URL hook, with no host event` proves the renderer deviation |
| L6.19 | 6.3 Custom actions sent to the host | partial | `eval.cpp:1974` (Session emits any library action); `fltk:580` (`CopyToClipboard` runs the clipboard hook, every other event goes to `hostEvent`) | C:actions/009 (Session); spike:`custom action (@CopyToClipboard) runs the renderer clipboard hook, with no host event` proves the one converted action |
| L6.20 | 6.3 Button without action: sends its label (MAY) | tested | `eval.cpp:1923` (`stepsOf` default), `client.cpp` (`buttonDefaultAction` only in Live mode) | spike:`a button without action sends its label to the assistant (Session default)`; in `pin`/`run` the prompt instead teaches "give every Button an action" (`prompt.cpp:445`) |
| L6.21 | 6.4 Unknown tool: `tool-not-found`, no crash | tested | `eval.cpp:1553` (`callTool`), `query.cpp` (`failFetch`); `host/modules.cpp` (`makeConfiguredToolFn` answers only the tools it advertises, so a disabled connector tool is unknown); `cli/conversation.cpp` (`replyErrors` + `hasTool`: a call to a tool that is not offered, or offered with the other kind, becomes a `tool-not-found` error object with `toolName`) | C:actions/008; H:`unknown tool -> NotFound` (`host_tools_test`, 22 checks); `modules_test` "unknown tool refused even if the base answers it" (44 checks); `connectors_test` "hubToolFn: foreign tools refused" (275 checks); `prompt_test` "a generated call to a disabled connector reports tool-not-found" and "a generated Query cannot call a write tool". Commands: `$B/host/host_tools_test`, `$B/cli/modules_test`, `$B/host/connectors_test`, `$B/cli/prompt_test` Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `host_tools_test` printed `PASS unknown tool -> NotFound` and `PASS unknown tool -> ToolFn false (tool-not-found)` (22 checks); `modules_test` `PASS unknown tool refused even if the base answers it` (44); `connectors_test` `PASS hubToolFn: foreign tools refused` (275); `prompt_test` `PASS a generated call to a disabled connector reports tool-not-found` and `PASS a generated Query cannot call a write tool` (52); `conversation_test` `PASS a tool this host does not have is reported` (28); `conformance` `PASS actions/008-tool-not-found-stops-plan  (level 1 + 2)`. |
| L6.22 | 6.4 Tool names are case-sensitive (MUST) | untested | `host/host_tools.cpp:20` (exact `==` comparison) | code read; no test calls a differently cased name |
| L6.23 | 6.4 Hint listing the tools; asynchronous tools | absent | `ToolFn` is synchronous (`core/include/openui/core.hpp:271`), called on the calling thread | code read; the prompt lists tools (`prompt.cpp:399`) but no error ever carries the list |

### Section 7: Incremental editing

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L7.1 | Replace, add, keep; each name once | tested | `eval.cpp:1349` (`mergePatch`) | C:editing/001; E:Patch (`test_edit.py`, 32 tests) |
| L7.2 | `name = null` deletes | tested | `eval.cpp:1364` | C:editing/002, C:editing/003 (conformance gate) |
| L7.3 | Garbage collection, except without `root`; states kept | tested | `eval.cpp:1384` | C:editing/002, C:editing/006 (conformance gate) |
| L7.4 | Merge after the end of the patch; prose + fence | tested | `cli/edit.cpp` (validated patch, one repair turn) | C:editing/005; E:`test_truncated_patch` (`test_edit.py`) |
| L7.5 | The store key survives the deletion of a declaration | untested | `eval.cpp:1083` (the stream store is independent of the program text) | code read; no fixture deletes a state declaration and then reads the key |

### Section 8: Errors and recovery

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L8.1 | 8.1 Remove the smallest unit and report it | tested | `eval.cpp:480` (`validateProp`), `eval.cpp:504` (`evalCall`) | `errors/` fixtures (conformance gate) |
| L8.2 | `unknown-component` | tested | `eval.cpp:507` | C:errors/001 (conformance gate) |
| L8.3 | `missing-required`, `null-required`, `type-mismatch`, `excess-args` | tested | `eval.cpp:512` to `eval.cpp:568` | C:errors/005 to C:errors/009, C:errors/013 (conformance gate) |
| L8.4 | Recovery through the schema `default` | tested | `eval.cpp:526` (the default is written; a required prop with a default reports no error) | F:`schema default on missing prop`, F:`schema default on mismatched prop`; spike:`a defaulted required prop (Form.fields) reports no missing-required` |
| L8.5 | `inline-reserved`, `unknown-function` | tested | `eval.cpp:265`, `eval.cpp:745` | C:errors/010, C:errors/002 (conformance gate) |
| L8.6 | `query-cycle` | absent | no occurrence (see L6.5) | S-cycle probe: no error (see L6.5) |
| L8.7 | `no-root`, fatal or not | tested | `eval.cpp:996` (fallback warning), `eval.cpp:1001` | C:entry/002, C:entry/004, C:entry/007 (conformance gate) |
| L8.8 | `no-root` with source `runtime` (a ternary with no component) | absent | `eval.cpp:1284` (the canonical source is always `"parser"`) | code read of `toCanonical`; S-error-fields canonical output confirms it |
| L8.9 | `parse-failed` | tested | `eval.cpp:1003` (non-empty text with no statement) | F:`parse-failed for prose`; S-prose: `Sorry, I cannot build that.` now gives `parse-failed`, not `no-root` |
| L8.10 | `parse-exception` caught (MUST) | tested | `eval.cpp:872` (`build` catches everything into one `parse-exception`) | K1 to K5 fixed (see Crashes); the `fuzz` gate (2000 randomized inputs, 0 crashes) |
| L8.11 | `runtime-error` | partial | `eval.cpp:224` (node budget), `eval.cpp:733` (host functions), `eval.cpp:1556` (host tools) | F:`K4 throwing host function` passes; no other runtime path produces this code |
| L8.12 | `render-error` contained | absent | no occurrence (`grep -rn render-error` is empty) | code read; the renderer reports geometry through `Surface::layoutProblems()` instead |
| L8.13 | `tool-not-found` | tested | see L6.21 | C:actions/008 (conformance gate); the L6.21 tests above, among them the `replyErrors` object for a disabled connector (`code: tool-not-found`, `toolName: todo.add`) in `prompt_test` (command: `$B/cli/prompt_test`) Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `conformance` printed `PASS actions/008-tool-not-found-stops-plan  (level 1 + 2)` and `prompt_test` printed `PASS a generated call to a disabled connector reports tool-not-found` (the object carries `code: tool-not-found`, `toolName`, checked at `cli/prompt_test.cpp:156`); `python3 tests/test_edit.py`: `test_query_or_mutation_on_an_unknown_tool_is_refused` (exit 1, `tool-not-found` on stderr, widget file untouched), Ran 32 tests, OK. |
| L8.14 | `tool-error`, `mcp-error` | absent | every failure becomes `tool-not-found` (`eval.cpp:1563`, `query.cpp` `failFetch`) | code read; no second failure code exists |
| L8.15 | Enum checks wait for the end of the stream | tested | `eval.cpp:149` (deferred while streaming), `eval.cpp:492` (kept while streaming) | F:`enum error deferred while streaming`, F:`enum error reported at end`; S-enum-stream: the snapshot holds `gre` with no `type-mismatch` |
| L8.16 | 8.3 `source`, `code`, `statementId`, `component`, `path` | tested | `eval.cpp:1275` (`toCanonical` error objects) | C:errors/005 error objects (conformance gate) |
| L8.17 | 8.3 `message`, `hint`, `toolName`, `severity` | absent | `core/include/openui/core.hpp:102` (`Error` holds only code, statement, component, path, warning) | S-error-fields: the canonical object is `{"source":"parser","code":"missing-required",...}` with no `message` or `hint` |
| L8.18 | 8.3 Emission on change, empty list on recovery (MUST) | absent | `renderer/fltk/openui_fltk.hpp` exposes `sessionErrors()` and `lastActionError()` for actions only; `Result::errors` has no host emission | code read; no callback fires when the program error list changes |
| L8.19 | 8.4 Required list, component slot, array elements | tested | `eval.cpp:418` (`isComponentSlot`), `eval.cpp:480` | C:errors/008, C:errors/012, C:errors/013 (conformance gate) |
| L8.20 | 8.4 An unknown component inside a computed expression stays in the tree | partial | `eval.cpp:507` (dropped everywhere) | S-unknown-expr: `x = Bogus()` still makes the ternary read `no` instead of keeping the component |

### Section 9: Tree and serialization

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| L9.1 | 9.1 Tree with the name and the kind of each statement, named props | partial | `core/include/openui/core.hpp:118` (`Result`: statement names in `statements`, queries and mutations listed separately, no per-statement kind) | code read; props are named (every conformance case compares them) |
| L9.2 | 9.2 Serialization, round-trip, parentheses (SHOULD) | tested | `eval.cpp:1229` (`serialize`) | `tools/conformance.cpp:279` round-trip check; F:`serialize round-trip with binding and gap`; S-serialize: `Stack([Text("hi", "heading"), Tag("t")])` re-parses to an equal tree |

### Section 10: Client checklist

| ID | Requirement | Status | Cross-reference |
|---|---|---|---|
| L10.1 | Full grammar (MUST) | tested | L1.17, K2 (see Crashes; grammar fixtures + `fuzz` gate) |
| L10.2 | Sections 2.2, 4, 7, 8 to the letter (MUST) | partial | L2.6, L8.8, L8.17, L8.18 remain open |
| L10.3 | No generated content crashes the host (MUST NOT) | tested | K1 to K6 fixed (see Crashes); invalid UTF-8 is sanitized before display (`js.cpp:125`); `fuzz` gate: 2000 randomized inputs, 0 crashes |
| L10.4 | Case-sensitive tools, typing kept (MUST) | partial | L6.22 (untested), L5.9 (reload loses input in progress) |
| L10.5 | Host hook for an unknown component (SHOULD) | tested | `renderer/fltk/openui_fltk.hpp:32` (`Hooks::unknownComponent`), `fltk:341` (`reportUnknown`); CS:`the host hook is called once` and not again on refresh |
| L10.6 | Paced progressive reveal (MAY) | absent | optional; streamed snapshots are shown as they arrive, with no pacing |

## prompt.md

### Section 2: LibrarySpec

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| P2.1 | `root`, `schema.$defs`, `properties`, `functions`, `actions` read | tested | `eval.cpp:31` (`Library::fromJson`) | the whole conformance suite (gate, 59 passed) |
| P2.2 | 2.1 `id`, `version`; `componentGroups` | partial | `cli/library.cpp:33` (the CLI reads the spec `id`), `prompt.cpp:297` (groups drive the prompt sections); `eval.cpp:31` ignores `id`, `version` and groups, and `version` is read nowhere | code read of the three readers |
| P2.3 | 2.2 `root` names an existing component (MUST) | untested | used at `eval.cpp:982`, never verified in `eval.cpp:31` | code read; C:entry/002 covers the use, not the check |
| P2.4 | 2.3 Key order = positional order (MUST) | tested | `core/include/openui/core.hpp:19` (`ordered_json`) | the whole conformance suite (gate, 59 passed) |
| P2.5 | 2.3 `required` and `default` | tested | `eval.cpp:526` (defaults written), `eval.cpp:761` (parameter defaults) | see L8.4 and L3.13 (both tested) |
| P2.6 | 2.3 Classification of `$ref`s | partial | `eval.cpp:403` (`isActionDef` by definition shape), `prompt.cpp:103` (`typeOf` classifies `ToAssistant`/`OpenUrl` by name) | code read: the prompt side names the two built-in actions, the core side still recognises an action definition by its `const type` shape |
| P2.7 | 2.3 Bindable props learned from the `$binding<...>` signature | tested | `renderer/fltk/components/bindings.cpp` (`bindSignatureProps`) | S-chips-prompt probe: 10 props marked on the upstream library (the ten `$binding` signatures); `prompt_test` (41 checks) |
| P2.8 | 2.4 Signature rebuilt from the schema (SHOULD) | tested | `prompt.cpp:162` (`signatureOf` derives every parameter from `$defs`) | `prompt_test` signature checks (41 checks, 0 failures) |
| P2.9 | 2.5 Custom functions and actions | tested | `eval.cpp:714` | C:evaluation/010, C:actions/009 (conformance gate) |
| P2.10 | 2.7, 2.8 `toSpec`, `toJSONSchema`, `extend` | n/a | library-author tools, absent | binds the library author, not this client |

### Section 3: Library rules

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| P3.1 | 3.1 Capitals, required first, forbidden names, existing `root` and groups (MUST) | n/a | `Library::fromJson` checks nothing (`eval.cpp:31`) | binds the library author; this client accepts the library as given |
| P3.2 | 3.2 An old program stays readable after props are appended at the end | untested | `eval.cpp:519` (positional binding by schema order) | code read; no test loads two versions of one library |
| P3.3 | 3.2 A new required prop is filled by its default | tested | see L8.4 | F:`schema default on missing prop` passes (see L8.4) |

### Sections 4 and 5: Prompt generation

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| P4.1 | Section 1: teach nothing the client does not handle (MUST NOT) | tested | `client.cpp` (`featuresFor`: registry components, writable bindings, ignored props; `promptOptionsFor` now derives `client.mutations` from the configured tools instead of a hard-coded "every tool is read-only"), `prompt.cpp` (`dataSection`: only the configured tools, each with its argument object and its kind `[Query]` or `[Mutation]`; `Mutation` is taught only when a write tool is configured, `@Run` stays taught because it also refetches a `Query`; unusable components and their notes are dropped) | `prompt_test` (52 checks at `f3f5e90`): "toolCalls off: Query is not taught", "configured connector signature: todo.add({text: string}) [Mutation]" and the six other signatures, "disabled connector is absent while other writes remain available", "calendar.next absent when not configured", "the .ics path is not in the prompt", "all features on: Mutation, @Run, rules and default action are taught"; `live_test` (41 checks). Commands: `$B/cli/prompt_test`; `DISPLAY=:99 FLTK_BACKEND=x11 $B/cli/live_test`. Earlier proof kept: S-chips-prompt (`Chips`/`OptionCards` print `rules?: null`, `ChipItem` prints `icon?: null`) Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `prompt_test` printed `PASS toolCalls off: Query is not taught`, `PASS configured connector signature: todo.add({text: string}) [Mutation]` (and the same for `todo.toggle`, `todo.remove`, `todo.clear_done`, `notes.write`), `PASS @Run is taught, Mutation is not: every host tool is read-only`, `PASS all features on: Mutation, @Run, rules and default action are taught`, then `PASS prompt_test: 52 checks, 0 failures`; `live_test`: 41 checks, 0 failures. |
| P4.2 | 4.1 Deterministic prompt, identical across platforms | partial | `prompt.hpp` (the prompt is a pure function of spec + options), `prompt.cpp:479` (`buildSystemPrompt`) | determinism holds by construction and `prompt_test` compares exact lines; identity with the reference `generateSystemPrompt` was never measured (this client has its own generator) |
| P4.3 | 4.2 Options (`toolCalls`, `bindings`, `editMode`, `inlineMode`, ...) | partial | `cli/prompt.hpp` (`PromptOptions`: `toolCalls`, `bindings`, `editMode`, `tools` where each `PromptTool` now carries `name`, `result`, `arguments` and `mutation`, `examples`, `client`) | `prompt_test`: "toolCalls off: Query is not taught", "bindings off: no $variables, @Set or $binding", "editMode option" and the tool-signature checks listed under P4.1. **Still partial**: `grep -rn inlineMode cli core` is empty, so one of the named options does not exist; the options that exist are tested. Command: `$B/cli/prompt_test` Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `prompt_test` printed `PASS lists exactly the components the renderer draws (48 of 82)` (the prompt is derived from the renderer's registry), the tool-signature lines above (arguments and `[Query]` / `[Mutation]` kind), `PASS bindings off: no $variables, @Set or $binding` and `PASS editMode option`; 52 checks, 0 failures. **Not advanced**: the row stays `partial` because `inlineMode` does not exist (`grep -rn inlineMode cli core host` is empty at `7beae10`). |
| P4.4 | 4.3 `root` first, positional arguments, actions | tested | `prompt.cpp:329` (`syntaxSection`), `prompt.cpp:427` (`actionSection`) | `prompt_test` teaches-the-library checks; E:`test_teaches_the_library_and_the_syntax` (`test_edit.py`) |
| P4.5 | 4.4 Section order, `componentGroups` | tested | `prompt.cpp:297` (grouped component sections with applicable notes), `prompt.cpp:479` (section assembly) | `prompt_test` (41 checks, 0 failures) |
| P4.6 | 5.1 Format of the derived signatures | tested | see P2.8 (`prompt.cpp:162`) | `prompt_test` signature checks (see P2.8) |
| P4.7 | Section 5: one line per component, "signature — description" (MUST) | tested | `prompt.cpp:278` (`line`), `prompt.cpp:39` (`oneLine` flattens description newlines) | `prompt_test` (41 checks); S-chips-prompt prints the exact `Chips(...)`, `OptionCards(...)`, `Slider(...)` lines |
| P4.8 | 5.2 Content of the descriptions (SHOULD) | n/a | library author | the client only filters sentences that name undrawn components (`prompt.cpp:204`) |
| P4.9 | 5.3 Error hints | absent | see L8.17 (no `hint` exists to teach) | S-error-fields canonical output (see L8.17) |

### Section 6: Conversation

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| P6.1 | 6.1 History of the replies | tested | `cli/conversation.cpp:242` (history replayed), `cli/conversation.cpp:290` (oldest turns dropped past 256 KiB) | `conversation_test` (28 checks, 0 failures) |
| P6.2 | 6.2 Structured error list sent back to the model (SHOULD) | tested | `cli/conversation.cpp` (`replyErrors`, one repair turn; it now also reports a `Mutation` of a read tool, a `Query` of a write tool and a call to a disabled tool, each as `tool-not-found` with `toolName`); `cli/edit.cpp` repair with error codes only | `conversation_test` (28 checks); `prompt_test` "a generated call to a disabled connector reports tool-not-found" and "a generated Query cannot call a write tool" (52 checks); E:`test_invalid_reply_is_repaired_once_with_error_codes_only` (`test_edit.py`, 32 tests). Commands: `$B/cli/conversation_test`, `$B/cli/prompt_test`, `python3 tests/test_edit.py` Re-run at `7beae10` (2026-12-18, `build-docs`, `scripts/run-gates.sh`, 36 gates, 0 failed): `conversation_test` printed `PASS a tool this host does not have is reported` (28 checks); `prompt_test` `PASS a generated call to a disabled connector reports tool-not-found` and `PASS a generated Query cannot call a write tool` (52); `python3 tests/test_edit.py` (Ran 32 tests, OK) holds `test_invalid_reply_is_repaired_once_with_error_codes_only` (the repair turn carries `unknown-component` and `unresolved-reference` and none of the program's values) and `test_query_or_mutation_on_an_unknown_tool_is_refused` (`tool-not-found` on stderr). |
| P6.3 | 6.3 An action becomes the next user turn | tested | `fltk:583` (`hostEvent`), `cli/live.cpp` (the event starts the next turn), `cli/conversation.cpp` | `live_test` (41 checks at `f3f5e90`); `test_live.py` (11 tests, XTest clicks) |
| P6.4 | 6.4 Edit mode | tested | `cli/edit.cpp`, `prompt.cpp:464` (patch-only section) | E:Patch, E:Repair (`test_edit.py`, 32 tests) |

### Section 7: Message protocol

| ID | Requirement | Status | Code | Proof |
|---|---|---|---|---|
| P7.1 | 7.1, 7.2 Markers, attributes, sections | tested | `parse.cpp:127` (`parseMarkers`), `parse.cpp:191` (`parseMessageSections`) | F:`marker sections and attributes parsed` passes |
| P7.2 | 7.3 The last `content` wins; `context` never shown; a partial line is held back | tested | `parse.cpp:111` (`isPartialMarker`), `parse.cpp:238` (last content section) | F:`last content section wins`, F:`context section never renders`, F:`partial marker line held back` pass |
| P7.3 | 7.4 Writing the markers | tested | `parse.cpp:201` (`writeMessageSection`) | F:`written marker round-trips` passes |
| P7.4 | 7.5 Markers removed before sending to the model (MUST) | tested | `parse.cpp:221` (`stripMessageMarkers`), used at `cli/live.cpp:72` | F:`markers stripped before sending to model` passes |
| P7.5 | 7.6 Legacy forms (`libraryVersion`) | tested | `parse.cpp:143` (a first attribute token means the unnamed form) | F:`legacy unnamed marker is content` passes |

## Upstream library (`genui-lib`) against `renderer/fltk`

The spec does not define rendering (prompt.md section 2.6): this table measures product
coverage, not conformance. The renderer picks a widget by **name** (the registry in
`renderer/fltk/components/component.hpp:108`) and reads props by name, so one component serves
both the upstream library and the fixtures library. A name the registry does not know is drawn
as a greyed unknown frame **with its children**, and reported once per instance through
`Hooks::unknownComponent` (`fltk:341`); it no longer hides the subtree.

Strict rule for this table, as required for this audit: **any known deviation makes the
component "partial". A component is "faithful" only when every prop of the upstream schema is
handled, or when no deviation is listed.** The rule is applied in particular to `CheckBoxGroup`
(its on-screen error wording differs from the reference), and to `Slider`, `Chips`,
`OptionCards`, `ListItem`, `Carousel` and `EntityList`, whose deviations were already listed in
the wave 9 and wave 11 reports; each of them is therefore `partial` below, with the deviation
restated and proved against the current code.

Update of 2026-12-18. Besides the per-prop deviations of the earlier audit, three behaviours that
cut across components were compared with the upstream sources at the pinned commit
(`packages/react-ui/src/genui-lib/`, 136 `.ts`/`.tsx` files fetched and searched for
`useIsQueryLoading`, `Skeleton` and `useIsStreaming`; the fetched copies are outside the repository):

1. **Loading skeleton.** Only `Table` and `PieChart` have one (a skeleton while a query is loading and
   there is no data). This renderer draws no skeleton anywhere.
2. **Disabled while streaming.** Upstream disables `Button`, `Input`, `TextArea`, `Select`, `RadioGroup`,
   `SwitchGroup`, `CheckBoxGroup`, `Slider`, `Chips` and `OptionCards` (all of them registered here)
   while the program streams. This renderer keeps them enabled; the README already says so for the
   choice groups and sliders. The earlier audit did not apply it to `Button`, `Input`, `TextArea`,
   `Select`, `RadioGroup` and `SwitchGroup`, which is why they were counted faithful.
3. **End-of-stream state.** `Tabs` and `Accordion` follow the item being written while the stream runs;
   upstream then leaves the last followed item shown or open, this renderer goes back to the first.

What this check does **not** cover: per-prop deviations of components whose rows were not re-read on
2026-12-18 (they stand as of 2026-12-17), and any behaviour that does not go through these three hooks.
"Faithful" therefore means "no deviation known to this audit", not "proved identical to upstream".

The upstream universe is 86 distinct names: `openuiLibrary` (root `Stack`, 82 components,
generated locally as `libraries/openui-default.library.json`, see `libraries/README.md`) plus
the 4 names that exist only in `openuiChatLibrary` (root `Card`). Column "Lib.": B =
`openuiLibrary`, C = `openuiChatLibrary`. `Metric`, drawn by this renderer, exists only in the
fixtures library and is not counted in the 86.

**Counts on the 82 names of `openuiLibrary`: 22 faithful, 26 partial, 34 not rendered.**

Calculation (strict rule; each step is a count of the table below, recomputed by script from the rows):

| Step | Faithful | Partial | Not rendered | Total |
|---|---|---|---|---|
| Previous version of this table, 86-name union | 34 | 14 | 38 | 86 |
| Remove the four chat-library-only names (`FollowUpBlock`, `FollowUpItem`, `SectionBlock`, `SectionItem`; all four were not rendered) | 34 | 14 | 34 | 82 |
| `Table`, `Tabs`, `TabItem`, `Accordion`, `AccordionItem`, `PieChart` become partial (6, as asked) | 28 | 20 | 34 | 82 |
| `Button`, `Input`, `TextArea`, `Select`, `RadioGroup`, `SwitchGroup` become partial (6, found by reading the upstream sources, not asked) | **22** | **26** | **34** | 82 |

Cross-check: `components_report` measures 48 registered and 34 not registered of the 82 names
(`docs/components-report.txt`), and 22 + 26 = 48. On the 86-name union the four chat-only names are
added to "not rendered": 22 / 26 / 38.

Faithful (22): `Buttons`, `Callout`, `Card`, `CardHeader`, `CheckBoxItem`, `Col`, `Form`,
`FormControl`, `Label`, `LineChart`, `ListBlock`, `RadioItem`, `SelectItem`, `Series`, `Slice`,
`Stack`, `Steps`, `StepsItem`, `SwitchItem`, `TagBlock`, `TextCallout`, `TextContent`.

Partial (26): `Accordion`, `AccordionItem`, `BarChart`, `Button`, `Carousel`, `CheckBoxGroup`,
`ChipItem`, `Chips`, `EntityList`, `Input`, `ListItem`, `MarkDownRenderer`, `OptionCard`,
`OptionCards`, `PieChart`, `RadioGroup`, `Select`, `Separator`, `Slider`, `SwitchGroup`, `TabItem`,
`Table`, `Tabs`, `Tag`, `Text`, `TextArea`.

Not rendered (34 of the 82; the four chat-only names make 38 of the 86): `AreaChart`, `BoldText`,
`CodeBlock`, `CompositeCardBlock`, `CompositeCardItem`, `ContextCardBlock`, `ContextCardItem`,
`DatePicker`, `EditableTable`, `HorizontalBarChart`, `Icon`, `IconButton`, `IconText`, `Image`,
`ImageBlock`, `ImageGallery`, `ImageText`, `ImageTextLarge`, `InlineHeader`,
`MetricIndicatorInline`, `MetricIndicatorWithStrikethrough`, `Modal`, `OverviewCardBlock`,
`OverviewCardItem`, `Point`, `RadarChart`, `RadialChart`, `ScatterChart`, `ScatterSeries`,
`SingleStackedBarChart`, `SnippetCardBlock`, `SnippetCardItem`, `VisualCardBlock`,
`VisualCardItem`. Chat-library only, also not rendered: `FollowUpBlock`, `FollowUpItem`,
`SectionBlock`, `SectionItem`.

| Component | Lib. | Upstream source | Rendering | Detail (props handled / deviation, with proof) |
|---|---|---|---|---|
| `Accordion` | B C | `Accordion/index.tsx` | partial | `items` synced as kids (`renderer/fltk/components/disclosure.cpp` `AccordionComp`); CS accordion checks pass; **partial by the strict rule, end-of-stream state: upstream leaves the newest section open when the stream ends (`autoOpenIndex = items.length - 1` on each growth, never reset, `Accordion/index.tsx`); this renderer opens the first section again when the stream ends (`disclosure.cpp` `AccordionComp`: `if (!host.streaming() \|\| !count_) open_ = 0`), so that a segmented replay ends in the state of a one-shot rendering** |
| `AccordionItem` | B C | `Accordion/index.tsx` | partial | `value`, `trigger`, `content` all read (`disclosure.cpp` `AccordionItemComp`); CS checks pass; **partial by the strict rule: the item itself is data-only, but which section is open at the end of the stream is the `Accordion` deviation above** |
| `AreaChart` | B C | `Charts/AreaChartCondensed.ts` | not rendered | no registry entry (`component.hpp` registers only Bar/Line/Pie); unknown frame + hook (CS unknown checks) |
| `BarChart` | B C | `Charts/BarChartCondensed.ts` | partial | `labels`, `series`, `variant`, `xLabel`, `yLabel`, `height` drawn (`renderer/fltk/components/charts.cpp:481`); `stackGroups` never read and taught as `null` (`client.cpp` `ignoredProps`) |
| `BoldText` | B C | `BoldText/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `Button` | B C | `Button/index.tsx` | partial | `label`, `action` (+ `share`), `variant` (incl. `tertiary`), `type` (`destructive`), `size` all read (`renderer/fltk/components/buttons.cpp` `ButtonComp`); CS button checks pass; **partial by the strict rule: upstream disables it while the program streams (`disabled={isStreaming}`, `Button/index.tsx:40`); this renderer keeps it enabled** (grep `streaming` in `buttons.cpp`, `forms.cpp`, `choices.cpp` is empty; README "Known limits of these fields"), so a submission made before the stream ends runs on the partial program |
| `Buttons` | B C | `Buttons/index.tsx` | faithful | `buttons` synced, `direction` via the flex style (`buttons.cpp` `ButtonsComp`); CS checks pass |
| `Callout` | B C | `Callout/index.tsx` | faithful | `variant`, `title`, `description`, `visible` (incl. `$binding<boolean>`) all read (`renderer/fltk/components/text.cpp` `CalloutComp`); CS checks pass |
| `Card` | B C | `Card/index.tsx` | faithful | `children`, `variant`, `direction`, `gap`, `align`, `justify`, `wrap` all applied (`renderer/fltk/components/layout.cpp` `CardComp` + flex style); the fixtures-only `title` prop is also honoured |
| `CardHeader` | B C | `CardHeader/index.tsx` | faithful | `title`, `subtitle` both drawn (`text.cpp` `CardHeaderComp`); CS checks pass |
| `Carousel` | B C | `Carousel/index.tsx` | partial | `children` (slide arrays) and `variant` handled, one slide at a time with previous/next buttons (`disclosure.cpp` `CarouselComp`); no swipe and no auto-play (deviation from the wave 11 report, restated in `README.md` "Component library") |
| `CheckBoxGroup` | B C | `CheckBoxGroup/index.tsx` | partial | `name`, `items`, `rules`, `value` (`$binding<Record<string, boolean>>`) all handled (`renderer/fltk/components/choices.cpp` `GroupComp`, Session validation); **partial by the strict rule: the on-screen error wording (`renderer/fltk/openui_fltk.cpp` `errorMessage`, e.g. "This field is required") differs from the reference wording**; also enabled while the program streams, where upstream disables it (`disabled={isStreaming}`, `CheckBoxGroup/index.tsx:83`) |
| `CheckBoxItem` | B C | `CheckBoxGroup/index.tsx` | faithful | `label`, `description`, `name`, `defaultChecked` all read (`choices.cpp` `ItemComp` + group seeding); CS checks pass |
| `ChipItem` | B C | `Chips/schema.ts` | partial | `value`, `label`, `disabled` handled (`choices.cpp` `PickItemComp`); the `icon` prop is never drawn (taught as `icon?: null`, see the Chips probe below) |
| `Chips` | B C | `Chips/index.tsx` | partial | `name`, `type` (single/multiple), `items`, `defaultValue` handled; `rules` not enforced and there is **no `$binding` prop at all** in the upstream schema (see the dedicated probe below; deviation from the wave 9/11 reports); also enabled while the program streams, where upstream disables it (`disabled={isStreaming}`, `Chips/index.tsx:99`) |
| `CodeBlock` | B C | `CodeBlock/index.tsx` | not rendered | no registry entry; CS:`CodeBlock` reaches the host hook exactly once |
| `Col` | B C | `Table/index.tsx` | faithful | `label`, `data`, `type` (`number` drives numeric alignment) all read (`renderer/fltk/components/table.cpp:128`); components in cells are drawn, no longer shown as raw JSON (CS table checks) |
| `CompositeCardBlock` | B C | `CompositeCardBlock/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `CompositeCardItem` | B C | `CompositeCardBlock/schema.ts` | not rendered | no registry entry; unknown frame + hook |
| `ContextCardBlock` | B C | `ContextCardBlock/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `ContextCardItem` | B C | `ContextCardBlock/schema.ts` | not rendered | no registry entry; unknown frame + hook |
| `DatePicker` | B C | `DatePicker/index.tsx` | not rendered | no registry entry (its `$binding<any>` value is therefore never written); unknown frame + hook |
| `EditableTable` | B C | `EditableTable/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `EntityList` | B C | `EntityList/index.tsx` | partial | `rows` (incl. `rightVariant`) drawn (`text.cpp` `EntityListComp`); `header`/`footer` are drawn only at the default size and ignored at `size="small"` (`text.cpp:379`), as listed in the wave 11 report |
| `FollowUpBlock` | C | `FollowUpBlock/index.tsx` | not rendered | chat-library only, absent from `libraries/openui-default.library.json`; no registry entry |
| `FollowUpItem` | C | `FollowUpItem/index.tsx` | not rendered | chat-library only; no registry entry |
| `Form` | B C | `Form/index.tsx` | faithful | upstream `name`, `buttons`, `fields` all consumed (fields first, then buttons; the fixtures `children` form also works) (`renderer/fltk/components/forms.cpp` `FormComp`); CS form checks pass |
| `FormControl` | B C | `FormControl/index.tsx` | faithful | `label`, `input`, `hint` all read and the error text is shown under it (`forms.cpp` `FormControlComp`, `fltk:398`); CS checks pass |
| `HorizontalBarChart` | B C | `Charts/HorizontalBarChart.ts` | not rendered | no registry entry; unknown frame + hook |
| `Icon` | B C | `Icon/index.tsx` | not rendered | no registry entry as a standalone component (an `Icon` value inside `ChipItem`/`OptionCard` is likewise not drawn; see `ChipItem`/`OptionCard`) |
| `IconButton` | B C | `IconButton/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `IconText` | B C | `IconText/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `Image` | B C | `Image/index.tsx` | not rendered | deliberately left to the host (no network fetch from a widget); CS:`no remote image: Image is left to the host` |
| `ImageBlock` | B C | `ImageBlock/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `ImageGallery` | B C | `ImageGallery/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `ImageText` | B C | `ImageText/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `ImageTextLarge` | B C | `ImageTextLarge/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `InlineHeader` | B C | `InlineHeader/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `Input` | B C | `Input/index.tsx` | partial | `name`, `placeholder`, `type` (incl. `password` masking), `rules`, `value` (`$binding<string>`) all handled (`forms.cpp` `InputComp` + Session rules); CS checks pass; **partial by the strict rule: upstream disables it while the program streams (`disabled={isStreaming}`, `Input/index.tsx:56`); this renderer keeps it enabled** (grep `streaming` in `buttons.cpp`, `forms.cpp`, `choices.cpp` is empty; README "Known limits of these fields"), so a submission made before the stream ends runs on the partial program |
| `Label` | B C | `Label/index.tsx` | faithful | its only prop `text` is drawn (`text.cpp` `LabelComp`) |
| `LineChart` | B C | `Charts/LineChartCondensed.ts` | faithful | `labels`, `series`, `variant`, `xLabel`, `yLabel`, `height` all read (`charts.cpp:481`); CS chart checks pass |
| `ListBlock` | B C | `ListBlock/index.tsx` | faithful | `items`, `variant` (`number`/`image`), `size` all applied (`layout.cpp` `ListBlockComp`); CS checks pass |
| `ListItem` | B C | `ListItem/index.tsx` | partial | `title`, `subtitle`, `actionLabel`, `action` (clickable) handled (`layout.cpp` `ListItemComp`); the `image` is a placeholder showing the `alt` initial — `src` is never fetched (deviation from the wave 11 report, restated in `README.md`) |
| `MarkDownRenderer` | B C | `MarkDownRenderer/index.tsx` | partial | `textMarkdown` and `variant` read (`renderer/fltk/components/markdown.cpp:345`); the FLTK subset renders headings, emphasis and lists, raw HTML is not rendered (no HTML engine, by design) |
| `MetricIndicatorInline` | B C | `MetricIndicator/index.tsx` | not rendered | no registry entry; unknown frame + hook (the drawn `Metric` belongs to the fixtures library only) |
| `MetricIndicatorWithStrikethrough` | B C | `MetricIndicator/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `Modal` | B | `Modal/index.tsx` | not rendered | no registry entry (its `$binding<boolean>` `open` prop is therefore never written); unknown frame + hook |
| `OptionCard` | B C | `OptionCards/schema.ts` | partial | `value`, `title`, `subtitle`, `disabled` handled (`choices.cpp` `PickItemComp`); the `topContent` (`Icon`/`Image`) is never drawn (wave 11 deviation) |
| `OptionCards` | B C | `OptionCards/index.tsx` | partial | `name`, `type`, `items`, `defaultValue` handled; `rules` not enforced and there is **no `$binding` prop at all** in the upstream schema (see the dedicated probe below); also enabled while the program streams, where upstream disables it (`disabled={isStreaming}`, `OptionCards/index.tsx:110`) |
| `OverviewCardBlock` | B C | `OverviewCardBlock/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `OverviewCardItem` | B C | `OverviewCardBlock/schema.ts` | not rendered | no registry entry; unknown frame + hook |
| `PieChart` | B C | `Charts/PieChart.ts` | partial | `labels`, `values`, `variant`, `appearance` all read (`charts.cpp:481`); CS chart checks pass; **partial by the strict rule: (1) the legend adds the percentage after each value, `label: value (pct%)` (`charts.cpp:92` and `charts.cpp:181`; reported by the renderer review, the upstream legend in `components/Charts` was not read here); (2) upstream draws a `PieChartSkeleton` while a query is loading and there is no data (`Charts/PieChart.ts`), this renderer has no skeleton state** |
| `Point` | B C | `Charts/Point.ts` | not rendered | data-only upstream, but no registry entry and no scatter chart consumes it; silent only inside an (undrawn) scatter chart |
| `RadarChart` | B C | `Charts/RadarChart.ts` | not rendered | no registry entry; unknown frame + hook |
| `RadialChart` | B C | `Charts/RadialChart.ts` | not rendered | no registry entry; unknown frame + hook |
| `RadioGroup` | B C | `RadioGroup/index.tsx` | partial | `name`, `items`, `defaultValue`, `rules`, `value` (`$binding<string>`) all handled (`choices.cpp` `GroupComp` + Session rules); CS checks pass; **partial by the strict rule: upstream disables it while the program streams (`disabled={isStreaming}`, `RadioGroup/index.tsx:70`); this renderer keeps it enabled** (grep `streaming` in `buttons.cpp`, `forms.cpp`, `choices.cpp` is empty; README "Known limits of these fields"), so a submission made before the stream ends runs on the partial program |
| `RadioItem` | B C | `RadioGroup/index.tsx` | faithful | `label`, `description`, `value` all read (`choices.cpp` `ItemComp` + group); CS checks pass |
| `ScatterChart` | B C | `Charts/ScatterChart.ts` | not rendered | no registry entry; unknown frame + hook |
| `ScatterSeries` | B C | `Charts/ScatterSeries.ts` | not rendered | no registry entry; unknown frame + hook |
| `SectionBlock` | C | `SectionBlock/index.tsx` | not rendered | chat-library only, absent from the local default library; no registry entry |
| `SectionItem` | C | `SectionItem/index.tsx` | not rendered | chat-library only; no registry entry |
| `Select` | B C | `Select/index.tsx` | partial | `name`, `items`, `placeholder`, `rules`, `value` (`$binding<string>`), `size` all read (`forms.cpp` `SelectComp`); CS checks pass; **partial by the strict rule: upstream disables it while the program streams (`disabled={isStreaming}`, `Select/index.tsx:70`); this renderer keeps it enabled** (grep `streaming` in `buttons.cpp`, `forms.cpp`, `choices.cpp` is empty; README "Known limits of these fields"), so a submission made before the stream ends runs on the partial program |
| `SelectItem` | B C | `Select/index.tsx` | faithful | `value`, `label` consumed by the parent `Select` (data-only, draws nothing alone, as upstream); CS data-only checks pass |
| `Separator` | B C | `Separator/index.tsx` | partial | `orientation` drawn (`layout.cpp` `SeparatorComp`); the `decorative` prop is never read (it has no visual effect upstream either, but the strict rule counts an unread prop as a deviation) |
| `Series` | B C | `Charts/Series.ts` | faithful | `category`, `values` consumed by the parent charts (data-only, as upstream); CS chart checks pass |
| `SingleStackedBarChart` | B C | `Charts/SingleStackedBarChart.ts` | not rendered | no registry entry; unknown frame + hook |
| `Slice` | B C | `Charts/Slice.ts` | faithful | `category`, `value` consumed by `PieChart` (data-only, as upstream); CS chart checks pass |
| `Slider` | B C | `Slider/index.tsx` | partial | all props are read (`renderer/fltk/components/forms.cpp:331` `SliderComp`), **but only one knob is drawn: the first number of the list; further numbers are kept and sent back unchanged, never editable**, and the binding is written during the drag (`FL_WHEN_CHANGED`) — the wave 9 deviation, restated in `README.md`; also enabled while the program streams, where upstream disables it (`disabled={isStreaming}`, `Slider/index.tsx:60`) |
| `SnippetCardBlock` | B C | `SnippetCardBlock/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `SnippetCardItem` | B C | `SnippetCardBlock/schema.ts` | not rendered | no registry entry; unknown frame + hook |
| `Stack` | B | `Stack/index.tsx` | faithful | `children`, `direction`, `gap`, `align`, `justify`, `wrap` all applied by the flex layout (`layout.cpp` `StackComp`, `flexStyle` in `component.hpp`); CS checks pass |
| `Steps` | B C | `Steps/index.tsx` | faithful | its only prop `items` is synced (`disclosure.cpp` `StepsComp`); CS checks pass |
| `StepsItem` | B C | `Steps/index.tsx` | faithful | `title`, `details` both drawn (`disclosure.cpp` `StepsItemComp`); CS checks pass |
| `SwitchGroup` | B C | `SwitchGroup/index.tsx` | partial | `name`, `items`, `variant`, `value` (`$binding<Record<string, boolean>>`) all handled (`choices.cpp` `GroupComp`); the upstream schema gives it no `rules` prop, and none is enforced; CS checks pass; **partial by the strict rule: upstream disables it while the program streams (`disabled={isStreaming}`, `SwitchGroup/index.tsx:67`); this renderer keeps it enabled** (grep `streaming` in `buttons.cpp`, `forms.cpp`, `choices.cpp` is empty; README "Known limits of these fields"), so a submission made before the stream ends runs on the partial program |
| `SwitchItem` | B C | `SwitchGroup/index.tsx` | faithful | `label`, `description`, `name`, `defaultChecked` all read (`choices.cpp`); CS checks pass |
| `TabItem` | B C | `Tabs/index.tsx` | partial | `value`, `trigger`, `content` all read (`disclosure.cpp` `TabItemComp`); CS checks pass; **partial by the strict rule: the item itself is data-only (`value`, `trigger`, `content` all read), but which item is shown at the end of the stream is the `Tabs` deviation above** |
| `Table` | B C | `Table/index.tsx` | partial | its only prop `columns` is consumed (`table.cpp` `TableComp`); paginated by 10 rows like upstream (`DEFAULT_PAGE_SIZE = 10` in the upstream file; `kPageRows = 10`, `renderer/fltk/components/table.cpp:11`), with previous/next buttons and an `n / N` indicator when there is more than one page; CS table checks pass, including first, next and previous page; **partial by the strict rule: upstream draws a `TableSkeleton` (5 rows, at least 3 columns) while a query is loading and the table has no row (`Table/index.tsx`, `isQueryLoading && rowCount === 0`); this renderer has no skeleton state (grep `skeleton` in `renderer/` is empty), so no placeholder is drawn while the query is loading** |
| `Tabs` | B C | `Tabs/index.tsx` | partial | its only prop `items` is synced (`disclosure.cpp` `TabsComp`); CS checks pass; **partial by the strict rule, end-of-stream state: upstream keeps the tab the model was last writing into (the `activeTab` state is never reset when the stream ends, `Tabs/index.tsx`); this renderer goes back to the first tab when the stream ends (`disclosure.cpp` `TabsComp`: `selected_ = 0` once `!host.streaming()`), so that a segmented replay ends in the state of a one-shot rendering; the follow-while-streaming part matches upstream** |
| `Tag` | B C | `Tag/index.tsx` | partial | `text`, `size`, `variant` drawn (`text.cpp` `TagComp`); the `icon` prop is never drawn (taught as handled nowhere: `client.cpp` ignores `Tag.icon`) |
| `TagBlock` | B C | `TagBlock/index.tsx` | faithful | `tags`, `size` both read (`text.cpp` `TagBlockComp`); CS checks pass |
| `Text` | B C | `Text/index.tsx` | partial | `value` (and the fixtures `text`), `subtext`, `subtextVariant`, `size` are read (`text.cpp` `TextComp`); only the `heading` value of `variant` changes the rendering, the other variant values are ignored |
| `TextArea` | B C | `TextArea/index.tsx` | partial | `name`, `placeholder`, `rows`, `rules`, `value` (`$binding<string>`) all handled (`forms.cpp`); CS checks pass; **partial by the strict rule: upstream disables it while the program streams (`disabled={isStreaming}`, `TextArea/index.tsx:55`); this renderer keeps it enabled** (grep `streaming` in `buttons.cpp`, `forms.cpp`, `choices.cpp` is empty; README "Known limits of these fields"), so a submission made before the stream ends runs on the partial program |
| `TextCallout` | B C | `TextCallout/index.tsx` | faithful | `variant`, `title`, `description` all read (the `Callout` look, neutral by default; `text.cpp` `TextCalloutComp`); CS checks pass |
| `TextContent` | B C | `TextContent/index.tsx` | faithful | `text` (as Markdown, as upstream), `size` both read (`text.cpp` `TextContentComp`); CS checks pass |
| `VisualCardBlock` | B C | `VisualCardBlock/index.tsx` | not rendered | no registry entry; unknown frame + hook |
| `VisualCardItem` | B C | `VisualCardBlock/schema.ts` | not rendered | no registry entry; unknown frame + hook |

### Dedicated probe: do `Chips` and `OptionCards` write a `$binding`, appear in `formState`, and does the system prompt teach them?

Minimal probe `/tmp/chips_probe.cpp` (outside the repository, run under Xvfb `:97` with
`FLTK_BACKEND=x11` against `build-audit`): one `Surface` on the upstream library holding
`Form("f", Buttons([Button("Send")]), [FormControl("Topics", Chips(...)), FormControl("Plan",
OptionCards(...))])`, one click on the second chip and on the first card, then a click on Send.
`cli/client.cpp` was only read, never modified, for the prompt half.

Observed output (verbatim extracts):

```text
bindable props marked=10
Chips props: name type items rules defaultValue
OptionCards props: name type items rules defaultValue
Slider value bindable=1
stream state entries=0
sessionState={}
events=1
EVENT {"type":"continue_conversation","humanFriendlyMessage":"Send","params":{},"formName":"f","formState":{"f":{"topics":{"value":["ui","tools"],"componentType":"input"},"plan":{"value":"free","componentType":"input"}}}}
PROMPT-LINE Chips(name: string, type?: "single" | "multiple", items?: ChipItem[], rules?: null, defaultValue?: string | string[]) — A form field of compact selectable chips for choosing one or many short options; the selection is stored under `name`.
PROMPT-LINE OptionCards(name: string, type?: "single" | "multiple", items?: OptionCard[], rules?: null, defaultValue?: string | string[]) — A form field of selectable cards (title, optional subtitle, optional icon or image) laid out in a responsive grid for choosing one or many options; the selection is stored under `name`.
```

Findings:

1. **`$binding`: no — there is nothing to write.** The upstream schemas of `Chips` and
   `OptionCards` have no `value` prop at all (props are `name`, `type`, `items`, `rules`,
   `defaultValue`), so `bindSignatureProps` marks 10 props on the whole library and neither
   component is among them. The renderer group (`renderer/fltk/components/choices.cpp`
   `PickGroupComp::update`) never reads a `value` prop and never sets `Node::binding`; a pick
   calls `Surface::onValue`, which returns at once when the binding is empty
   (`renderer/fltk/openui_fltk.cpp:390`). After the two picks the probe reads
   `stream state entries=0` and `sessionState={}`: no `$variable` changed. (Contrast `Slider`,
   whose `value` is `$binding<number[]>` and is marked, probe line `Slider value bindable=1`.)
2. **`formState`: yes.** The submitted event carries both picks, in item order, seeded from
   `defaultValue` and updated by the clicks: `topics: ["ui","tools"]` (multiple) and
   `plan: "free"` (single). They arrive through the renderer's unbound-field path
   (`FieldState::edited` is always true for these groups, `choices.cpp` `PickGroupComp::field`),
   handed to the `Session` with `setField` (`fltk:548`); the `Session` itself does not list
   `Chips`/`OptionCards` as inputs (`core/include/openui/core.hpp:277`, `SessionRoles::inputs`),
   which is why the event reports the generic `componentType: "input"` for both. Their `rules`
   are never checked: the `Session` never collects them, and the renderer shows no error for
   them.
3. **System prompt (`cli/client.cpp`, read only): taught as name-stored fields, not as
   `$binding` fields — which matches the code.** `featuresFor` (`client.cpp:81`) lists both
   components (the registry knows them), excludes them from `writableBindings` (only `Input`,
   `TextArea`, `Select`, `CheckBoxGroup`, `RadioGroup`, `SwitchGroup`, `Slider` are writable),
   and ignores their `rules` like every non-field component's. The generated prompt therefore
   prints `rules?: null` for both, `icon?: null` for `ChipItem`, describes each selection as
   "stored under `name`", and never prints a `$binding<...>` for them. It does not promise the
   model a `$variable` write-back, and the one inaccuracy is inherited from upstream: the
   `OptionCards` description still says "optional icon or image", while `topContent` is never
   drawn (the prompt does not override that description).

### Scenes

| Directory | Origin | Proof |
|---|---|---|
| `scenes-upstream/01-dashboard` | upstream scene | tracked since wave 8 (`git log`); `scenecheck` OK |
| `scenes-upstream/02-signup-form` | upstream scene | tracked since wave 8; `scenecheck` OK |
| `scenes-upstream/03-tabs-accordion` | upstream scene | tracked since wave 8; `scenecheck` OK |
| `scenes-upstream/04-markdown` | upstream scene | tracked since wave 8; `scenecheck` OK |
| `scenes-upstream/05-system-monitor` | upstream scene | tracked since wave 8; `scenecheck` OK |
| `scenes-upstream/06-collections` | **written for this project** (a getting-started page exercising `TextCallout`, `Steps`, `ListBlock`, `EntityList`, `TagBlock`, `Carousel`, `Chips`, `OptionCards`) | `scenecheck` OK |
| `scenes-upstream/07-support-ticket`, `08-launch-plan`, `09-task-board` | **written for this project** (wave 15, commit `d4ff11e`) | `scenecheck` OK |

So `scenecheck libraries/openui-default.library.json scenes-upstream` printing nine `OK` lines (the
current count, `f3f5e90`) means 5 upstream scenes plus 4 project scenes. Anywhere else (README, status,
posts) the nine must not be called nine upstream scenes. The 7 demo scenes under `scenes/` are a
separate, fixtures-library set (`scenecheck fixtures/upstream-1.0/library.json scenes`, 7 `OK` lines).
`scenes/playlist.json` selects eight scenes of `scenes-upstream/` for `opensurface demo`.

## What is missing, in priority order

Size: **small** = a local fix in one file; **medium** = several files or an API extension;
**large** = a new subsystem. These are reading estimates, not measurements. The "Rows" column
names what the work would advance.

| Rank | Work | Size | Rows |
|---|---|---|---|
| 1 | Full error object (`message`, `hint`, `toolName`, `severity`), the `runtime` error source, and emission of `Result::errors` to the host on change | medium | L8.8, L8.17, L8.18, P4.9 |
| 2 | Query dependencies that actually wait, failure blocking, `query-cycle`, and the `__openui_*` state keys | medium | L6.3, L6.4, L6.5, L6.7, L8.6 |
| 3 | The 34 unrendered upstream components of `openuiLibrary` (38 with the chat-library names) (charts first: `AreaChart`, `RadarChart`, scatter family; then `Modal`, `DatePicker`, `EditableTable`, the card blocks, the image/text atoms) | large | component table (not rendered) |
| 4 | The 26 partial components: skeleton states for `Table` and `PieChart`, disabling the form controls and `Button` while a program streams, upstream's end-of-stream state for `Tabs`/`Accordion`, multi-knob `Slider`, `Chips`/`OptionCards` rules, `ChipItem` icon, `OptionCard` topContent, fetched `ListItem` images (needs a no-network answer), `Carousel` swipe/auto-play, small-size `EntityList` header/footer, `Tag` icon, `Text` variants, `BarChart` stackGroups, HTML in `MarkDownRenderer` | medium each | component table (partial) |
| 5 | Per-query refresh cadence (stop force-refetching every query at the smallest interval); `tool-error`/`mcp-error` distinct from `tool-not-found`; a tool-list hint on errors | small to medium | L6.8, L8.14, L6.23 |
| 6 | Renderer leftovers: blank the surface on a fatal `no-root`, draw scalar children as text, keep an unknown component inside a computed expression | small each | L2.6, L3.4, L8.20 |
| 7 | Tests for the code that is present but unverified (`@First`…`@Ceil` and the other `@Filter` operators, `@Each` semantics, dotted field paths, mid-stream defaults, tool-name case) | small | the "untested" rows |
| 8 | LibrarySpec completeness: read `version`, verify `root`, classify the built-in action `$ref`s by name in the core | small | P2.2, P2.3, P2.6 |

Best coverage gain per effort: rank 1 (four rows, one error type plus one callback), then
rank 5's interval fix (one controller). Rank 3 is the largest user-visible gap and the only
large item; nothing in the conformance suite measures it, because the fixtures library has
only 12 components.

## Deviations found in the other documents

The 2026-12-17 audit listed numbers in `docs/status.md` that no longer matched the gates (88 spike
checks, 16 floatwin checks, "only `Stack`, `Text`, `Slider`, `Button`"). `docs/status.md`, the README
and `docs/measurements.md` have been rewritten since from gate logs, and their counts agree with the
gates table above as of `f3f5e90` (floatwin 23, components 676). One point of the old note still holds:
the "59 passed" covers the core only, in the sense that level 2 runs on `Session`; the renderer
delegates clicks to that same `Session`, and the round trip the fixtures README asks for is performed
(`tools/conformance.cpp:279`, L9.2).

## Appendix: probes

Inputs were given to `openui::parse` with the fixtures library (`Input.value` and `Select.value`
bindable), except where noted. `\n` marks a program newline. Probe binaries: `/tmp/audit_probe`,
`/tmp/audit_crash`, `/tmp/audit_dep`, `/tmp/chips_probe` (all outside the repository).

| Probe | Input or scenario | Observed |
|---|---|---|
| S-markers | a `context` section holding `root = Stack([Text("FROM-CONTEXT")])`, then a `content` section holding `root = Stack([Text("GOOD")])` | root text `GOOD`; `FROM-CONTEXT` never renders |
| S-fences | an `openui-js` block then an `openui` block; inline backticks before the program; code on the ```` ```openui ```` line | correct program rendered (code read + probe of the previous audit; the `openui-js` skip is `parse.cpp:315`) |
| S-fence-string | without a fence: `root = Stack([Text("a\n```\nb")])` | `Text` value is `a\n```\nb`, complete |
| S-ternary | `root = Stack([true ? Query("t", {}) : Text("b")])` | no `inline-reserved`; the child reads `null` |
| S-member-stream | unfinished stream `root = Stack([Metric("m", data.count)])`, snapshot | no `null-required`; the unresolved element is held back |
| S-nbsp | `root = Text("" + ("\u00A05" * 1))` | text `5` (ECMA white space trimmed) |
| S-natives | `@First` … `@Ceil`, `@Filter` with `!= > <= contains`, unknown operator, null operator | conforms to section 3.4 (previous audit probe; code unchanged in shape, `eval.cpp:592`) |
| S-each | nested `@Each` with the same variable, shadowing, non-array input | conforms to section 3.5 (previous audit probe; `eval.cpp:673`) |
| S-func-default | `@Pad("a")` with parameter `w` defaulting to 4 (probe library) | the function receives `w=4` |
| S-state-default | `$a = 1`, `$b = $a + 1`, then `setState("$a", 10)` and a final build | `$b` still reads `2` at finalize (frozen); a streaming snapshot in between reads `11` |
| S-query-default | `q = Query("t", {}, {n: 7})`, `$s = q.n` | `$s` reads null |
| S-after-end | `end()`, then `feed("x = 1\n")`, then `end()` | a new stream: no old root, no orphan `x` |
| S-order | `a = Query("first", ..., {id: 0})`, `b = Query("second", {id: a.id}, {})`, `first` returns `id: 7` | calls `first {}`, `second {id:0}`, `second {id:7}` |
| S-order-failure | same, with `first` unknown | `second {id:0}` is still called; one `tool-not-found` for `first` |
| S-cycle | `a = Query("t", {x: b.v}, ...)`, `b = Query("t", {x: a.v}, ...)` | no error |
| S-prose | `Sorry, I cannot build that.` | `parse-failed` |
| S-error-fields | `root = Stack([Metric("m")])` | canonical error object `{"source":"parser","code":"missing-required","statementId":"root","component":"Metric","path":"/value"}` — no `message`, no `hint` |
| S-unknown-expr | `x = Bogus()`, `root = Stack([Text(x ? "yes" : "no")])` | text `no`, with one `unknown-component` error for `x` |
| S-serialize | `root = Stack([Text("hi", "heading"), Tag("t")])`, then `serialize` and re-parse | `Stack([Text("hi", "heading"), Tag("t")])`; the re-parsed tree is equal |
| S-enum-stream | unfinished stream `root = Stack([Tag("x", "gre`, snapshot | the value `gre` is kept, no `type-mismatch` |
| S-chips-prompt | `Surface` with `Chips` + `OptionCards` in a `Form`, two picks, then Send; plus the generated system prompt | see the dedicated probe section above: no `$binding` written, both picks in `formState`, prompt teaches `rules?: null` and "stored under `name`" |

Honest close (update of 2026-12-18). Done: the rows and components named above were re-read against
`f3f5e90`, the upstream sources of the cross-cutting behaviours were fetched and searched, and the gates
table was regenerated by `scripts/run-gates.sh`. Tested: every gate in the table, executed on
`build-docs` under Xvfb on `:99`, plus ten consecutive runs of `tests/test_live.py`. Not tested: any real
LLM service or real online connector, any real window manager honouring the pin, Wayland, WSLg,
Windows and macOS runs, a real mouse drag. Not re-read: the rows and `file:line` references not named
in "Update of 2026-12-18". None of these is claimed anywhere in this document.
