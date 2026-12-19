# Resource limits

The core never crashes on generated text (language.md section 10). These
hard bounds, declared in `core/include/openui/core.hpp`, turn excess into an
error value instead of a stack overflow, an exception or unbounded work.

| Bound | Value | Effect when exceeded |
|---|---|---|
| `kMaxParseDepth` | 256 | The parser degrades the too-deep expression to `null` and flags the statement as failed; the rest of the program still parses. |
| `kMaxRefChain` | 256 | A longer reference chain reads as an unresolved reference (the element is left out), like a reference cycle. |
| `kMaxEvalNodes` | 100000 | Evaluation of the current build stops cleanly with one `runtime-error`; already-built parts of the tree stay. Counts every expression node in one build, so repeated references (which are re-evaluated by design) cannot expand exponentially. |
| `kMaxArgs` | 1024 | Extra arguments or elements of one call, list or object are parsed and dropped. |

Other guards with the same intent:

- A numeric member field of any length (`x.99999999999999999999`) is checked
  with overflow-safe arithmetic and simply misses; it never throws.
- Host functions (`Library::impls`) and host tools (`ToolFn`) run inside
  `try/catch (...)`: an exception becomes `runtime-error` (a `SessionError`
  for tools), never an abort.
- A lone UTF-16 surrogate (`\uD800` without its pair, or a stray low
  surrogate) is stored as U+FFFD. Invalid UTF-8 bytes are replaced by U+FFFD
  when a value is converted to JSON, so `dump()` cannot throw on them.
- Any other internal exception during a build is caught in `Stream` and
  reported as one `parse-exception` error with no root (section 8.2).
- The `fuzz` tool bounds its own work: mutated inputs are capped at 8 KiB,
  random inputs at 512 bytes, and the randomized loop stops after 120 s.
  Memory use of the core itself stays proportional to the input text plus
  the node budget above; a program cannot allocate more by nesting or by
  referring to itself.

Rationale: 256 nesting levels and 100000 nodes are far above any program the
fixtures or the demo scenes contain (the largest scene builds a few hundred
nodes), while keeping recursion depth and worst-case evaluation time small
enough for an interactive host.
