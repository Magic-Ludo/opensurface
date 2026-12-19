#include "ics.hpp"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>

#include "civil.hpp"

namespace opensurface::host {
namespace {

using civil::daysFromCivil;
using civil::daysInMonth;
using civil::floorDiv;
using civil::floorMod;
using i64 = long long;

constexpr size_t kMaxLines = 400000;
constexpr size_t kMaxVevents = 5000;
constexpr int kMaxPeriods = 100000;  // steps of one recurrence rule
constexpr size_t kMaxOccurrencesPerEvent = 20000;

std::string upper(std::string s) {
  for (char& c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

std::string trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r");
  if (b == std::string::npos) return {};
  size_t e = s.find_last_not_of(" \t\r");
  return s.substr(b, e - b + 1);
}

std::string unescape(const std::string& s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size()) {
      const char c = s[++i];
      o += (c == 'n' || c == 'N') ? '\n' : c;
    } else {
      o += s[i];
    }
  }
  return o;
}

struct Prop {
  std::string name;                           // upper case
  std::map<std::string, std::string> params;  // upper-case keys, quotes removed
  std::string value;
};

bool parseProp(const std::string& line, Prop& p) {
  // NAME[;PARAM=V[;...]]:value, with quoted parameter values that may contain ':' and ';'.
  bool quoted = false;
  size_t colon = std::string::npos;
  for (size_t i = 0; i < line.size(); ++i) {
    if (line[i] == '"') quoted = !quoted;
    else if (line[i] == ':' && !quoted) {
      colon = i;
      break;
    }
  }
  if (colon == std::string::npos) return false;
  const std::string head = line.substr(0, colon);
  p.value = line.substr(colon + 1);
  p.params.clear();
  size_t start = 0;
  bool first = true;
  quoted = false;
  for (size_t k = 0; k <= head.size(); ++k) {
    if (k < head.size() && head[k] == '"') quoted = !quoted;
    if (k == head.size() || (head[k] == ';' && !quoted)) {
      const std::string part = head.substr(start, k - start);
      if (first) {
        p.name = upper(trim(part));
        first = false;
      } else {
        const size_t eq = part.find('=');
        if (eq != std::string::npos) {
          std::string v = part.substr(eq + 1);
          if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
          p.params[upper(trim(part.substr(0, eq)))] = v;
        }
      }
      start = k + 1;
    }
  }
  return !p.name.empty();
}

// ───────────────────────── time zones from VTIMEZONE ─────────────────────────

struct TzRule {
  int offFrom = 0, offTo = 0;  // seconds
  i64 startWall = 0;           // DTSTART of the component as wall-clock seconds
  bool yearly = false;
  int month = 0;               // 1..12 (BYMONTH)
  int ord = 0, wd = -1;        // BYDAY=<ord><wd>, wd 0 = Sunday
  int monthDay = 0;            // BYMONTHDAY
};

struct Tz {
  std::vector<TzRule> rules;
};

int parseOffset(const std::string& v) {
  const std::string s = trim(v);
  if (s.size() < 5 || (s[0] != '+' && s[0] != '-')) return 0;
  const int sign = s[0] == '-' ? -1 : 1;
  const int h = std::atoi(s.substr(1, 2).c_str());
  const int m = std::atoi(s.substr(3, 2).c_str());
  const int sec = s.size() >= 7 ? std::atoi(s.substr(5, 2).c_str()) : 0;
  return sign * (h * 3600 + m * 60 + sec);
}

int weekdayFromCode(const std::string& c) {
  static const char* codes[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
  for (int i = 0; i < 7; ++i)
    if (c == codes[i]) return i;
  return -1;
}

// "20300715T140000" / "20300715" (+ optional Z) -> wall-clock seconds. False on a bad form.
// Years from 1600 are accepted: Outlook time zone blocks start in 1601.
bool parseWall(const std::string& vIn, i64& wall, bool& dateOnly, bool& zulu) {
  std::string v = trim(vIn);
  zulu = !v.empty() && (v.back() == 'Z' || v.back() == 'z');
  if (zulu) v.pop_back();
  dateOnly = false;
  if (v.size() == 8) dateOnly = true;
  else if (!(v.size() == 15 && (v[8] == 'T' || v[8] == 't'))) return false;
  for (size_t i = 0; i < v.size(); ++i)
    if (i != 8 && !std::isdigit(static_cast<unsigned char>(v[i]))) return false;
  auto num = [&](size_t at, size_t n) { return std::atoi(v.substr(at, n).c_str()); };
  const int y = num(0, 4), mo = num(4, 2), d = num(6, 2);
  const int h = dateOnly ? 0 : num(9, 2), mi = dateOnly ? 0 : num(11, 2), s = dateOnly ? 0 : num(13, 2);
  if (y < 1600 || y > 9999 || mo < 1 || mo > 12 || d < 1 || d > daysInMonth(y, mo) || h > 23 || mi > 59 || s > 60) return false;
  wall = daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d)) * 86400 + h * 3600 + mi * 60 + s;
  return true;
}

