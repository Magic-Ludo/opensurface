// tui/app - the controller: model + terminal + effects (doctor checks, connection test, save).
// Returns std::nullopt when the full-screen UI must not start (not a terminal, TERM=dumb,
// under 80x24), so the caller falls back to the existing line-by-line wizard.
#pragma once
#include <optional>

#include "../../host/modules.hpp"
#include "../doctor.hpp"
#include "../setup.hpp"
#include "model.hpp"

namespace opensurface_cli::tui {

std::optional<int> tryRunSetupTui(const SetupDeps& deps);
std::optional<int> tryRunDoctorTui(const DoctorDeps& deps);

// Doctor rows for a candidate configuration, with the same WARN rules as the text doctor.
std::vector<DoctorRow> computeDoctorRows(const openui::json& cfg, const opensurface::host::ModuleEnv& baseEnv);

}  // namespace opensurface_cli::tui
