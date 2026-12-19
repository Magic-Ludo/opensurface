# OpenSurface on Windows (cross-compilation from WSL/Linux)

`opensurface.exe` is produced by **mingw-w64 (posix variant, GCC 13)**, FLTK 1.4.5 compiled by
FetchContent, **static** linking: the .exe only depends on Windows system DLLs
(`KERNEL32, USER32, GDI32, SHELL32, COMCTL32, ole32, WS2_32, comdlg32, gdiplus, WINSPOOL, msvcrt`).
No mingw DLL or `libwinpthread` to ship.

## Build

```bash
sudo apt install g++-mingw-w64-x86-64-posix cmake git
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw.cmake
cmake --build build-win -j                            # everything, spike.exe included
cmake --build build-win -j --target opensurface      # → build-win/opensurface.exe
```

Since 2026-12-16, the full build without `--target` succeeds: the clipboard code of
`examples/spike_main.cpp` (POSIX fcntl/`read`, `xclip`) is guarded by `#ifndef _WIN32` and
the matching check is cleanly skipped on Windows. UNC paths
(`\\wsl.localhost\…`): the mingw libstdc++ `lexically_normal()` loses the `\\` prefix
(`\\srv\share\x\..\y` → `\srv\share\y`, measured by a probe under Wine); `spike` and `opensurface`
now normalise while preserving that prefix (`lexicallyNormalPreserveUnc`, `\\?\UNC\`
brought back to `\\`) and `spike` reads its own path through `GetModuleFileNameW`. UNC probe under
Wine: 5/5; launching a binary from a real UNC path: not tested.

Without root rights, extract the .deb files into a prefix (`apt-get download`, then `dpkg -x`):

```bash
cd ~/opt/mingw-debs && apt-get download binutils-mingw-w64-x86-64 mingw-w64-common \
  mingw-w64-x86-64-dev gcc-mingw-w64-base gcc-mingw-w64-x86-64-posix-runtime \
  gcc-mingw-w64-x86-64-posix g++-mingw-w64-x86-64-posix
for d in *.deb; do dpkg -x "$d" ~/opt/mingw-root; done
cmake -S . -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/toolchain-mingw.cmake \
      -DOPENSURFACE_MINGW_ROOT=$HOME/opt/mingw-root/usr
export PATH=$HOME/opt/mingw-root/usr/bin:$PATH   # so g++ finds cc1plus and as
```

`cmake/toolchain-mingw.cmake` looks for `x86_64-w64-mingw32-g++-posix`, forces `-static`
`-static-libgcc -static-libstdc++`, targets the Windows 10 API (`_WIN32_WINNT=0x0A00`) and only lets
`find_package` look at the mingw sysroot, never the Linux host. Build directories are covered
by `.gitignore` (`/build*/`).

## What is implemented (`#ifdef _WIN32` blocks)

| Topic | Implementation |
|---|---|
| `launchDetached` (`cli/pin.cpp`) | `CreateProcessW`, **no shell**; `lpApplicationName` = absolute path of the host (`GetModuleFileNameW`, so no `PATH` lookup); `DETACHED_PROCESS \| CREATE_NEW_PROCESS_GROUP \| CREATE_BREAKAWAY_FROM_JOB` (second attempt without "breakaway" when the terminal job forbids it); `bInheritHandles = FALSE`; command line quoted by the `CommandLineToArgvW` rules. |
| `--live` (`cli/live.cpp`) | `curl.exe` from `System32` (absolute path, Windows 10 1803+) launched by `CreateProcessW`. argv = `-q -sS -N --no-buffer -i --suppress-connect-headers -K -` (read in `cli/live.cpp:550` at `7beae10`; the Wine probe below recorded `-sS -N --no-buffer -K -` at an earlier commit and was not redone), **nothing sensitive**. URL, `Authorization` header and request body (`data-raw`) arrive through an **anonymous pipe connected to stdin** that curl reads as a config file. Only three handles are inherited (`PROC_THREAD_ATTRIBUTE_HANDLE_LIST`); the environment given to curl is the host's **without** `OPENSURFACE_LLM_API_KEY`; the config buffer is erased (`SecureZeroMemory`); values escaped for the curl config format, key/URL with a control character refused (no line injection). |
| Request encoding | The `argv` of a Windows console application is in the ANSI code page. A request that is not valid UTF-8 is converted to UTF-8 before the request (otherwise `nlohmann::json::dump` throws: measured, that is what crashed with an accented character). |
| Config | `%APPDATA%\opensurface\widgets` (fallback `%USERPROFILE%\AppData\Roaming`). No XDG. |
| Pin (`floatwin.cpp`) | `SetWindowPos(HWND_TOPMOST / HWND_BOTTOM, SWP_NOMOVE\|SWP_NOSIZE\|SWP_NOACTIVATE)` on show, on the button click, and on `FL_UNFOCUS` when the window is not pinned. These blocks already existed; they **needed no change**: they compile and work as they are. |

## Measured (cross-compiled, run under Wine 9.0 + Xvfb, no real Windows)

- Full build of `opensurface.exe`: 0 warnings with `-Wall -Wextra -Wpedantic`. Measured again on
  2026-12-18 at commit `7beae10`, fresh directory `build-win-docs` (FLTK downloaded), full build without
  `--target`: exit 0, 0 `warning:` lines, `opensurface.exe` 7,904,146 bytes (7.5 MiB; 7,847,769 bytes at
  `f3f5e90`, 6,752,927 bytes at `307fa2b`). The Wine runs below date from earlier commits and were **not
  redone** at `7beae10`; no Windows executable was run in that pass. The Windows archive built from that
  directory has 50 files and was not run.
- `list`, `pin <scene>`, `run`, `unpin` end to end: the widget is written into
  `C:\users\<name>\AppData\Roaming\opensurface\widgets`, `pin` returns and the window
  (`run`, independent process) keeps living; `unpin` deletes the file; `unpin ..\evil`
  is refused.
- Profile path **with a space** (a second Wine prefix): `pin` does launch the window.
- Pin: read on the Windows side with a `GetWindowLongPtr(GWL_EXSTYLE)` probe + Z rank:
  `pinned: true` → `WS_EX_TOPMOST` set, rank 0; `pinned: false` → not topmost, rank at the bottom.
- `--live` with the **real `curl.exe` 8.24.0** (official curl.se build, sha256 verified) against
  `tests/fake_sse_server.py`: code 0, 2 visible texts, the server received a POST with
  `Authorization` present and the `system` + `user` messages.
- Fake probe `curl.exe` (earlier commit; the argv has since gained `-q`, `-i` and `--suppress-connect-headers`, and was not probed again): argv = `-sS -N --no-buffer -K -`; the key is **absent** from
  curl's environment; stdin holds the URL, `Bearer …` and `data-raw`. The test key
  appears neither in the host output nor in the server's.
- Request with quotes, backslash and an accented character: received identically by the server.
- Linux unchanged: `cmake --build build` without warnings, `conformance --chunks 100` →
  59 passed / 0 failed, `scenecheck` → all OK, Linux `pin → list → unpin` cycle redone under Xvfb.

## NOT tested: to verify on a real Windows

1. The real **window order**: Wine has no window manager here; only the Windows state
   (`WS_EX_TOPMOST`, Z rank) was read. Check by eye that a pinned window stays
   on top and that an unpinned window goes **behind** the others after a click elsewhere
   (`FL_UNFOCUS` → `HWND_BOTTOM`). Windows raises a clicked window: this behaviour was only
   observed by reading the code.
2. The **Windows** `curl.exe` (the `System32` one, Schannel): tested with the curl.se build (which
   is not Microsoft's); check HTTPS to a real server and the support of
   `-K -` / `data-raw` by the version shipped with the machine. No real network call was made.
3. `DETACHED_PROCESS` with a real terminal (cmd.exe, PowerShell, Windows Terminal), and the case of
   the job forbidding `CREATE_BREAKAWAY_FROM_JOB` (the second attempt is written, not triggered).
4. Antivirus / SmartScreen on an unsigned .exe; high DPI; several screens.
5. User names outside the ANSI code page: paths stay ANSI `std::string`,
   `configDir()` does not handle them.

## Out-of-scope gaps, for whoever owns those files

- (Settled in the code since this list was written; read in the source at `f3f5e90` (the `cli/` changes since then were not re-read for this), **not run on
  Windows**.) `cli/opensurface.cpp` `exePath()` uses `GetModuleFileNameW` on Windows and
  `/proc/self/exe` elsewhere, and the bundled scenes and libraries are looked up next to the executable
  (`exeDir()`); `cli/CMakeLists.txt` no longer compiles absolute Linux paths in
  (`grep OPENSURFACE_DEFAULT cli/` is empty). `--scenes` and `--lib` still override.
- `opensurface.exe` is a **console** application: a double click opens a console. Adding
  `-mwindows` (or `WIN32_EXECUTABLE`) would lose the text output of `list`/`pin` in a terminal (without `AttachConsole`, not tried).
- `cli/pin.cpp`: the error messages still mention `HOME/XDG_CONFIG_HOME`.
- `renderer/fltk/floatwin.hpp`: the "written, not compiled or run" comment is stale.
- The POSIX code of `live.cpp` puts the key in a curl config file without escaping
  quotes or line breaks (a malformed key can inject a line). The Windows code
  escapes and refuses those cases.
- `buildChatRequest`: `dump()` throws on invalid UTF-8 (also on Linux when
  `argv` holds invalid bytes); the proper fix is `error_handler_t::replace`.

## Testing with Wine without root

Wine 9 (Ubuntu noble) can be extracted like mingw: `apt-get download wine64 libwine fonts-wine
libz-mingw-w64`, `dpkg -x` into a prefix, then (1) replace the `lib/wine/wineserver` script
with a version pointing at the prefix's `wineserver64`, (2) export `LD_LIBRARY_PATH`
and `WINEDLLPATH` to `usr/lib/x86_64-linux-gnu[/wine]`, (3) copy `zlib1.dll` (from
`libz-mingw-w64`) into `drive_c/windows/system32`. Display under Xvfb with `DISPLAY` set;
under WSLg, `unset WAYLAND_DISPLAY`. `curl.exe` does not exist in Wine: copy it (official build,
verify the sha256) into the test prefix's `drive_c/windows/system32`.