void parseTzRule(const std::vector<Prop>& props, TzRule& r, bool& ok) {
  bool haveStart = false;
  for (const auto& p : props) {
    if (p.name == "DTSTART") {
      bool dateOnly, zulu;
      haveStart = parseWall(p.value, r.startWall, dateOnly, zulu);
    } else if (p.name == "TZOFFSETFROM") r.offFrom = parseOffset(p.value);
    else if (p.name == "TZOFFSETTO") r.offTo = parseOffset(p.value);
    else if (p.name == "RRULE") {
      std::stringstream ss(p.value);
      std::string part;
      while (std::getline(ss, part, ';')) {
        const size_t eq = part.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = upper(part.substr(0, eq)), v = upper(part.substr(eq + 1));
        if (k == "FREQ") r.yearly = v == "YEARLY";
        else if (k == "BYMONTH") r.month = std::atoi(v.c_str());
        else if (k == "BYMONTHDAY") r.monthDay = std::atoi(v.c_str());
        else if (k == "BYDAY" && v.size() >= 2) {
          r.wd = weekdayFromCode(v.substr(v.size() - 2));
          const std::string o = v.substr(0, v.size() - 2);
          r.ord = o.empty() ? 0 : std::atoi(o.c_str());
        }
      }
    }
  }
  ok = haveStart;
}

// Wall-clock second of the yearly transition of `r` in `year`; false when the rule has none that year.
bool transitionWall(const TzRule& r, int year, i64& wall) {
  const i64 tod = floorMod(r.startWall, 86400);
  const int month = r.month >= 1 && r.month <= 12 ? r.month : 1;
  i64 day;
  if (r.wd >= 0) {
    if (r.ord > 0) {
      const i64 first = daysFromCivil(year, static_cast<unsigned>(month), 1);
      const int delta = (r.wd - civil::weekdayOf(first) + 7) % 7;
      day = first + delta + 7 * (r.ord - 1);
      if (day >= first + daysInMonth(year, month)) return false;
    } else {
      const int n = r.ord < 0 ? -r.ord : 1;
      const i64 last = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(daysInMonth(year, month)));
      const int delta = (civil::weekdayOf(last) - r.wd + 7) % 7;
      day = last - delta - 7 * (n - 1);
    }
  } else if (r.monthDay != 0) {
    const int dim = daysInMonth(year, month);
    const int d = r.monthDay > 0 ? r.monthDay : dim + r.monthDay + 1;
    if (d < 1 || d > dim) return false;
    day = daysFromCivil(year, static_cast<unsigned>(month), static_cast<unsigned>(d));
  } else {
    return false;
  }
  wall = day * 86400 + tod;
  return true;
}

int yearOf(i64 utcSeconds) {
  int y;
  unsigned m, d;
  civil::civilFromDays(floorDiv(utcSeconds, 86400), y, m, d);
  return y;
}

// UTC offset in force at the instant `utc`.
int offsetAtUtc(const Tz& tz, i64 utc) {
  i64 bestInstant = LLONG_MIN;
  int best = 0;
  bool have = false;
  i64 earliest = LLONG_MAX;
  int earliestFrom = 0;
  const int y = yearOf(utc);
  for (const auto& r : tz.rules) {
    if (r.startWall - r.offFrom < earliest) {
      earliest = r.startWall - r.offFrom;
      earliestFrom = r.offFrom;
    }
    auto consider = [&](i64 wall) {
      const i64 instant = wall - r.offFrom;
      if (wall >= r.startWall && instant <= utc && instant > bestInstant) {
        bestInstant = instant;
        best = r.offTo;
        have = true;
      }
    };
    if (!r.yearly) {
      consider(r.startWall);
    } else {
      for (int yy = y - 1; yy <= y; ++yy) {
        i64 w;
        if (transitionWall(r, yy, w)) consider(w);
      }
    }
  }
  return have ? best : earliestFrom;
}

