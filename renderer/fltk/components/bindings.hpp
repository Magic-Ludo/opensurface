// Host-side setup for a loaded library: which props are two-way bindable (prompt.md 2.3).
#pragma once
#include "openui/core.hpp"

namespace openui_fltk {

// Marks as bindable every prop whose signature in `spec["components"]` reads "name: $binding<...>" (or
// "name?: $binding<...>"). Call it on the library before the first parse. Returns the number of props marked.
int bindSignatureProps(openui::Library& library, const openui::json& spec);

}  // namespace openui_fltk
