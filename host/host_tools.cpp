#include "host_tools.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <sstream>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/statvfs.h>
#endif

namespace opensurface::host {
using openui::json;

bool HostTools::isKnown(const std::string& tool) {
  return tool == "system.cpu" || tool == "system.memory" || tool == "system.disk" || tool == "clock.now";
}

ToolStatus HostTools::callStatus(const std::string& tool, const json& args, json& result, std::string* error) {
  auto fail = [&](ToolStatus s, const char* m) {
    if (error) *error = m;
    return s;
  };
  if (!isKnown(tool)) return fail(ToolStatus::NotFound, "tool-not-found");
  // Every tool takes no argument: a widget must not supply a path, a command or any option.
  if (!args.is_null() && !args.is_object()) return fail(ToolStatus::InvalidArgs, "invalid-args");
  if (args.is_object() && !args.empty()) return fail(ToolStatus::InvalidArgs, "invalid-args");
  if (tool == "system.cpu") return cpu(result, error);
  if (tool == "system.memory") return memory(result, error);
  if (tool == "system.disk") return disk(result, error);
  return clockNow(result, error);
}

bool HostTools::call(const std::string& tool, const json& args, json& result) {
  return callStatus(tool, args, result, nullptr) == ToolStatus::Ok;
}

openui::ToolFn HostTools::toolFn() {
  return [this](const std::string& tool, const json& args, json& result) { return call(tool, args, result); };
}

openui::ToolFn makeToolFn(std::shared_ptr<HostTools> tools) {
  return [tools](const std::string& tool, const json& args, json& result) {
    return tools && tools->call(tool, args, result);
  };
}

openui::ToolFn makeDefaultToolFn() { return makeToolFn(std::make_shared<HostTools>()); }

void HostTools::resetCpuSample() { cpuPrev_.reset(); }

static double pctUsed(double used, double total) {
  if (total <= 0) return 0;
  const double percent = std::clamp(100.0 * used / total, 0.0, 100.0);
  return std::round(percent * 10) / 10;
}

ToolStatus HostTools::clockNow(json& result, std::string* /*error*/) {
  auto now = std::chrono::system_clock::now();
  std::time_t t = std::chrono::system_clock::to_time_t(now);
  std::tm tmv{};
#if defined(_WIN32)
  localtime_s(&tmv, &t);
#else
  localtime_r(&t, &tmv);
#endif
  char date[32] = "", text[32] = "", iso[72] = "";
  std::snprintf(date, sizeof date, "%04d-%02d-%02d", tmv.tm_year + 1900, tmv.tm_mon + 1, tmv.tm_mday);
  std::snprintf(text, sizeof text, "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
  std::snprintf(iso, sizeof iso, "%sT%s", date, text);
  // UTC offset: the UTC wall fields read back as local time give an instant that differs from `t`
  // by exactly the offset (no tm_gmtoff, which is not portable).
  std::tm gm{};
#if defined(_WIN32)
  gmtime_s(&gm, &t);
#else
  gmtime_r(&t, &gm);
#endif
  gm.tm_isdst = -1;
  const long long offsetSec = static_cast<long long>(t) - static_cast<long long>(std::mktime(&gm));
  char zone[64] = "";
  std::strftime(zone, sizeof zone, "%Z", &tmv);
  static const char* const kWeekdays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
  result = json{{"iso", iso}, {"date", date}, {"text", text},
                {"hour", tmv.tm_hour}, {"minute", tmv.tm_min}, {"second", tmv.tm_sec},
                {"unixSeconds", static_cast<long long>(t)},
                {"utcOffsetMinutes", offsetSec / 60}, {"weekday", kWeekdays[tmv.tm_wday % 7]}, {"zone", zone}};
  return ToolStatus::Ok;
}

#if !defined(_WIN32)
ToolStatus HostTools::cpu(json& result, std::string* error) {
  std::ifstream f("/proc/stat");
  std::string line;
  if (!f || !std::getline(f, line)) { if (error) *error = "unavailable"; return ToolStatus::Failed; }
  std::istringstream ss(line);
  std::string tag;
  unsigned long long v[10] = {};
  ss >> tag;
  int n = 0;
  while (n < 10 && (ss >> v[n])) ++n;
  if (tag != "cpu" || n < 4) { if (error) *error = "unavailable"; return ToolStatus::Failed; }
  CpuSample cur{};
  for (int i = 0; i < n; ++i) cur.total += v[i];
  cur.idle = v[3] + (n > 4 ? v[4] : 0);  // idle + iowait
  double percent = 0;
  bool sampled = false;
  if (cpuPrev_ && cur.total > cpuPrev_->total) {
    double dt = static_cast<double>(cur.total - cpuPrev_->total);
    double di = static_cast<double>(cur.idle - cpuPrev_->idle);
    percent = pctUsed(dt - di, dt);
    sampled = true;
  }
  cpuPrev_ = cur;
  result = json{{"percent", percent}, {"sampled", sampled}};
  return ToolStatus::Ok;
}

ToolStatus HostTools::memory(json& result, std::string* error) {
  std::ifstream f("/proc/meminfo");
  if (!f) { if (error) *error = "unavailable"; return ToolStatus::Failed; }
  unsigned long long totalKb = 0, availKb = 0;
  std::string line;
  while (std::getline(f, line)) {
    unsigned long long kb = 0;
    char unit[16] = "";
    if (std::sscanf(line.c_str(), "MemTotal: %llu %15s", &kb, unit) == 2) totalKb = kb;
    else if (std::sscanf(line.c_str(), "MemAvailable: %llu %15s", &kb, unit) == 2) availKb = kb;
  }
  if (!totalKb) { if (error) *error = "unavailable"; return ToolStatus::Failed; }
  const std::uint64_t total = totalKb * 1024, avail = std::min(totalKb, availKb) * 1024;
  const std::uint64_t used = total - avail;
  result = json{{"percent", pctUsed(used, total)}, {"usedBytes", used},
                {"totalBytes", total}, {"availableBytes", avail}};
  return ToolStatus::Ok;
}

ToolStatus HostTools::disk(json& result, std::string* error) {
  struct statvfs st {};
  if (statvfs("/", &st) != 0) { if (error) *error = "unavailable"; return ToolStatus::Failed; }
  const std::uint64_t blockSize = st.f_frsize;
  const std::uint64_t total = st.f_blocks * blockSize, avail = st.f_bavail * blockSize;
  const std::uint64_t used = total - std::min(total, st.f_bfree * blockSize);
  result = json{{"percent", pctUsed(used, total)}, {"usedBytes", used},
                {"totalBytes", total}, {"freeBytes", avail}, {"availableBytes", avail}};
  return ToolStatus::Ok;
}
#else
static unsigned long long fileTimeTicks(const FILETIME& ft) {
  ULARGE_INTEGER u;
  u.LowPart = ft.dwLowDateTime;
  u.HighPart = ft.dwHighDateTime;
  return u.QuadPart;
}

ToolStatus HostTools::cpu(json& result, std::string* error) {
  FILETIME idle{}, kernel{}, user{};
  if (!GetSystemTimes(&idle, &kernel, &user)) { if (error) *error = "unavailable"; return ToolStatus::Failed; }
  CpuSample cur{};
  cur.idle = fileTimeTicks(idle);
  cur.total = fileTimeTicks(kernel) + fileTimeTicks(user);  // kernel includes idle
  double percent = 0;
  bool sampled = false;
  if (cpuPrev_ && cur.total > cpuPrev_->total) {
    double dt = static_cast<double>(cur.total - cpuPrev_->total);
    double di = static_cast<double>(cur.idle - cpuPrev_->idle);
    percent = pctUsed(dt - di, dt);
    sampled = true;
  }
  cpuPrev_ = cur;
  result = json{{"percent", percent}, {"sampled", sampled}};
  return ToolStatus::Ok;
}

ToolStatus HostTools::memory(json& result, std::string* error) {
  MEMORYSTATUSEX ms{};
  ms.dwLength = sizeof(ms);
  if (!GlobalMemoryStatusEx(&ms)) { if (error) *error = "unavailable"; return ToolStatus::Failed; }
  const std::uint64_t total = ms.ullTotalPhys, avail = std::min(ms.ullTotalPhys, ms.ullAvailPhys);
  const std::uint64_t used = total - avail;
  result = json{{"percent", pctUsed(used, total)}, {"usedBytes", used},
                {"totalBytes", total}, {"availableBytes", avail}};
  return ToolStatus::Ok;
}

ToolStatus HostTools::disk(json& result, std::string* error) {
  wchar_t winDir[MAX_PATH] = {};
  if (!GetWindowsDirectoryW(winDir, MAX_PATH) || winDir[0] == L'\0') {
    if (error) *error = "unavailable";
    return ToolStatus::Failed;
  }
  wchar_t root[4] = {winDir[0], L':', L'\\', L'\0'};  // system volume only, never a widget path
  ULARGE_INTEGER avail{}, total{}, freeBytes{};
  if (!GetDiskFreeSpaceExW(root, &avail, &total, &freeBytes)) {
    if (error) *error = "unavailable";
    return ToolStatus::Failed;
  }
  const std::uint64_t tot = total.QuadPart, av = avail.QuadPart;
  const std::uint64_t used = tot - std::min(total.QuadPart, freeBytes.QuadPart);
  result = json{{"percent", pctUsed(used, tot)}, {"usedBytes", used},
                {"totalBytes", tot}, {"freeBytes", av}, {"availableBytes", av}};
  return ToolStatus::Ok;
}
#endif

}  // namespace opensurface::host
