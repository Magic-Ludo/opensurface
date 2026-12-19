// HostTools: read-only, fixed allow-list of host tools for OpenUI Query statements.
// No shell, no external process, no path supplied by a widget.
// Linux: /proc/stat, /proc/meminfo, statvfs("/"). Windows: GetSystemTimes,
// GlobalMemoryStatusEx, GetDiskFreeSpaceExW on the system volume.
#pragma once
#include <memory>
#include <optional>
#include <string>

#include "openui/core.hpp"

namespace opensurface::host {

enum class ToolStatus { Ok, NotFound, InvalidArgs, Failed };

class HostTools {
 public:
  HostTools() = default;

  static bool isKnown(const std::string& tool);
  // Returns false only for NotFound/InvalidArgs/Failed; `result` is set on Ok.
  // Compatible with openui::ToolFn: false maps to the spec's tool-not-found in Session.
  bool call(const std::string& tool, const openui::json& args, openui::json& result);
  ToolStatus callStatus(const std::string& tool, const openui::json& args, openui::json& result,
                        std::string* error = nullptr);
  openui::ToolFn toolFn();  // captures `this`; the HostTools must outlive the function
  void resetCpuSample();

 private:
  struct CpuSample { unsigned long long total = 0, idle = 0; };
  std::optional<CpuSample> cpuPrev_;
  ToolStatus cpu(openui::json& result, std::string* error);
  ToolStatus memory(openui::json& result, std::string* error);
  ToolStatus disk(openui::json& result, std::string* error);
  ToolStatus clockNow(openui::json& result, std::string* error);
};

// A ToolFn owning its HostTools (CPU samples persist across calls through it).
openui::ToolFn makeToolFn(std::shared_ptr<HostTools> tools);
openui::ToolFn makeDefaultToolFn();

}  // namespace opensurface::host
