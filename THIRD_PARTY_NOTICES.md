# Third-party notices

- **OpenUI** (thesysdev/openui) — MIT, Copyright (c) 2011-2024 Thesys Inc. The conformance fixtures in
  `fixtures/upstream-1.0` are copied from `spec/fixtures/1.0` at commit
  `59610d094a9075381c594b40d3d3753655df537e`. License: `fixtures/UPSTREAM_LICENSE`.
  The upstream component library in `libraries/openui-default.library.json` is likewise derived from
  OpenUI at the same commit, under the MIT License (full text in `libraries/README.md`).
- **nlohmann/json** 3.11.3 — MIT, Copyright (c) 2013-2022 Niels Lohmann (`third_party/nlohmann/json.hpp`).
- **FLTK** 1.4.5 — LGPL 2 with static-linking exception, fetched at build time.
- **fltk-rs/fltk-theme** (https://github.com/fltk-rs/fltk-theme) — MIT. Source of the *technique* only: replace the draw
  functions of FLTK's standard box types with `Fl::set_boxtype()` to get flat, rounded widgets
  (`renderer/fltk/theme.cpp`). No code, colour table or asset was copied; the palettes and the box functions are our own.
