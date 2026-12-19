// tui/view - the pure view: a Model plus a size becomes a Grid. No terminal, no I/O.
#pragma once
#include "grid.hpp"
#include "model.hpp"

namespace opensurface_cli::tui {

// Builds the full screen: title bar, navigation panel, main panel, log pane and key help bar.
// Below 80x24 the grid holds a too-small message instead (the controller falls back before starting).
Grid buildGrid(const Model& m, int width, int height);

}  // namespace opensurface_cli::tui
