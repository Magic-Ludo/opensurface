// iCalendar (.ics) reader behind calendar.next: UTC, floating, DATE and TZID times, recurrence.
//
// Supported:
//   - DTSTART/DTEND/DURATION as UTC (Z), floating (host local), VALUE=DATE (all day) or TZID;
//   - TZID resolved from the VTIMEZONE blocks of the same file (STANDARD/DAYLIGHT with
//     TZOFFSETFROM/TO and a yearly RRULE, or a single DTSTART), so the offset follows DST;
//   - RRULE FREQ=DAILY|WEEKLY|MONTHLY|YEARLY with INTERVAL, COUNT, UNTIL, BYDAY (an ordinal such as
//     1MO or -1FR is honoured for MONTHLY), BYMONTHDAY (negative allowed), BYMONTH, WKST;
//     EXDATE, RDATE (date-times), RECURRENCE-ID overrides and STATUS:CANCELLED;
//   - expansion limited to `horizonDays` ahead and to a bounded number of steps.
// Not supported (the event is then listed once, at its first occurrence, and counted in the
// report): BYSETPOS, BYYEARDAY, BYWEEKNO, BYHOUR/BYMINUTE/BYSECOND, FREQ=HOURLY|MINUTELY|SECONDLY.
// A TZID with no matching VTIMEZONE block (a bare IANA name) is read as host local time and
// counted in `unknownTimezone`: the host has no time zone database to resolve it.
#pragma once
#include <ctime>
#include <string>
#include <vector>

#include "modules.hpp"

namespace opensurface::host {

struct IcsReport {
  int unsupportedRecurrence = 0;  // events whose RRULE uses an unsupported part
  int unknownTimezone = 0;        // events whose TZID has no VTIMEZONE in the file
  int events = 0;                 // VEVENT blocks read
  bool truncated = false;         // input or expansion hit a safety cap
};

// The next `limit` occurrences ending at/after `now` and starting within `horizonDays`, sorted by start.
std::vector<CalendarEvent> parseIcsEvents(const std::string& icsText, std::time_t now, size_t limit,
                                          IcsReport* report = nullptr, int horizonDays = 400);

// True when `text` looks like an iCalendar document (BEGIN:VCALENDAR near the top).
bool looksLikeIcs(const std::string& text);

}  // namespace opensurface::host