// Wall-clock seconds in `tz` to a UTC instant (first occurrence of an ambiguous time; the offset
// before the change for a time that does not exist).
i64 tzLocalToUtc(const Tz& tz, i64 wall) {
  std::set<int> offsets;
  for (const auto& r : tz.rules) {
    offsets.insert(r.offFrom);
    offsets.insert(r.offTo);
  }
  i64 best = LLONG_MAX;
  for (int off : offsets) {
    const i64 u = wall - off;
    if (offsetAtUtc(tz, u) == off && u < best) best = u;
  }
  if (best != LLONG_MAX) return best;
  return wall - offsetAtUtc(tz, wall - 12 * 3600);
}

// ───────────────────────── events ─────────────────────────

enum class Freq { None, Daily, Weekly, Monthly, Yearly };

struct DayOrd {
  int ord = 0;
  int wd = 0;
};

struct Rule {
  Freq freq = Freq::None;
  int interval = 1;
  i64 count = -1;
  std::string until;  // raw
  std::vector<DayOrd> byDay;
  std::vector<int> byMonthDay, byMonth;
  int wkst = 1;
  bool unsupported = false;
};

struct When {
  bool valid = false;
  bool allDay = false;
  bool utc = false;
  std::string tzid;
  i64 wall = 0;  // wall-clock seconds
};

struct RawEvent {
  std::string uid, summary, location;
  bool cancelled = false;
  When start, end;
  bool hasEnd = false;
  bool hasDuration = false;
  i64 durationSec = 0;
  Rule rule;
  bool hasRule = false;
  std::vector<Prop> exdates, rdates;
  bool hasRecurrenceId = false;
  Prop recurrenceId;
};

When whenOf(const Prop& p) {
  When w;
  bool dateOnly = false, zulu = false;
  if (!parseWall(p.value, w.wall, dateOnly, zulu)) return w;
  w.valid = true;
  const auto vt = p.params.find("VALUE");
  w.allDay = dateOnly || (vt != p.params.end() && upper(vt->second) == "DATE");
  w.utc = zulu && !w.allDay;
  const auto tz = p.params.find("TZID");
  if (tz != p.params.end() && !w.utc && !w.allDay) w.tzid = tz->second;
  return w;
}

bool parseDuration(const std::string& v, i64& out) {
  size_t i = 0;
  int sign = 1;
  if (i < v.size() && (v[i] == '+' || v[i] == '-')) sign = v[i++] == '-' ? -1 : 1;
  if (i >= v.size() || v[i] != 'P') return false;
  ++i;
  bool inTime = false;
  i64 total = 0;
  bool any = false;
  while (i < v.size()) {
    if (v[i] == 'T') {
      inTime = true;
      ++i;
      continue;
    }
    size_t j = i;
    while (j < v.size() && std::isdigit(static_cast<unsigned char>(v[j]))) ++j;
    if (j == i || j >= v.size()) return false;
    const i64 n = std::atoll(v.substr(i, j - i).c_str());
    switch (v[j]) {
      case 'W': total += n * 7 * 86400; break;
      case 'D': total += n * 86400; break;
      case 'H': if (!inTime) return false; total += n * 3600; break;
      case 'M': if (!inTime) return false; total += n * 60; break;
      case 'S': if (!inTime) return false; total += n; break;
      default: return false;
    }
    any = true;
    i = j + 1;
  }
  out = sign * total;
  return any;
}

