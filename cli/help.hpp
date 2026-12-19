// help — the general help page and one page per command. Every line fits `width` columns (80 by default):
// paragraphs are wrapped greedily at word boundaries, tables keep their descriptions beside their names.
#pragma once

#include <ostream>
#include <string>

#include "term.hpp"

namespace opensurface_cli {

// True for a command that has its own page ("--live" names the page of the live mode).
bool hasHelpPage(const std::string& command);
void printHelp(std::ostream& out, const term::Style& style, int width = 80);
void printCommandHelp(std::ostream& out, const term::Style& style, const std::string& command, int width = 80);

}  // namespace opensurface_cli
