// Small helpers shared by the connector sources. Not part of the public host API.
#pragma once
#include <string>

#include "openui/core.hpp"

namespace opensurface::host::detail {

// Reads a regular file of at most maxBytes. `tooBig` is set when it is larger (then false).
bool readFileLimited(const std::string& path, size_t maxBytes, std::string& out, bool* tooBig = nullptr);

// Writes <dir>/<name> through <dir>/.<name>.tmp and a rename; creates dir. False with `err` set
// (no path in `err` beyond the file name).
bool atomicWriteFile(const std::string& dir, const std::string& name, const std::string& content, std::string& err);

bool validUtf8(const std::string& s);
// Invalid sequences replaced by U+FFFD (text from the network is never trusted to be UTF-8).
std::string sanitizeUtf8(const std::string& s);
// Applies sanitizeUtf8 to every string of a JSON value, in place.
void scrubJsonStrings(openui::json& j);

// todo.* and notes.*: files in `dir`, bounded, written atomically. `accepted` is false only when a
// read tool was given an argument; every other failure is {ok:false, error}.
openui::json todoCall(const std::string& tool, const openui::json& args, const std::string& dir, size_t maxItems, bool& accepted);
openui::json notesCall(const std::string& tool, const openui::json& args, const std::string& dir, size_t maxBytes, bool& accepted);
// "" when the stored file is absent or well-formed, else an English problem (doctor).
std::string todoProblem(const std::string& dir);
std::string notesProblem(const std::string& dir);

}  // namespace opensurface::host::detail