void parseRule(const std::string& value, Rule& r) {
  std::stringstream ss(value);
  std::string part;
  bool haveFreq = false;
  while (std::getline(ss, part, ';')) {
    const size_t eq = part.find('=');
    if (eq == std::string::npos) continue;
    const std::string k = upper(trim(part.substr(0, eq))), v = upper(trim(part.substr(eq + 1)));
    if (k == "FREQ") {
      haveFreq = true;
      if (v == "DAILY") r.freq = Freq::Daily;
      else if (v == "WEEKLY") r.freq = Freq::Weekly;
      else if (v == "MONTHLY") r.freq = Freq::Monthly;
      else if (v == "YEARLY") r.freq = Freq::Yearly;
      else r.unsupported = true;
    } else if (k == "INTERVAL") r.interval = std::max(1, std::min(1000, std::atoi(v.c_str())));
    else if (k == "COUNT") r.count = std::atoll(v.c_str());
    else if (k == "UNTIL") r.until = v;
    else if (k == "WKST") {
      const int w = weekdayFromCode(v);
      if (w >= 0) r.wkst = w;
    } else if (k == "BYDAY") {
      std::stringstream ds(v);
      std::string tok;
      while (std::getline(ds, tok, ',')) {
        if (tok.size() < 2) continue;
        DayOrd d;
        d.wd = weekdayFromCode(tok.substr(tok.size() - 2));
        const std::string o = tok.substr(0, tok.size() - 2);
        d.ord = o.empty() ? 0 : std::atoi(o.c_str());
        if (d.wd >= 0) r.byDay.push_back(d);
      }
    } else if (k == "BYMONTHDAY" || k == "BYMONTH") {
      std::stringstream ds(v);
      std::string tok;
      while (std::getline(ds, tok, ',')) {
        const int n = std::atoi(tok.c_str());
        if (n != 0) (k == "BYMONTH" ? r.byMonth : r.byMonthDay).push_back(n);
      }
    } else if (k == "BYSETPOS" || k == "BYYEARDAY" || k == "BYWEEKNO" || k == "BYHOUR" || k == "BYMINUTE" ||
               k == "BYSECOND" || k == "BYEASTER") {
      r.unsupported = true;
    }
  }
  if (!haveFreq) r.unsupported = true;
  if (r.freq == Freq::Yearly && !r.byDay.empty() && r.byMonth.empty()) r.unsupported = true;  // weekday of the year
}

// Everything needed to turn wall times into instants.
struct Ctx {
  std::map<std::string, Tz> zones;
};

i64 floatingToUtc(i64 wall) {
  int y;
  unsigned m, d;
  civil::civilFromDays(floorDiv(wall, 86400), y, m, d);
  const i64 tod = floorMod(wall, 86400);
  std::tm tm{};
  tm.tm_year = y - 1900;
  tm.tm_mon = static_cast<int>(m) - 1;
  tm.tm_mday = static_cast<int>(d);
  tm.tm_hour = static_cast<int>(tod / 3600);
  tm.tm_min = static_cast<int>(tod % 3600 / 60);
  tm.tm_sec = static_cast<int>(tod % 60);
  tm.tm_isdst = -1;
  return static_cast<i64>(std::mktime(&tm));
}

// Instant of a wall time for an event's time kind. `approx` is set for an unknown TZID.
i64 toUtc(const Ctx& ctx, const When& w, i64 wall, bool* approx = nullptr) {
  if (w.utc) return wall;
  if (!w.tzid.empty()) {
    const auto it = ctx.zones.find(w.tzid);
    if (it != ctx.zones.end() && !it->second.rules.empty()) return tzLocalToUtc(it->second, wall);
    if (approx) *approx = true;
  }
  return floatingToUtc(wall);
}

// First day (day number) that period `k` of a rule can contain: used to stop at the horizon.
i64 periodStartDay(const Rule& r, i64 startDay, i64 k) {
  int y0;
  unsigned m0, d0;
  civil::civilFromDays(startDay, y0, m0, d0);
  switch (r.freq) {
    case Freq::Daily: return startDay + k * r.interval;
    case Freq::Weekly: return startDay - (civil::weekdayOf(startDay) - r.wkst + 7) % 7 + 7 * k * r.interval;
    case Freq::Monthly: {
      const i64 idx = static_cast<i64>(y0) * 12 + (m0 - 1) + k * r.interval;
      const i64 y = floorDiv(idx, 12);
      if (y > 9999) return LLONG_MAX;
      return daysFromCivil(y, static_cast<unsigned>(floorMod(idx, 12)) + 1, 1);
    }
    case Freq::Yearly: {
      const i64 y = y0 + k * r.interval;
      if (y > 9999) return LLONG_MAX;
      return daysFromCivil(y, 1, 1);
    }
    case Freq::None: break;
  }
  return LLONG_MAX;
}

