// edit — `opensurface edit <nom> "<instruction>"`.
//
// Loads the pinned widget, sends the LLM its source and the instruction, asking for an OpenUI
// Lang PATCH (statements to replace or add, `name = null` to delete), merges with
// openui::mergePatch, then validates: root, no error, no unresolved reference, no orphan,
// complete stream, effective change, Query limited to the host tools. A refused answer gets
// ONE correction (error codes and statement names, never a value).
// Nothing is written until the result is valid; the old version stays in a
// unique <nom>.owidget.bak.
//
// API key and network: only through cli/live.* (runLive).
#pragma once

#include <filesystem>
#include <string>

#include "openui/core.hpp"

// `argv`: the arguments after "edit"; the libraries are the binary's default paths
// (--library/--lib wins). Returns: 0 saved; 1 patch refused; 2 usage,
// widget or file; 3 missing key or refused API URL; 4 to 6 call failure (see runLive).
// Outside the namespace: cli/opensurface.cpp declares it in its dispatch block.
int opensurfaceEdit(int argc, char** argv, const std::string& defaultLibraryPath,
                    const std::string& fixturesLibraryPath);