// Candidate days (day numbers) of period `k` of a rule, sorted.
void periodDays(const Rule& r, i64 startDay, i64 k, std::vector<i64>& out) {
  out.clear();
  int y0;
  unsigned m0, d0;
  civil::civilFromDays(startDay, y0, m0, d0);
  auto monthDays = [&](int y, int m) {
    const int dim = daysInMonth(y, m);
    const i64 first = daysFromCivil(y, static_cast<unsigned>(m), 1);
    std::vector<i64> days;
    auto addDay = [&](int d) {
      if (d >= 1 && d <= dim) days.push_back(first + d - 1);
    };
    if (!r.byMonthDay.empty()) {
      for (int md : r.byMonthDay) addDay(md > 0 ? md : dim + md + 1);
      if (!r.byDay.empty()) {  // BYDAY narrows BYMONTHDAY
        std::vector<i64> kept;
        for (i64 d : days)
          for (const auto& bd : r.byDay)
            if (civil::weekdayOf(d) == bd.wd) {
              kept.push_back(d);
              break;
            }
        days = kept;
      }
    } else if (!r.byDay.empty()) {
      for (const auto& bd : r.byDay) {
        if (bd.ord == 0) {
          for (int d = 1; d <= dim; ++d)
            if (civil::weekdayOf(first + d - 1) == bd.wd) days.push_back(first + d - 1);
        } else if (bd.ord > 0) {
          const int delta = (bd.wd - civil::weekdayOf(first) + 7) % 7;
          const i64 day = first + delta + 7 * (bd.ord - 1);
          if (day < first + dim) days.push_back(day);
        } else {
          const i64 last = first + dim - 1;
          const int delta = (civil::weekdayOf(last) - bd.wd + 7) % 7;
          const i64 day = last - delta - 7 * (-bd.ord - 1);
          if (day >= first) days.push_back(day);
        }
      }
    } else {
      addDay(static_cast<int>(d0));
    }
    return days;
  };
  auto monthAllowed = [&](int m) {
    return r.byMonth.empty() || std::find(r.byMonth.begin(), r.byMonth.end(), m) != r.byMonth.end();
  };
  switch (r.freq) {
    case Freq::Daily: {
      const i64 day = startDay + k * r.interval;
      const int wd = civil::weekdayOf(day);
      int y;
      unsigned m, d;
      civil::civilFromDays(day, y, m, d);
      bool ok = true;
      if (!r.byDay.empty()) {
        ok = false;
        for (const auto& bd : r.byDay)
          if (bd.wd == wd) ok = true;
      }
      if (ok && !r.byMonthDay.empty()) {
        ok = false;
        const int dim = daysInMonth(y, static_cast<int>(m));
        for (int md : r.byMonthDay)
          if (static_cast<int>(d) == (md > 0 ? md : dim + md + 1)) ok = true;
      }
      if (ok && !monthAllowed(static_cast<int>(m))) ok = false;
      if (ok) out.push_back(day);
      break;
    }
    case Freq::Weekly: {
      const i64 weekStart = periodStartDay(r, startDay, k);
      std::vector<int> wds;
      if (r.byDay.empty()) wds.push_back(civil::weekdayOf(startDay));
      else
        for (const auto& bd : r.byDay) wds.push_back(bd.wd);
      for (int wd : wds) {
        const i64 day = weekStart + (wd - r.wkst + 7) % 7;
        int y;
        unsigned m, d;
        civil::civilFromDays(day, y, m, d);
        if (monthAllowed(static_cast<int>(m))) out.push_back(day);
      }
      break;
    }
    case Freq::Monthly: {
      const i64 idx = static_cast<i64>(y0) * 12 + (m0 - 1) + k * r.interval;
      const i64 y = floorDiv(idx, 12);
      if (y > 9999) break;
      const int m = static_cast<int>(floorMod(idx, 12)) + 1;
      if (!monthAllowed(m)) break;
      out = monthDays(static_cast<int>(y), m);
      break;
    }
    case Freq::Yearly: {
      const i64 y = y0 + k * r.interval;
      if (y > 9999) break;
      std::vector<int> months = r.byMonth;
      if (months.empty()) months.push_back(static_cast<int>(m0));
      for (int m : months) {
        if (m < 1 || m > 12) continue;
        auto md = monthDays(static_cast<int>(y), m);
        out.insert(out.end(), md.begin(), md.end());
      }
      break;
    }
    case Freq::None: break;
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
}

// A conservative period index (two periods early) for the period holding `targetDay`.
i64 periodIndexNear(const Rule& r, i64 startDay, i64 targetDay) {
  if (targetDay <= startDay) return 0;
  i64 k = 0;
  switch (r.freq) {
    case Freq::Daily: k = (targetDay - startDay) / r.interval; break;
    case Freq::Weekly: k = (targetDay - startDay) / (7 * r.interval); break;
    case Freq::Monthly: {
      int y0, y1;
      unsigned m0, d0, m1, d1;
      civil::civilFromDays(startDay, y0, m0, d0);
      civil::civilFromDays(targetDay, y1, m1, d1);
      k = (static_cast<i64>(y1) * 12 + m1 - (static_cast<i64>(y0) * 12 + m0)) / r.interval;
      break;
    }
    case Freq::Yearly: {
      int y0, y1;
      unsigned m, d;
      civil::civilFromDays(startDay, y0, m, d);
      civil::civilFromDays(targetDay, y1, m, d);
      k = (y1 - y0) / r.interval;
      break;
    }
    case Freq::None: break;
  }
  return std::max<i64>(0, k - 2);
}

struct Occurrence {
  i64 startUtc, endUtc;
  bool allDay, approx;
  const RawEvent* ev;
};

}  // namespace

bool looksLikeIcs(const std::string& text) {
  const size_t at = text.find("BEGIN:VCALENDAR");
  return at != std::string::npos && at < 1024;
}

std::vector<CalendarEvent> parseIcsEvents(const std::string& text, std::time_t now, size_t limit, IcsReport* report,
                                          int horizonDays) {
  IcsReport localReport;
  IcsReport& rep = report ? *report : localReport;
  rep = IcsReport{};
  Ctx ctx;

  // Unfold and split.
  std::vector<std::string> lines;
  {
    size_t pos = 0;
    while (pos < text.size()) {
      size_t nl = text.find('\n', pos);
      if (nl == std::string::npos) nl = text.size();
      std::string line = text.substr(pos, nl - pos);
      pos = nl + 1;
      if (!line.empty() && line.back() == '\r') line.pop_back();
      if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) {
        if (!lines.empty()) lines.back() += line.substr(1);
      } else if (!line.empty()) {
        lines.push_back(std::move(line));
      }
      if (lines.size() > kMaxLines) {
        rep.truncated = true;
        break;
      }
    }
  }

  std::vector<RawEvent> events;
  Tz curTz;
  std::string curTzid;
  bool inTz = false, inTzComp = false, inEvent = false;
  int nested = 0;
  RawEvent cur;
  std::vector<Prop> compProps;
  for (const auto& line : lines) {
    const std::string head = upper(line.substr(0, 16));
    if (head.compare(0, 6, "BEGIN:") == 0) {
      const std::string what = upper(trim(line.substr(6)));
      if (what == "VTIMEZONE") {
        inTz = true;
        curTz = Tz{};
        curTzid.clear();
      } else if (inTz && (what == "STANDARD" || what == "DAYLIGHT")) {
        inTzComp = true;
        compProps.clear();
      } else if (what == "VEVENT") {
        inEvent = true;
        nested = 0;
        cur = RawEvent{};
      } else if (inEvent) {
        ++nested;  // VALARM and other nested components: their properties are not the event's
      }
      continue;
    }
    if (head.compare(0, 4, "END:") == 0) {
      const std::string what = upper(trim(line.substr(4)));
      if (what == "VTIMEZONE") {
        if (inTz && !curTzid.empty()) ctx.zones[curTzid] = curTz;
        inTz = inTzComp = false;
      } else if (inTz && (what == "STANDARD" || what == "DAYLIGHT")) {
        TzRule r;
        bool ok = false;
        parseTzRule(compProps, r, ok);
        if (ok) curTz.rules.push_back(r);
        inTzComp = false;
      } else if (what == "VEVENT") {
        if (inEvent && cur.start.valid) {
          ++rep.events;
          if (events.size() < kMaxVevents) events.push_back(cur);
          else rep.truncated = true;
        }
        inEvent = false;
        nested = 0;
      } else if (inEvent && nested > 0) {
        --nested;
      }
      continue;
    }
    Prop p;
    if (!parseProp(line, p)) continue;
    if (inTzComp) {
      compProps.push_back(std::move(p));
    } else if (inTz) {
      if (p.name == "TZID") curTzid = trim(p.value);
    } else if (inEvent && nested == 0) {
      if (p.name == "DTSTART") cur.start = whenOf(p);
      else if (p.name == "DTEND") {
        cur.end = whenOf(p);
        cur.hasEnd = cur.end.valid;
      } else if (p.name == "DURATION") cur.hasDuration = parseDuration(trim(p.value), cur.durationSec);
      else if (p.name == "SUMMARY") cur.summary = unescape(trim(p.value));
      else if (p.name == "LOCATION") cur.location = unescape(trim(p.value));
      else if (p.name == "UID") cur.uid = trim(p.value);
      else if (p.name == "STATUS") cur.cancelled = upper(trim(p.value)) == "CANCELLED";
      else if (p.name == "RRULE") {
        cur.hasRule = true;
        parseRule(p.value, cur.rule);
      } else if (p.name == "EXDATE") cur.exdates.push_back(p);
      else if (p.name == "RDATE") cur.rdates.push_back(p);
      else if (p.name == "RECURRENCE-ID") {
        cur.hasRecurrenceId = true;
        cur.recurrenceId = p;
      }
    }
  }

  const i64 nowU = static_cast<i64>(now);
  const i64 horizon = nowU + static_cast<i64>(std::max(1, horizonDays)) * 86400;

  // Overrides: (uid, original instant) pairs that a RECURRENCE-ID event replaces.
  std::set<std::pair<std::string, i64>> overridden;
  for (const auto& e : events) {
    if (!e.hasRecurrenceId || e.uid.empty()) continue;
    const When w = whenOf(e.recurrenceId);
    if (!w.valid) continue;
    overridden.insert({e.uid, toUtc(ctx, w, w.wall)});
  }

  std::vector<Occurrence> found;
  for (const auto& e : events) {
    if (e.cancelled) continue;
    bool approx = false;
    const i64 u0 = toUtc(ctx, e.start, e.start.wall, &approx);
    if (approx) ++rep.unknownTimezone;
    // Length of one occurrence: whole days for an all-day event, seconds otherwise.
    i64 durWall = 0;
    i64 durAbs = 0;
    if (e.start.allDay) {
      if (e.hasEnd && e.end.wall > e.start.wall) durWall = e.end.wall - e.start.wall;
      else if (e.hasDuration) durWall = std::max<i64>(e.durationSec, 0);
      else durWall = 86400;
    } else if (e.hasEnd) {
      durAbs = std::max<i64>(0, toUtc(ctx, e.end, e.end.wall) - u0);
    } else if (e.hasDuration) {
      durAbs = std::max<i64>(0, e.durationSec);
    }

    std::set<i64> exUtc, exDays;
    for (const auto& ex : e.exdates) {
      std::stringstream ss(ex.value);
      std::string tok;
      while (std::getline(ss, tok, ',')) {
        Prop one = ex;
        one.value = tok;
        When w = whenOf(one);
        if (!w.valid) continue;
        if (w.allDay) {
          exDays.insert(floorDiv(w.wall, 86400));
        } else {
          if (w.tzid.empty() && !w.utc) {
            w.tzid = e.start.tzid;
            w.utc = e.start.utc;
          }
          exUtc.insert(toUtc(ctx, w, w.wall));
        }
      }
    }
    size_t emitted = 0;
    auto emitAt = [&](const When& kind, i64 wall) {
      const i64 su = toUtc(ctx, kind, wall);
      if (exUtc.count(su) || exDays.count(floorDiv(wall, 86400))) return;
      if (!e.uid.empty() && !e.hasRecurrenceId && overridden.count({e.uid, su})) return;
      const i64 eu = e.start.allDay ? toUtc(ctx, kind, wall + durWall) : su + durAbs;
      if (e.start.allDay ? eu <= nowU : eu < nowU) return;
      if (emitted >= kMaxOccurrencesPerEvent) return;
      ++emitted;
      found.push_back({su, eu, e.start.allDay, approx, &e});
    };

    const bool unsupported = e.hasRule && (e.rule.unsupported || e.rule.freq == Freq::None);
    if (unsupported) ++rep.unsupportedRecurrence;
    const bool recurring = e.hasRule && !unsupported && !e.hasRecurrenceId;
    if (!recurring) {
      emitAt(e.start, e.start.wall);
    } else {
      const Rule& r = e.rule;
      i64 untilU = LLONG_MAX;
      if (!r.until.empty()) {
        Prop up;
        up.value = r.until;
        const When uw = whenOf(up);
        if (uw.valid) {
          if (uw.allDay) untilU = toUtc(ctx, e.start, uw.wall + 86400) - 1;  // the whole last day
          else if (uw.utc) untilU = uw.wall;
          else untilU = toUtc(ctx, e.start, uw.wall);
        }
      }
      const i64 startDay = floorDiv(e.start.wall, 86400);
      const i64 tod = floorMod(e.start.wall, 86400);
      const i64 horizonDay = floorDiv(horizon, 86400) + 2;
      // Without COUNT, jump close to `now`; with COUNT every period from the start is counted.
      i64 k = 0;
      if (r.count < 0) {
        const i64 spanDays = (e.start.allDay ? durWall : durAbs) / 86400 + 1;
        k = periodIndexNear(r, startDay, floorDiv(nowU, 86400) - 3 - spanDays);
      }
      i64 produced = 0;
      std::vector<i64> days;
      bool done = false;
      i64 stepsLeft = kMaxPeriods;
      for (; !done && stepsLeft > 0; ++k, --stepsLeft) {
        if (periodStartDay(r, startDay, k) > horizonDay) break;
        periodDays(r, startDay, k, days);
        for (i64 day : days) {
          if (day < startDay) continue;
          if (r.count >= 0 && produced >= r.count) {
            done = true;
            break;
          }
          const i64 wall = day * 86400 + tod;
          const i64 su = toUtc(ctx, e.start, wall);
          if (su > untilU || su > horizon) {
            done = true;
            break;
          }
          ++produced;
          emitAt(e.start, wall);
        }
        if (emitted >= kMaxOccurrencesPerEvent) done = true;
      }
      if (stepsLeft <= 0 && !done) rep.truncated = true;
    }
    // RDATE: extra occurrences (date-times or dates).
    for (const auto& rd : e.rdates) {
      std::stringstream ss(rd.value);
      std::string tok;
      while (std::getline(ss, tok, ',')) {
        Prop one = rd;
        one.value = tok;
        When w = whenOf(one);
        if (!w.valid) continue;
        if (w.tzid.empty() && !w.utc && !w.allDay) w.tzid = e.start.tzid;
        emitAt(w, w.wall);
      }
    }
  }

  std::sort(found.begin(), found.end(), [](const Occurrence& a, const Occurrence& b) {
    if (a.startUtc != b.startUtc) return a.startUtc < b.startUtc;
    return a.ev->summary < b.ev->summary;
  });
  auto isoLocal = [](i64 t) {
    std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
#if defined(_WIN32)
    localtime_s(&tm, &tt);
#else
    localtime_r(&tt, &tm);
#endif
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02d-%02dT%02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                  tm.tm_hour, tm.tm_min, tm.tm_sec);
    return std::string(buf);
  };
  auto isoZ = [](i64 t) {
    const i64 days = floorDiv(t, 86400);
    const i64 rem = floorMod(t, 86400);
    int y;
    unsigned m, d;
    civil::civilFromDays(days, y, m, d);
    char buf[40];
    std::snprintf(buf, sizeof buf, "%04d-%02u-%02uT%02d:%02d:%02dZ", y, m, d, static_cast<int>(rem / 3600),
                  static_cast<int>(rem % 3600 / 60), static_cast<int>(rem % 60));
    return std::string(buf);
  };
  std::vector<CalendarEvent> out;
  for (const auto& o : found) {
    if (out.size() >= limit) break;
    CalendarEvent ce;
    ce.summary = o.ev->summary;
    ce.location = o.ev->location;
    ce.startUtc = static_cast<std::time_t>(o.startUtc);
    ce.endUtc = static_cast<std::time_t>(o.endUtc);
    ce.allDay = o.allDay;
    ce.approximate = o.approx;
    // Written as UTC when the file says an absolute instant (Z or a known TZID); local wall time otherwise.
    const bool absolute = !o.allDay && (o.ev->start.utc || (!o.ev->start.tzid.empty() && !o.approx));
    ce.startIso = absolute ? isoZ(o.startUtc) : isoLocal(o.startUtc);
    ce.endIso = absolute ? isoZ(o.endUtc) : isoLocal(o.endUtc);
    out.push_back(std::move(ce));
  }
  return out;
}

}  // namespace opensurface::host
