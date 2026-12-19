// Unit tests of the connectors: parsers, stores, hub, modules. No network and no curl: the hub
// takes an injected fetch function. Deterministic: fixed "now", POSIX TZ string, temp directories.
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

#include <atomic>
#include <functional>
#include <map>
#include <mutex>

#include "connectors.hpp"
#include "feeds.hpp"
#include "host_tools.hpp"
#include "ics.hpp"
#include "modules.hpp"

namespace fs = std::filesystem;
using namespace opensurface::host;
using openui::json;

static int fails = 0, total = 0;
static void check(bool ok, const std::string& what) {
  ++total;
  if (!ok) ++fails;
  std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
}

static std::string readData(const std::string& name) {
  std::ifstream f(std::string(CONNECTORS_TEST_DATA) + "/" + name, std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

static std::time_t utc(int y, int mo, int d, int h = 0, int mi = 0, int s = 0) {
  std::tm tm{};
  tm.tm_year = y - 1900; tm.tm_mon = mo - 1; tm.tm_mday = d; tm.tm_hour = h; tm.tm_min = mi; tm.tm_sec = s;
#if defined(_WIN32)
  return _mkgmtime(&tm);
#else
  return timegm(&tm);
#endif
}

static std::string iso(std::time_t t) { return formatIsoUtc(static_cast<long long>(t)); }

// ───────────────────────── feeds ─────────────────────────

static void feedTests() {
  Feed f;
  std::string err;
  check(parseFeed(readData("feed.rss"), FeedLimits{}, f, err), "rss: fixture parses (" + err + ")");
  check(f.kind == "rss" && f.title == "Test & News", "rss: kind and channel title decoded");
  check(f.items.size() == 4, "rss: four items");
  if (f.items.size() == 4) {
    check(f.items[0].title == "First story & more", "rss: CDATA title loses its markup");
    check(f.items[0].link == "https://news.example.test/1", "rss: link kept");
    check(f.items[0].published == "2030-12-03T10:30:00Z", "rss: RFC 822 GMT date normalized");
    check(f.items[0].summary == "Hello world this is the first summary.", "rss: HTML summary reduced to text");
    check(f.items[1].title == "Second \xC3\xA9t\xC3\xA9 <story> &xxe; &lol;",
          "rss: numeric references decoded, DOCTYPE entities NOT expanded, escaped markup kept as text");
    check(f.items[1].published == "2030-12-02T06:00:00Z", "rss: +0200 offset converted to UTC");
    check(f.items[1].summary == "Plain & simple", "rss: entity in summary decoded");
    check(f.items[2].link.empty() && f.items[2].published.empty(), "rss: missing link and date stay empty");
    check(f.items[3].link.empty(), "rss: javascript: link dropped");
    check(f.items[3].published.empty(), "rss: unreadable date dropped");
  }
  check(parseFeed(readData("feed.rss"), FeedLimits{2, 160, 200}, f, err) && f.items.size() == 2,
        "rss: maxItems respected");

  check(parseFeed(readData("feed.atom"), FeedLimits{}, f, err), "atom: fixture parses (" + err + ")");
  check(f.kind == "atom" && f.title == "Atom Fixture" && f.items.size() == 2, "atom: kind, title, two entries");
  if (f.items.size() == 2) {
    check(f.items[0].title == "Entry one", "atom: type=html title reduced to text");
    check(f.items[0].link == "https://example.test/e/1", "atom: rel=alternate link preferred over rel=self");
    check(f.items[0].published == "2030-12-03T09:00:00Z", "atom: +01:00 offset converted to UTC");
    check(f.items[0].summary == "Summary one", "atom: summary");
    check(f.items[1].link == "https://example.test/e/2", "atom: link without rel accepted");
    check(f.items[1].published == "2030-12-01T09:00:00Z", "atom: published preferred over updated");
    check(f.items[1].summary == "Body & two", "atom: escaped HTML content reduced to text");
  }
  check(parseFeed(readData("releases.atom"), FeedLimits{}, f, err) && f.items.size() == 2 &&
            f.items[0].title == "v2.0.0" && f.items[0].author == "alice",
        "github releases feed: title and author");

  check(!parseFeed("<html><body>Not a feed</body></html>", FeedLimits{}, f, err) && !err.empty(),
        "html page refused as a feed");
  check(!parseFeed("", FeedLimits{}, f, err), "empty input refused");
  check(!parseFeed("<rss><channel><item><title>broken", FeedLimits{}, f, err) || f.items.size() <= 1,
        "truncated xml does not crash");
  {
    std::string deep = "<rss><channel>";
    for (int i = 0; i < 5000; ++i) deep += "<a>";
    check(!parseFeed(deep, FeedLimits{}, f, err), "absurd nesting refused");
    std::string wide = "<rss><channel>";
    for (int i = 0; i < 200000; ++i) wide += "<i/>";
    wide += "</channel></rss>";
    parseFeed(wide, FeedLimits{}, f, err);
    check(true, "very wide document bounded (no crash)");
    const std::string bomb =
        "<?xml version=\"1.0\"?><!DOCTYPE r [<!ENTITY a \"aaaaaaaaaa\"><!ENTITY b \"&a;&a;&a;&a;&a;&a;&a;&a;\">]>"
        "<rss><channel><title>&b;</title><item><title>&b;</title></item></channel></rss>";
    check(parseFeed(bomb, FeedLimits{}, f, err) && f.title == "&b;", "entity bomb is not expanded");
  }

  long long u = 0;
  check(parseFeedDate("Tue, 03 Dec 2030 10:30:00 GMT", u) && u == utc(2030, 12, 3, 10, 30), "date: rfc822 GMT");
  check(parseFeedDate("03 Dec 2030 10:30 EST", u) && u == utc(2030, 12, 3, 15, 30), "date: rfc822 without weekday/seconds, EST");
  check(parseFeedDate("2030-12-03T10:30:00.123+01:00", u) && u == utc(2030, 12, 3, 9, 30), "date: iso with fraction and offset");
  check(parseFeedDate("2030-12-03", u) && u == utc(2030, 12, 3), "date: bare date");
  check(!parseFeedDate("yesterday", u) && !parseFeedDate("2030-13-45T00:00:00Z", u), "date: garbage refused");

  check(truncateUtf8("abcdef", 3) == "abc\xE2\x80\xA6", "truncate: marks the cut");
  check(truncateUtf8("\xC3\xA9\xC3\xA9\xC3\xA9", 2) == "\xC3\xA9\xC3\xA9\xE2\x80\xA6", "truncate: counts characters, never splits one");
  check(truncateUtf8("abc", 3) == "abc", "truncate: exact length untouched");
  check(htmlToText("<p>a&nbsp;&amp;<br>b</p><script>x()</script>c") == "a & b c", "html: tags dropped, script text kept out");
}

// ───────────────────────── ics ─────────────────────────

static std::string ev(const std::string& body) { return "BEGIN:VEVENT\r\n" + body + "END:VEVENT\r\n"; }
static std::string cal(const std::string& body) { return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\n" + body + "END:VCALENDAR\r\n"; }

static const char* kParisTz =
    "BEGIN:VTIMEZONE\r\nTZID:Europe/Paris\r\n"
    "BEGIN:STANDARD\r\nDTSTART:19701025T030000\r\nTZOFFSETFROM:+0200\r\nTZOFFSETTO:+0100\r\n"
    "RRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=-1SU\r\nEND:STANDARD\r\n"
    "BEGIN:DAYLIGHT\r\nDTSTART:19700329T020000\r\nTZOFFSETFROM:+0100\r\nTZOFFSETTO:+0200\r\n"
    "RRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=-1SU\r\nEND:DAYLIGHT\r\nEND:VTIMEZONE\r\n";

static std::string starts(const std::vector<CalendarEvent>& v) {
  std::string out;
  for (const auto& e : v) out += iso(e.startUtc) + " ";
  return out;
}

static void icsTests() {
  // host local = Paris rules, no tz database needed
#ifdef _WIN32
  _putenv_s("TZ", "CET-1CEST,M3.5.0,M10.5.0/3");
  _tzset();
#else
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
#endif

  // Basics (kept from the previous implementation).
  {
    const std::string text = cal(
        ev("DTSTART:20200101T090000Z\r\nDTEND:20200101T100000Z\r\nSUMMARY:Past\r\n") +
        ev("DTSTART:20300103T090000Z\r\nDTEND:20300103T100000Z\r\nSUMMARY:Third\r\nLOCATION:Room B\r\n") +
        ev("DTSTART:20300101T090000Z\r\nDTEND:20300101T100000Z\r\nSUMMARY:First\r\n") +
        ev("DTSTART:20300102T090000Z\r\nSUMMARY:Second\r\n"));
    auto r = parseIcsEvents(text, utc(2029, 6, 1), 5);
    check(r.size() == 3 && r[0].summary == "First" && r[1].summary == "Second" && r[2].summary == "Third",
          "ics: past excluded, sorted by start");
    check(r.size() == 3 && r[2].location == "Room B", "ics: location");
    check(r.size() == 3 && r[0].startIso == "2030-01-01T09:00:00Z", "ics: UTC start keeps the Z form");
    check(parseIcsEvents(text, utc(2029, 6, 1), 2).size() == 2, "ics: limit respected");
  }
  // Robustness: blank lines inside, LF only, folded lines, escapes, garbage.
  {
    const std::string text = "BEGIN:VCALENDAR\n\nBEGIN:VEVENT\n\nDTSTART:20300101T090000Z\nSUMMARY:Folded\n  title\\, with \\n escapes\nEND:VEVENT\n\nEND:VCALENDAR\n";
    auto r = parseIcsEvents(text, utc(2029, 1, 1), 5);
    check(r.size() == 1 && r[0].summary == "Folded title, with \n escapes", "ics: blank lines, LF endings, unfolding, escapes");
    check(parseIcsEvents("", utc(2029, 1, 1), 5).empty() && parseIcsEvents("\x01\x02garbage\n:::\n", utc(2029, 1, 1), 5).empty(),
          "ics: empty and garbage input give no event");
    check(looksLikeIcs("BEGIN:VCALENDAR\r\n") && !looksLikeIcs("<html>"), "ics: looksLikeIcs");
  }
  // Floating local time and all-day.
  {
    auto r = parseIcsEvents(cal(ev("DTSTART:20310101T090000\r\nDTEND:20310101T100000\r\nSUMMARY:Floating\r\n")), utc(2030, 1, 1), 5);
    check(r.size() == 1 && iso(r[0].startUtc) == "2031-01-01T08:00:00Z", "ics: floating time read as host local (CET)");
    auto d = parseIcsEvents(cal(ev("DTSTART;VALUE=DATE:20310101\r\nDTEND;VALUE=DATE:20310102\r\nSUMMARY:Holiday\r\n")), utc(2030, 1, 1), 5);
    check(d.size() == 1 && d[0].allDay && iso(d[0].startUtc) == "2030-12-31T23:00:00Z", "ics: all-day event flagged, starts at local midnight");
    auto over = parseIcsEvents(cal(ev("DTSTART;VALUE=DATE:20310101\r\nDTEND;VALUE=DATE:20310102\r\nSUMMARY:Holiday\r\n")), utc(2031, 1, 1, 23, 30), 5);
    check(over.empty(), "ics: all-day end is exclusive (gone once the day is over)");
  }
  // TZID with VTIMEZONE: DST follows the file.
  {
    auto summer = parseIcsEvents(cal(std::string(kParisTz) + ev("DTSTART;TZID=Europe/Paris:20310715T140000\r\nDTEND;TZID=Europe/Paris:20310715T150000\r\nSUMMARY:S\r\n")), utc(2031, 1, 1), 5);
    check(summer.size() == 1 && iso(summer[0].startUtc) == "2031-07-15T12:00:00Z", "tzid: summer 14:00 Paris is 12:00Z");
    auto winter = parseIcsEvents(cal(std::string(kParisTz) + ev("DTSTART;TZID=Europe/Paris:20310115T140000\r\nSUMMARY:W\r\n")), utc(2031, 1, 1), 5);
    check(winter.size() == 1 && iso(winter[0].startUtc) == "2031-01-15T13:00:00Z", "tzid: winter 14:00 Paris is 13:00Z");
    auto edges = parseIcsEvents(cal(std::string(kParisTz) +
                                    ev("DTSTART;TZID=Europe/Paris:20310330T015900\r\nSUMMARY:a\r\n") +
                                    ev("DTSTART;TZID=Europe/Paris:20310330T030000\r\nSUMMARY:b\r\n") +
                                    ev("DTSTART;TZID=Europe/Paris:20311026T010000\r\nSUMMARY:c\r\n") +
                                    ev("DTSTART;TZID=Europe/Paris:20311026T040000\r\nSUMMARY:d\r\n")),
                                utc(2031, 1, 1), 9);
    check(starts(edges) == "2031-03-30T00:59:00Z 2031-03-30T01:00:00Z 2031-10-25T23:00:00Z 2031-10-26T03:00:00Z ",
          "tzid: offsets right on both sides of both DST changes (got " + starts(edges) + ")");
    IcsReport rep;
    auto unknown = parseIcsEvents(cal(ev("DTSTART;TZID=Asia/Nowhere:20310715T140000\r\nSUMMARY:U\r\n")), utc(2031, 1, 1), 5, &rep);
    check(unknown.size() == 1 && rep.unknownTimezone == 1 && unknown[0].approximate && iso(unknown[0].startUtc) == "2031-07-15T12:00:00Z",
          "tzid: unknown zone without VTIMEZONE read as host local and reported");
    // A Windows-style TZID with its own block.
    const std::string win =
        "BEGIN:VTIMEZONE\r\nTZID:W. Europe Standard Time\r\nBEGIN:STANDARD\r\nDTSTART:16011028T030000\r\nTZOFFSETFROM:+0200\r\nTZOFFSETTO:+0100\r\n"
        "RRULE:FREQ=YEARLY;INTERVAL=1;BYDAY=-1SU;BYMONTH=10\r\nEND:STANDARD\r\nBEGIN:DAYLIGHT\r\nDTSTART:16010325T020000\r\nTZOFFSETFROM:+0100\r\nTZOFFSETTO:+0200\r\n"
        "RRULE:FREQ=YEARLY;INTERVAL=1;BYDAY=-1SU;BYMONTH=3\r\nEND:DAYLIGHT\r\nEND:VTIMEZONE\r\n";
    auto w = parseIcsEvents(cal(win + ev("DTSTART;TZID=W. Europe Standard Time:20310715T140000\r\nSUMMARY:Win\r\n")), utc(2031, 1, 1), 5);
    check(w.size() == 1 && iso(w[0].startUtc) == "2031-07-15T12:00:00Z", "tzid: Outlook-style zone name resolved from its block");
    // A fixed-offset zone with a single STANDARD block.
    const std::string fixed = "BEGIN:VTIMEZONE\r\nTZID:Fixed\r\nBEGIN:STANDARD\r\nDTSTART:19700101T000000\r\nTZOFFSETFROM:+0530\r\nTZOFFSETTO:+0530\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n";
    auto fx = parseIcsEvents(cal(fixed + ev("DTSTART;TZID=Fixed:20310715T140000\r\nSUMMARY:Fx\r\n")), utc(2031, 1, 1), 5);
    check(fx.size() == 1 && iso(fx[0].startUtc) == "2031-07-15T08:30:00Z", "tzid: fixed-offset zone");
  }
  // Recurrence.
  {
    auto weekly = parseIcsEvents(cal(ev("DTSTART:20300107T080000Z\r\nDTEND:20300107T090000Z\r\nRRULE:FREQ=WEEKLY;BYDAY=MO,WE;COUNT=5\r\nSUMMARY:W\r\n")), utc(2030, 1, 10), 9);
    check(starts(weekly) == "2030-01-14T08:00:00Z 2030-01-16T08:00:00Z 2030-01-21T08:00:00Z ", "rrule: weekly BYDAY with COUNT (got " + starts(weekly) + ")");
    auto daily = parseIcsEvents(cal(ev("DTSTART:20300101T100000Z\r\nDTEND:20300101T110000Z\r\nRRULE:FREQ=DAILY;INTERVAL=2;UNTIL=20300109T235959Z\r\nEXDATE:20300105T100000Z\r\nSUMMARY:D\r\n")), utc(2030, 1, 2), 9);
    check(starts(daily) == "2030-01-03T10:00:00Z 2030-01-07T10:00:00Z 2030-01-09T10:00:00Z ",
          "rrule: daily INTERVAL=2 UNTIL, EXDATE removed (got " + starts(daily) + ")");
    auto lastFri = parseIcsEvents(cal(ev("DTSTART:20300125T100000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=-1FR\r\nSUMMARY:M\r\n")), utc(2030, 1, 26), 3);
    check(starts(lastFri) == "2030-02-22T10:00:00Z 2030-03-29T10:00:00Z 2030-04-26T10:00:00Z ", "rrule: monthly last Friday (got " + starts(lastFri) + ")");
    auto d31 = parseIcsEvents(cal(ev("DTSTART:20300131T100000Z\r\nRRULE:FREQ=MONTHLY;BYMONTHDAY=31\r\nSUMMARY:M31\r\n")), utc(2030, 1, 1), 4);
    check(starts(d31) == "2030-01-31T10:00:00Z 2030-03-31T10:00:00Z 2030-05-31T10:00:00Z 2030-07-31T10:00:00Z ", "rrule: BYMONTHDAY=31 skips short months (got " + starts(d31) + ")");
    auto neg = parseIcsEvents(cal(ev("DTSTART:20300131T100000Z\r\nRRULE:FREQ=MONTHLY;BYMONTHDAY=-1\r\nSUMMARY:Last\r\n")), utc(2030, 2, 1), 2);
    check(starts(neg) == "2030-02-28T10:00:00Z 2030-03-31T10:00:00Z ", "rrule: BYMONTHDAY=-1 is the last day (got " + starts(neg) + ")");
    auto leap = parseIcsEvents(cal(ev("DTSTART;VALUE=DATE:20200229\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:Leap\r\n")), utc(2031, 6, 1), 2);
    check(leap.size() == 1 && leap[0].allDay && leap[0].startIso.compare(0, 10, "2032-02-29") == 0,
          "rrule: yearly Feb 29 only in leap years (got " + (leap.empty() ? std::string("none") : leap[0].startIso) + ")");
    auto yb = parseIcsEvents(cal(ev("DTSTART:20300315T100000Z\r\nRRULE:FREQ=YEARLY;BYMONTH=3,9;BYMONTHDAY=15\r\nSUMMARY:Y\r\n")), utc(2030, 4, 1), 2);
    check(starts(yb) == "2030-09-15T10:00:00Z 2031-03-15T10:00:00Z ", "rrule: yearly BYMONTH list (got " + starts(yb) + ")");
    auto paris = parseIcsEvents(cal(std::string(kParisTz) + ev("DTSTART;TZID=Europe/Paris:20310317T090000\r\nRRULE:FREQ=WEEKLY;COUNT=3\r\nSUMMARY:P\r\n")), utc(2031, 3, 1), 5);
    check(starts(paris) == "2031-03-17T08:00:00Z 2031-03-24T08:00:00Z 2031-03-31T07:00:00Z ",
          "rrule: weekly series keeps 09:00 Paris across the DST change (got " + starts(paris) + ")");
    IcsReport rep;
    auto unsup = parseIcsEvents(cal(ev("DTSTART:20300101T100000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=MO,TU;BYSETPOS=1\r\nSUMMARY:Unsupported\r\n")), utc(2029, 12, 1), 5, &rep);
    check(unsup.size() == 1 && rep.unsupportedRecurrence == 1, "rrule: BYSETPOS unsupported -> first occurrence only, reported");
    auto rdate = parseIcsEvents(cal(ev("DTSTART:20300101T100000Z\r\nRDATE:20300301T100000Z\r\nSUMMARY:R\r\n")), utc(2029, 12, 1), 5);
    check(starts(rdate) == "2030-01-01T10:00:00Z 2030-03-01T10:00:00Z ", "rdate: extra occurrence");
    const std::string ov =
        ev("UID:s1\r\nDTSTART:20300107T080000Z\r\nDTEND:20300107T090000Z\r\nRRULE:FREQ=WEEKLY;COUNT=3\r\nSUMMARY:Series\r\n") +
        ev("UID:s1\r\nRECURRENCE-ID:20300114T080000Z\r\nDTSTART:20300115T100000Z\r\nDTEND:20300115T110000Z\r\nSUMMARY:Moved\r\n");
    auto o = parseIcsEvents(cal(ov), utc(2030, 1, 1), 5);
    check(starts(o) == "2030-01-07T08:00:00Z 2030-01-15T10:00:00Z 2030-01-21T08:00:00Z " && o[1].summary == "Moved",
          "recurrence-id: the override replaces that occurrence (got " + starts(o) + ")");
    auto cancelled = parseIcsEvents(cal(ev("DTSTART:20300107T080000Z\r\nSTATUS:CANCELLED\r\nSUMMARY:X\r\n")), utc(2030, 1, 1), 5);
    check(cancelled.empty(), "status: cancelled event skipped");
    auto dur = parseIcsEvents(cal(ev("DTSTART:20300107T080000Z\r\nDURATION:PT1H30M\r\nSUMMARY:Dur\r\n")), utc(2030, 1, 7, 9, 15), 5);
    check(dur.size() == 1 && iso(dur[0].endUtc) == "2030-01-07T09:30:00Z", "duration: PT1H30M gives the end");
  }
  // Bounded work.
  {
    IcsReport rep;
    auto t0 = std::time(nullptr);
    auto big = parseIcsEvents(cal(ev("DTSTART:19700101T000000Z\r\nRRULE:FREQ=DAILY;COUNT=1000000\r\nSUMMARY:Old\r\n")), utc(2030, 1, 1), 3, &rep);
    check(std::time(nullptr) - t0 <= 2, "bounds: a huge COUNT from 1970 stays fast");
    check(big.size() == 3, "bounds: and still finds the next three occurrences");
    auto fast = parseIcsEvents(cal(ev("DTSTART:19700101T000000Z\r\nRRULE:FREQ=SECONDLY\r\nSUMMARY:S\r\n")), utc(2030, 1, 1), 3, &rep);
    check(fast.size() <= 3, "bounds: FREQ=SECONDLY handled without expansion");
    std::string many;
    for (int i = 0; i < 6000; ++i) many += ev("DTSTART:2031" + std::string(i % 12 + 1 < 10 ? "0" : "") + std::to_string(i % 12 + 1) + "15T100000Z\r\nSUMMARY:E\r\n");
    IcsReport r2;
    auto m = parseIcsEvents(cal(many), utc(2030, 1, 1), 5, &r2);
    check(m.size() == 5 && r2.truncated, "bounds: more VEVENTs than the cap is reported as truncated");
  }
  // JSON shape.
  {
    auto r = parseIcsEvents(cal(ev("DTSTART:20300101T090000Z\r\nDTEND:20300101T100000Z\r\nSUMMARY:J\r\nLOCATION:L\r\n")), utc(2029, 1, 1), 5);
    json j = calendarEventsToJson(r);
    check(j["count"] == 1 && j["events"][0]["summary"] == "J" && j["events"][0]["start"] == "2030-01-01T09:00:00Z" &&
              j["events"][0]["location"] == "L",
          "json: the original fields are kept");
    check(j["events"][0]["date"] == "2030-01-01" && j["events"][0]["time"] == "10:00" && j["events"][0]["allDay"] == false &&
              j["events"][0]["startUnix"] == static_cast<long long>(utc(2030, 1, 1, 9)),
          "json: local date/time, allDay and startUnix added");
  }
}

// ───────────────────────── fake network and helpers ─────────────────────────

// Routes by URL prefix; counts every request; never touches the network.
struct FakeNet {
  struct Route {
    std::string prefix;
    std::function<HttpResponse(const HttpRequest&)> answer;
  };
  std::vector<Route> routes;
  std::mutex m;
  std::vector<std::string> urls;
  std::atomic<int> calls{0};

  static HttpResponse okBody(std::string body) {
    HttpResponse r;
    r.status = 200;
    r.body = std::move(body);
    return r;
  }
  static HttpResponse httpError(int status, int retryAfter = 0) {
    HttpResponse r;
    r.error = FetchError::Http;
    r.status = status;
    r.retryAfterSeconds = retryAfter;
    r.message = "HTTP " + std::to_string(status) + " (host: fake.test)";
    return r;
  }
  void on(const std::string& prefix, std::string body) {
    routes.push_back({prefix, [b = std::move(body)](const HttpRequest&) { return okBody(b); }});
  }
  void onFn(const std::string& prefix, std::function<HttpResponse(const HttpRequest&)> fn) { routes.push_back({prefix, std::move(fn)}); }
  FetchFn fn() {
    return [this](const HttpRequest& req) {
      ++calls;
      {
        std::lock_guard<std::mutex> g(m);
        urls.push_back(req.url);
      }
      for (const auto& r : routes)
        if (req.url.compare(0, r.prefix.size(), r.prefix) == 0) return r.answer(req);
      return httpError(404);
    };
  }
  int count(const std::string& needle) {
    std::lock_guard<std::mutex> g(m);
    int n = 0;
    for (const auto& u : urls)
      if (u.find(needle) != std::string::npos) ++n;
    return n;
  }
  std::string lastUrl() {
    std::lock_guard<std::mutex> g(m);
    return urls.empty() ? "" : urls.back();
  }
};

static std::string tempDir(const std::string& tag) {
  fs::path p = fs::temp_directory_path() / ("opensurface-conn-" + tag + "-" + std::to_string(std::time(nullptr)) + "-" + std::to_string(std::rand()));
  fs::remove_all(p);
  fs::create_directories(p);
  return p.string();
}

struct Clock {
  std::atomic<long long> t{1900000000};  // 2030-03-17
  std::function<std::time_t()> fn() { return [this] { return static_cast<std::time_t>(t.load()); }; }
};

static bool contains(const std::string& hay, const std::string& needle) { return hay.find(needle) != std::string::npos; }

static const char* kSecret = "SECRETTOKEN-9f3a";

// ───────────────────────── configuration ─────────────────────────

static std::string joined(const std::vector<std::string>& v) {
  std::string o;
  for (const auto& s : v) o += s + " | ";
  return o;
}

static void configTests() {
  check(connectorIds().size() == 8 && isConnectorId("weather") && isConnectorId("calendar-link") && !isConnectorId("llm"),
        "config: the eight connector ids");
  for (const auto& id : connectorIds())
    check(validateConnector(id, defaultConnectorSection(id)).empty(), "config: default section of " + id + " is valid");

  check(validateConnector("weather", json{{"enabled", true}, {"city", "Paris"}}).empty(), "weather: city is enough");
  check(validateConnector("weather", json{{"enabled", true}, {"latitude", 48.8}, {"longitude", 2.3}}).empty(), "weather: coordinates are enough");
  check(!validateConnector("weather", json{{"enabled", true}}).empty(), "weather: neither city nor coordinates is refused");
  check(contains(joined(validateConnector("weather", json{{"city", "Paris"}, {"refreshSeconds", 30}})), "60"), "weather: refreshSeconds below 60 refused");
  check(!validateConnector("weather", json{{"city", "Paris"}, {"units", "kelvin"}}).empty(), "weather: unknown units refused");
  check(!validateConnector("weather", json{{"city", "Paris"}, {"baseUrl", "http://api.example.com"}}).empty(), "weather: remote http baseUrl refused");
  check(validateConnector("weather", json{{"city", "Paris"}, {"baseUrl", "http://127.0.0.1:8080"}}).empty(), "weather: loopback http baseUrl accepted");
  check(!validateConnector("weather", json{{"city", "Paris"}, {"token", "x"}}).empty(), "weather: unknown field refused");
  check(!validateConnector("weather", json{{"city", std::string(200, 'a')}}).empty(), "weather: city longer than 80 bytes refused");
  check(!validateConnector("weather", json{{"city", "Pa\nris"}}).empty(), "weather: control character in city refused");

  check(validateConnector("news", json{{"enabled", true}, {"url", "https://news.example.test/rss"}}).empty(), "news: public url accepted");
  check(validateConnector("news", json{{"enabled", true}, {"urlEnv", "NEWS_URL"}}).empty(), "news: urlEnv accepted");
  check(contains(joined(validateConnector("news", json{{"url", "https://x.test/rss?token=abc"}})), "urlEnv"), "news: url with a token-like parameter refused, urlEnv suggested");
  check(contains(joined(validateConnector("news", json{{"url", "https://x.test/rss?a=1&apikey=abc"}})), "urlEnv"), "news: apikey parameter refused");
  const std::string credMsg = joined(validateConnector("news", json{{"url", "https://user:pw-dummy-77@x.test/rss"}}));
  check(!credMsg.empty() && !contains(credMsg, "pw-dummy-77"), "news: url with credentials refused without echoing them");
  check(!validateConnector("news", json{{"url", "https://a.test/x"}, {"urlEnv", "NEWS_URL"}}).empty(), "news: url and urlEnv together refused");
  check(!validateConnector("news", json{{"urlEnv", "https://x.test/rss"}}).empty(), "news: a URL where a variable name is expected refused");
  check(!validateConnector("news", json{{"urlEnv", "OPENSURFACE_LLM_API_KEY"}}).empty() && !validateConnector("news", json{{"urlEnv", "OPENROUTER_API_KEY"}}).empty(),
        "news: the LLM key variables cannot be named as a URL source");
  check(!validateConnector("news", json{{"urlEnv", "NEWS_URL"}, {"maxItems", 99}}).empty(), "news: maxItems above 20 refused");
  check(!validateConnector("news", json{{"enabled", true}}).empty(), "news: enabled without any address refused");

  check(contains(joined(validateConnector("calendar-link", json{{"url", "https://cal.example.test/x.ics"}})), "urlEnv"), "calendar-link: a raw url is refused (private link)");
  check(validateConnector("calendar-link", json{{"enabled", true}, {"urlEnv", "CAL_URL"}}).empty(), "calendar-link: urlEnv accepted");
  check(validateConnector("github", json{{"enabled", true}, {"repos", json::array({"o/r", "o/r2@main"})}}).empty(), "github: repos accepted");
  check(!validateConnector("github", json{{"enabled", true}, {"repos", json::array({"../etc"})}}).empty(), "github: path traversal refused");
  check(!validateConnector("github", json{{"enabled", true}, {"repos", json::array({"o/r@bad branch"})}}).empty(), "github: bad branch refused");
  check(!validateConnector("github", json{{"enabled", true}, {"repos", json::array({"a/1", "a/2", "a/3", "a/4", "a/5", "a/6"})}}).empty(), "github: more than 5 repos refused");
  check(!validateConnector("github", json{{"enabled", true}}).empty(), "github: enabled without repos refused");
  check(validateConnector("json-source", json{{"enabled", true}, {"urlEnv", "J_URL"}, {"values", {{"a", "x.y[0]"}}}}).empty(), "json-source: valid");
  check(!validateConnector("json-source", json{{"urlEnv", "J_URL"}, {"values", {{"a", "x..y"}}}}).empty(), "json-source: bad path refused");
  check(!validateConnector("json-source", json{{"url", "https://x.test/j"}}).empty(), "json-source: raw url refused");
  { json v = json::object(); for (int i = 0; i < 17; ++i) v["k" + std::to_string(i)] = "a"; check(!validateConnector("json-source", json{{"urlEnv", "J_URL"}, {"values", v}}).empty(), "json-source: more than 16 values refused"); }
  check(!validateConnector("todo", json{{"maxItems", 1000}}).empty() && !validateConnector("notes", json{{"maxBytes", 1000000}}).empty(), "todo/notes: bounds refused");
  check(!validateNetwork(json{{"connectTimeoutSec", 0}}).empty() && !validateNetwork(json{{"totalTimeoutSec", 500}}).empty() && !validateNetwork(json{{"maxBytes", 100000000}}).empty() &&
            validateNetwork(json{{"connectTimeoutSec", 3}, {"totalTimeoutSec", 10}, {"maxBytes", 65536}}).empty(),
        "network: bounds");

  // Persistence: only variable names reach the file.
  const std::string dir = tempDir("cfg");
  std::string err;
  json bad = json{{"calendar-link", {{"enabled", true}, {"urlEnv", std::string("https://secret.example/x?t=") + kSecret}}}};
  check(!saveConnectorsConfig(dir, bad, err) && !fs::exists(fs::path(dir) / "connectors.json") && !contains(err, kSecret),
        "save: a URL where a variable name is expected is refused, nothing written, nothing echoed");
  json good = json{{"calendar-link", {{"enabled", true}, {"urlEnv", "CAL_URL"}}}, {"weather", {{"enabled", true}, {"city", "Paris"}}}};
  check(saveConnectorsConfig(dir, good, err), "save: valid configuration written (" + err + ")");
  std::stringstream ss;
  {
    std::ifstream f(fs::path(dir) / "connectors.json");  // closed before the directory is removed (Windows)
    ss << f.rdbuf();
  }
  check(contains(ss.str(), "CAL_URL") && !contains(ss.str(), "http"), "save: the file holds the variable name and no URL");
  check(loadConnectorsConfig(dir) == good, "save/load: round trip");
  check(!fs::exists(fs::path(dir) / ".connectors.json.tmp"), "save: no temporary file left behind");
  check(loadConnectorsConfig("/no/such/dir").empty(), "load: missing file gives an empty configuration");
  { std::ofstream(fs::path(dir) / "connectors.json") << "{broken"; std::string e2; check(loadConnectorsConfig(dir, &e2).empty() && !e2.empty(), "load: unreadable file reported"); }
  check(connectorsConfigFor(json{{"connectors", json::object()}}, "/no/such/dir").empty() &&
            connectorsConfigFor(json{{"connectors", {{"todo", {{"enabled", true}}}}}}, "/x")["todo"]["enabled"] == true,
        "config: a 'connectors' key in config.json wins over the file");
  fs::remove_all(dir);

  // JSON paths.
  json doc = json::parse(readData("doc.json"));
  json out;
  check(validJsonPath("a.b[0].c") && validJsonPath("$.a") && !validJsonPath("a..b") && !validJsonPath("a[") && !validJsonPath("") && !validJsonPath("a.b.c.d.e.f.g.h.i") && !validJsonPath("a[x]") && !validJsonPath("a b"),
        "jsonpath: syntax");
  check(extractJsonPath(doc, "status.load[1]", out) && out == 1.25, "jsonpath: array index");
  check(extractJsonPath(doc, "nested.items[1].label", out) && out == "eight", "jsonpath: nested");
  check(extractJsonPath(doc, "$.count", out) && out == 42, "jsonpath: leading $");
  check(!extractJsonPath(doc, "nope.x", out) && !extractJsonPath(doc, "status.load[9]", out) && !extractJsonPath(doc, "count.x", out), "jsonpath: missing paths");
}

// ───────────────────────── hub ─────────────────────────

static json call(ConnectorHub& hub, const std::string& tool, const json& args, bool* ok = nullptr) {
  json r;
  const bool b = hub.call(tool, args, r);
  if (ok) *ok = b;
  return r;
}

static ConnectorEnv envWith(FakeNet& net, Clock& clock, const std::string& dir, std::map<std::string, std::string> vars = {}) {
  ConnectorEnv e;
  e.configDir = dir;
  e.fetch = net.fn();
  e.now = clock.fn();
  e.firstFetchGraceMs = 3000;
  e.getenv = [vars](const std::string& n) {
    const auto it = vars.find(n);
    return it == vars.end() ? std::string() : it->second;
  };
  return e;
}

static void hubTests() {
  const std::string dir = tempDir("hub");
  // ── weather ──
  {
    FakeNet net;
    Clock clock;
    net.on("https://geo.test/v1/search", readData("geo.json"));
    net.on("https://om.test/v1/forecast", readData("forecast.json"));
    json cfg = {{"weather", {{"enabled", true}, {"city", "Testville"}, {"baseUrl", "https://om.test"}, {"geocodingBaseUrl", "https://geo.test"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    check(hub.answers("weather.now") && !hub.answers("news.latest") && !hub.answers("todo.list"), "hub: only enabled connectors are answered");
    bool ok = false;
    json r = call(hub, "weather.now", json::object(), &ok);
    check(ok && r["status"] == "ok" && r["sample"] == false && r["stale"] == false, "weather: first call waits for the answer");
    check(r["city"] == "Testville" && r["country"] == "Testland" && r["temperature"] == 7.4 && r["apparent"] == 4.9 && r["humidity"] == 81 && r["windSpeed"] == 12.6 && r["code"] == 61 && r["description"] == "Slight rain",
          "weather: current conditions");
    check(r["high"] == 9.1 && r["low"] == 3.3 && r["forecast"].size() == 3 && r["forecast"][1]["description"] == "Overcast" && r["unit"] == "\xC2\xB0" "C" && r["windUnit"] == "km/h",
          "weather: today's range, three-day forecast, units");
    check(contains(r["attribution"].get<std::string>(), "Open-Meteo"), "weather: attribution present (CC BY 4.0)");
    const std::string geoUrl = net.urls.empty() ? "" : net.urls[0];
    check(contains(geoUrl, "name=Testville") && contains(geoUrl, "count=1") && contains(geoUrl, "format=json"), "weather: geocoding request (name, count, format)");
    const std::string fUrl = net.lastUrl();
    check(contains(fUrl, "latitude=48.85") && contains(fUrl, "longitude=2.35") &&
              contains(fUrl, "current=temperature_2m,relative_humidity_2m,apparent_temperature,precipitation,weather_code,wind_speed_10m") &&
              contains(fUrl, "daily=temperature_2m_max,temperature_2m_min,weather_code") && contains(fUrl, "timezone=auto") && contains(fUrl, "forecast_days=3"),
          "weather: forecast request (documented parameter names)");
    const int after = net.calls;
    clock.t += 30;
    call(hub, "weather.now", json::object());
    check(net.calls == after, "weather: a second call inside the refresh interval makes no request");
    clock.t += 700;
    r = call(hub, "weather.now", json::object(), &ok);
    check(ok && r["stale"] == true, "weather: after the interval the cached answer is returned flagged stale");
    check(hub.waitIdle(3000) && net.calls == after + 1, "weather: one background refresh, the city is not geocoded again");
    r = call(hub, "weather.now", json::object());
    check(r["stale"] == false, "weather: fresh again after the refresh");
    call(hub, "weather.now", json{{"url", "https://evil.example"}}, &ok);
    check(!ok && net.calls == after + 1, "weather: any argument is refused, and a refused call makes no request");
  }
  {  // imperial units
    FakeNet net;
    Clock clock;
    net.on("https://om.test/v1/forecast", readData("forecast.json"));
    json cfg = {{"weather", {{"enabled", true}, {"latitude", 48.8}, {"longitude", 2.3}, {"units", "imperial"}, {"baseUrl", "https://om.test"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    bool ok;
    json r = call(hub, "weather.now", json::object(), &ok);
    check(ok && net.count("geo") == 0 && contains(net.lastUrl(), "temperature_unit=fahrenheit") && contains(net.lastUrl(), "wind_speed_unit=mph") && r["unit"] == "\xC2\xB0" "F" && r["windUnit"] == "mph",
          "weather: coordinates skip geocoding, imperial units requested");
  }
  {  // city not found, then errors and back-off
    FakeNet net;
    Clock clock;
    net.on("https://geo.test/v1/search", R"({"generationtime_ms":0.5})");
    json cfg = {{"weather", {{"enabled", true}, {"city", "Nowhere"}, {"baseUrl", "https://om.test"}, {"geocodingBaseUrl", "https://geo.test"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    bool ok = true;
    call(hub, "weather.now", json::object(), &ok);
    check(!ok, "weather: unknown city gives no data");
    json st = hub.status();
    check(st["modules"][0]["id"] == "weather" && contains(st["modules"][0]["error"].get<std::string>(), "Nowhere"), "weather: status names the city that was not found");
  }
  {
    FakeNet net;
    Clock clock;
    std::atomic<int> mode{429};
    net.on("https://geo.test/v1/search", readData("geo.json"));
    net.onFn("https://om.test/v1/forecast", [&](const HttpRequest&) { return mode == 429 ? FakeNet::httpError(429, 120) : FakeNet::okBody(readData("forecast.json")); });
    json cfg = {{"weather", {{"enabled", true}, {"city", "Testville"}, {"baseUrl", "https://om.test"}, {"geocodingBaseUrl", "https://geo.test"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    bool ok = true;
    call(hub, "weather.now", json::object(), &ok);
    hub.waitIdle(3000);
    const int c1 = net.count("/v1/forecast");
    check(!ok && c1 == 1, "backoff: a 429 on the first fetch gives no data");
    clock.t += 90;
    call(hub, "weather.now", json::object());
    hub.waitIdle(3000);
    check(net.count("/v1/forecast") == 1, "backoff: Retry-After of 120 s is honoured (no request after 90 s)");
    mode = 200;
    clock.t += 40;
    json r = call(hub, "weather.now", json::object(), &ok);
    check(ok && net.count("/v1/forecast") == 2 && r["status"] == "ok", "backoff: the next attempt after Retry-After succeeds");
    // Now failing again: stale data is kept.
    mode = 429;
    clock.t += 700;
    call(hub, "weather.now", json::object());
    hub.waitIdle(3000);
    r = call(hub, "weather.now", json::object(), &ok);
    check(ok && r["stale"] == true && r["temperature"] == 7.4 && contains(r["error"].get<std::string>(), "429"), "backoff: a failing refresh keeps the last good answer, stale, with the error");
  }
  {  // refresh floor
    FakeNet net;
    Clock clock;
    net.on("https://om.test/v1/forecast", readData("forecast.json"));
    json cfg = {{"weather", {{"enabled", true}, {"latitude", 1}, {"longitude", 2}, {"refreshSeconds", 5}, {"baseUrl", "https://om.test"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    call(hub, "weather.now", json::object());
    clock.t += 20;
    call(hub, "weather.now", json::object());
    hub.waitIdle(3000);
    check(net.calls == 1, "floor: refreshSeconds 5 is clamped to 60 (no request after 20 s)");
    clock.t += 50;
    call(hub, "weather.now", json::object());
    hub.waitIdle(3000);
    check(net.calls == 2, "floor: a request is made once 60 s have passed");
  }
  // ── news ──
  {
    FakeNet net;
    Clock clock;
    net.on("https://news.example.test/rss", readData("feed.rss"));
    const std::string privateUrl = std::string("https://news.example.test/rss?k=") + kSecret;
    json cfg = {{"news", {{"enabled", true}, {"urlEnv", "NEWS_URL"}, {"maxItems", 3}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir, {{"NEWS_URL", privateUrl}}));
    bool ok;
    json r = call(hub, "news.latest", json::object(), &ok);
    check(ok && r["count"] == 3 && r["items"].size() == 3 && r["title"] == "Test & News" && r["sample"] == false, "news: items capped by maxItems");
    check(r["items"][0]["title"] == "First story & more" && r["items"][0]["link"] == "https://news.example.test/1" && r["items"][0]["published"] == "2030-12-03T10:30:00Z" &&
              r["items"][0]["summary"] == "Hello world this is the first summary.",
          "news: title, link, date, summary");
    check(r["items"][0]["date"] == "2030-12-03" && r["items"][2]["date"] == "" && r["items"][0]["time"] == "10:30" && r["items"][2]["time"] == "",
          "news: a short date and time for display (empty when the feed has none)");
    check(net.lastUrl() == privateUrl, "news: the private URL from the environment is the one requested");
    check(!contains(r.dump(), kSecret) && !contains(hub.status().dump(), kSecret), "news: the private URL never appears in a result or in the status");
  }
  {
    FakeNet net;
    Clock clock;
    json cfg = {{"news", {{"enabled", true}, {"urlEnv", "NEWS_URL"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    bool ok = true;
    call(hub, "news.latest", json::object(), &ok);
    check(!ok && net.calls == 0, "news: an unset variable means no request and no data");
    const std::string st = hub.status().dump();
    check(contains(st, "NEWS_URL") && contains(st, "not set"), "news: the status names the variable, not a value");
  }
  {  // public url in config, html answer
    FakeNet net;
    Clock clock;
    net.on("https://news.example.test/page", "<html><body>Not a feed</body></html>");
    json cfg = {{"news", {{"enabled", true}, {"url", "https://news.example.test/page"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    bool ok = true;
    call(hub, "news.latest", json::object(), &ok);
    check(!ok && contains(hub.status().dump(), "not an RSS or Atom feed"), "news: an HTML page is reported as not a feed");
  }
  // ── github ──
  {
    FakeNet net;
    Clock clock;
    net.on("https://github.test/o/r/releases.atom", readData("releases.atom"));
    net.on("https://github.test/o2/r2/releases.atom", readData("feed.atom"));
    net.on("https://github.test/o/r/commits/main.atom", readData("commits.atom"));
    net.on("https://github.test/o/r/commits/dev.atom", readData("commits.atom"));
    json cfg = {{"github", {{"enabled", true}, {"repos", json::array({"o/r", "o2/r2"})}, {"maxItems", 3}, {"baseUrl", "https://github.test"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    bool ok;
    json r = call(hub, "github.releases", json::object(), &ok);
    check(ok && r["count"] == 3 && r["items"][0]["repo"] == "o2/r2" && r["items"][1]["repo"] == "o2/r2" && r["items"][2]["repo"] == "o/r" && r["items"][2]["title"] == "v2.0.0",
          "github: releases of several repos merged, newest first, capped");
    check(net.count("/o/r/releases.atom") == 1 && net.count("/o2/r2/releases.atom") == 1, "github: one request per repo");
    r = call(hub, "github.commits", json::object(), &ok);
    check(ok && r["items"][0]["title"] == "Fix the thing" && r["items"][0]["author"] == "carol" && net.count("/o/r/commits/main.atom") == 1, "github: commits feed of the default branch");
    json cfg2 = {{"github", {{"enabled", true}, {"repos", json::array({"o/r@dev"})}, {"baseUrl", "https://github.test"}}}};
    FakeNet net2;
    net2.on("https://github.test/o/r/commits/dev.atom", readData("commits.atom"));
    ConnectorHub hub2(cfg2, envWith(net2, clock, dir));
    hub2.call("github.commits", json::object(), r);
    check(net2.count("/o/r/commits/dev.atom") == 1 && net2.calls == 1, "github: o/r@dev asks for the dev branch");
  }
  {  // partial failure
    FakeNet net;
    Clock clock;
    net.on("https://github.test/o/r/releases.atom", readData("releases.atom"));
    net.onFn("https://github.test/o2/r2/releases.atom", [](const HttpRequest&) { return FakeNet::httpError(503); });
    json cfg = {{"github", {{"enabled", true}, {"repos", json::array({"o/r", "o2/r2"})}, {"baseUrl", "https://github.test"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir));
    bool ok;
    json r = call(hub, "github.releases", json::object(), &ok);
    check(ok && r["partialErrors"] == 1 && r["items"].size() == 2, "github: one repo failing still gives the others, flagged");
  }
  // ── calendar link ──
  {
    FakeNet net;
    Clock clock;
    net.on("https://cal.example.test/", readData("tzid.ics"));
    json cfg = {{"calendar-link", {{"enabled", true}, {"urlEnv", "CAL_URL"}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir, {{"CAL_URL", std::string("https://cal.example.test/p/") + kSecret + "/basic.ics"}}));
    bool ok;
    json r = call(hub, "calendar.link", json::object(), &ok);
    check(ok && r["count"] == 1 && r["events"][0]["summary"] == "Paris summer meeting" && r["events"][0]["start"] == "2031-07-15T12:00:00Z", "calendar link: the TZID event, converted");
    check(!contains(r.dump(), kSecret) && !contains(hub.status().dump(), kSecret), "calendar link: the private link never leaks");
    FakeNet net2;
    net2.on("https://cal.example.test/", "<html>login</html>");
    ConnectorHub hub2(cfg, envWith(net2, clock, dir, {{"CAL_URL", "https://cal.example.test/x"}}));
    call(hub2, "calendar.link", json::object(), &ok);
    check(!ok && contains(hub2.status().dump(), "not an iCalendar"), "calendar link: an HTML page is reported as not a calendar");
  }
  // ── json source ──
  {
    FakeNet net;
    Clock clock;
    net.on("https://api.example.test/", readData("doc.json"));
    json cfg = {{"json-source", {{"enabled", true}, {"urlEnv", "J_URL"},
                                  {"values", {{"load", "status.load[1]"}, {"name", "name"}, {"ok", "status.ok"}, {"gone", "nope.x"}, {"n", "nested.items[1].label"}, {"obj", "obj"}}}}}};
    ConnectorHub hub(cfg, envWith(net, clock, dir, {{"J_URL", "https://api.example.test/v1?k=abc"}}));
    bool ok;
    json r = call(hub, "json.values", json::object(), &ok);
    check(ok && r["values"]["load"] == 1.25 && r["values"]["name"] == "fixture" && r["values"]["ok"] == true && r["values"]["gone"].is_null() && r["values"]["n"] == "eight",
          "json-source: values extracted by path");
    check(r["values"]["obj"].is_null() && r["missing"].size() == 2, "json-source: objects and absent paths come back null and are listed as missing");
    FakeNet net2;
    net2.on("https://api.example.test/", "not json at all");
    ConnectorHub hub2(cfg, envWith(net2, clock, dir, {{"J_URL", "https://api.example.test/v1"}}));
    call(hub2, "json.values", json::object(), &ok);
    check(!ok && contains(hub2.status().dump(), "not valid JSON"), "json-source: invalid JSON reported");
    FakeNet net3;
    net3.on("https://api.example.test/", std::string(100, '[') + std::string(100, ']'));
    ConnectorHub hub3(cfg, envWith(net3, clock, dir, {{"J_URL", "https://api.example.test/v1"}}));
    call(hub3, "json.values", json::object(), &ok);
    check(!ok, "json-source: absurd nesting refused");
  }
  fs::remove_all(dir);
}

// ───────────────────────── todo and notes ─────────────────────────

static void storeTests() {
  const std::string dir = tempDir("store");
  FakeNet net;
  Clock clock;
  json cfg = {{"todo", {{"enabled", true}, {"maxItems", 3}}}, {"notes", {{"enabled", true}, {"maxBytes", 64}}}};
  ConnectorHub hub(cfg, envWith(net, clock, dir));
  bool ok;
  json r = call(hub, "todo.list", json::object(), &ok);
  check(ok && r["count"] == 0 && r["items"].is_array() && r["sample"] == false, "todo: empty list");
  r = call(hub, "todo.add", json{{"text", "Buy milk"}}, &ok);
  check(ok && r["ok"] == true && r["count"] == 1 && r["items"][0]["text"] == "Buy milk" && r["items"][0]["done"] == false && r["items"][0]["id"] == 1, "todo: add returns the list");
  check(call(hub, "todo.add", json{{"text", "  two\nlines  "}})["items"][1]["text"] == "two lines", "todo: trimmed, newline becomes a space");
  check(call(hub, "todo.add", json{{"text", ""}})["ok"] == false && call(hub, "todo.add", json{{"text", "   "}})["ok"] == false, "todo: empty text refused");
  check(call(hub, "todo.add", json{{"text", std::string(201, 'x')}})["ok"] == false, "todo: text above 200 characters refused");
  check(call(hub, "todo.add", json{{"text", "a\x01" "b"}})["ok"] == false, "todo: control character refused");
  check(call(hub, "todo.add", json{{"text", "bad \xFF utf8"}})["ok"] == false, "todo: invalid UTF-8 refused");
  check(call(hub, "todo.add", json{{"text", 5}})["ok"] == false && call(hub, "todo.add", json::object())["ok"] == false, "todo: a non-string or missing text refused");
  check(call(hub, "todo.add", json{{"text", "x"}, {"path", "/etc/passwd"}})["ok"] == false, "todo: an unknown argument refused");
  call(hub, "todo.add", json{{"text", "third"}});
  r = call(hub, "todo.add", json{{"text", "fourth"}});
  check(r["ok"] == false && contains(r["error"].get<std::string>(), "3"), "todo: the item limit is enforced");
  r = call(hub, "todo.toggle", json{{"id", 1}});
  check(r["ok"] == true && r["items"][0]["done"] == true && r["openCount"] == 2 && r["doneCount"] == 1, "todo: toggle checks an item");
  check(call(hub, "todo.toggle", json{{"id", 1}})["items"][0]["done"] == false, "todo: toggle twice unchecks");
  check(call(hub, "todo.toggle", json{{"id", 99}})["ok"] == false && call(hub, "todo.toggle", json{{"id", "1"}})["ok"] == false, "todo: unknown or mistyped id refused");
  r = call(hub, "todo.remove", json{{"id", 2}});
  check(r["ok"] == true && r["count"] == 2, "todo: remove");
  r = call(hub, "todo.add", json{{"text", "after removal"}});
  check(r["ok"] == true && r["items"][2]["id"] == 4, "todo: ids are never reused");
  call(hub, "todo.toggle", json{{"id", 1}});
  r = call(hub, "todo.clear_done", json::object());
  check(r["ok"] == true && r["count"] == 2, "todo: clear_done removes the checked items");
  {
    ConnectorHub again(cfg, envWith(net, clock, dir));
    check(call(again, "todo.list", json::object())["count"] == 2, "todo: the list persists across instances");
  }
  check(!fs::exists(fs::path(dir) / "todo.json.tmp") && !fs::exists(fs::path(dir) / ".todo.json.tmp"), "todo: no temporary file left behind");
  { std::ofstream(fs::path(dir) / "todo.json") << "{corrupt"; }
  r = call(hub, "todo.list", json::object(), &ok);
  check(ok && r["status"] == "error" && r["items"].empty(), "todo: a corrupt file is reported, not hidden");
  check(call(hub, "todo.add", json{{"text", "x"}})["ok"] == false, "todo: nothing is written over a corrupt file");
  { std::ifstream f(fs::path(dir) / "todo.json"); std::stringstream ss; ss << f.rdbuf(); check(ss.str() == "{corrupt", "todo: the corrupt file was left untouched"); }

  r = call(hub, "notes.read", json::object(), &ok);
  check(ok && r["text"] == "" && r["maxBytes"] == 64, "notes: empty at first");
  r = call(hub, "notes.write", json{{"text", "hello\nworld\t!"}});
  check(r["ok"] == true && r["text"] == "hello\nworld\t!" && r["bytes"] == 13, "notes: write keeps newlines and tabs");
  check(call(hub, "notes.read", json::object())["text"] == "hello\nworld\t!", "notes: read back");
  check(call(hub, "notes.write", json{{"text", std::string(65, 'a')}})["ok"] == false, "notes: above maxBytes refused");
  check(call(hub, "notes.write", json{{"text", std::string("a\0b", 3)}})["ok"] == false && call(hub, "notes.write", json{{"text", "a\x01" "b"}})["ok"] == false, "notes: NUL and control characters refused");
  check(call(hub, "notes.write", json{{"text", "bad \xC3"}})["ok"] == false, "notes: invalid UTF-8 refused");
  check(call(hub, "notes.write", json{{"text", "x"}, {"file", "/tmp/x"}})["ok"] == false && call(hub, "notes.write", json{{"text", 3}})["ok"] == false, "notes: unknown argument or wrong type refused");
  check(call(hub, "notes.read", json::object())["text"] == "hello\nworld\t!", "notes: refused writes leave the note alone");
  call(hub, "notes.read", json{{"x", 1}}, &ok);
  check(!ok, "notes: read takes no argument");

  ConnectorHub off(json::object(), envWith(net, clock, dir));
  call(off, "todo.add", json{{"text", "x"}}, &ok);
  check(!off.answers("todo.add") && !off.answers("notes.write") && !ok, "stores: disabled means not answered");
  fs::remove_all(dir);
}

// ───────────────────────── modules ─────────────────────────

static void moduleTests() {
  const std::string dir = tempDir("mod");
  for (const char* id : {"clock", "weather", "news", "github", "calendar-link", "todo", "notes", "json-source"}) {
    const Module* m = findModule(id);
    check(m && !m->description.empty() && m->check && m->reset && m->test, std::string("module ") + id + ": registered with check, reset and connection test");
  }
  check(moduleRegistry().size() == 12, "registry: 4 original modules + 8 connector modules");

  struct Case { const char* id; json section; std::string route; std::string body; std::map<std::string, std::string> vars; };
  const std::vector<Case> cases = {
      {"weather", {{"enabled", true}, {"city", "Testville"}, {"baseUrl", "https://om.test"}, {"geocodingBaseUrl", "https://geo.test"}}, "https://", "", {}},
      {"news", {{"enabled", true}, {"urlEnv", "NEWS_URL"}}, "https://news.example.test/", readData("feed.rss"), {{"NEWS_URL", "https://news.example.test/rss"}}},
      {"github", {{"enabled", true}, {"repos", json::array({"o/r"})}, {"baseUrl", "https://github.test"}}, "https://github.test/", readData("releases.atom"), {}},
      {"calendar-link", {{"enabled", true}, {"urlEnv", "CAL_URL"}}, "https://cal.example.test/", readData("basic.ics"), {{"CAL_URL", "https://cal.example.test/x.ics"}}},
      {"json-source", {{"enabled", true}, {"urlEnv", "J_URL"}, {"values", {{"n", "count"}}}}, "https://api.example.test/", readData("doc.json"), {{"J_URL", "https://api.example.test/j"}}},
  };
  for (const auto& c : cases) {
    const std::string id = c.id;
    const Module* m = findModule(id);
    json cfg = {{"connectors", {{id, c.section}}}};
    ModuleEnv env;
    env.configDir = dir;
    env.getenv = [vars = c.vars](const std::string& n) { auto it = vars.find(n); return it == vars.end() ? std::string() : it->second; };
    FakeNet net;
    if (id == "weather") {
      net.on("https://geo.test/v1/search", readData("geo.json"));
      net.on("https://om.test/v1/forecast", readData("forecast.json"));
    } else {
      net.on(c.route, c.body);
    }
    env.fetch = net.fn();
    ModuleResult plain = m->check(cfg, env);
    check(plain.ok && net.calls == 0, id + ": check validates the configuration without any request");
    env.testConnections = true;
    ModuleResult tested = m->check(cfg, env);
    check(tested.ok && net.calls >= 1 && contains(tested.message, "connection"), id + ": connection test succeeds against the fake service (" + tested.message + ")");
    ModuleResult direct = m->test(cfg, env);
    check(direct.ok, id + ": the module's test function succeeds");
    // Failure: the service answers 503.
    FakeNet bad;
    bad.onFn("https://", [](const HttpRequest&) { return FakeNet::httpError(503); });
    ModuleEnv envBad = env;
    envBad.fetch = bad.fn();
    ModuleResult failed = m->test(cfg, envBad);
    check(!failed.ok && !failed.repair.empty() && contains(failed.message, "503"), id + ": connection test fails on a 503, with a repair hint");
    // Failure: a page that is not what the module expects.
    FakeNet junk;
    junk.onFn("https://", [](const HttpRequest&) { return FakeNet::okBody("<html>not what you expect</html>"); });
    envBad.fetch = junk.fn();
    check(!m->test(cfg, envBad).ok, id + ": connection test fails on an unexpected page");
    // Failure: transport timeout.
    FakeNet slow;
    slow.onFn("https://", [](const HttpRequest&) { HttpResponse r; r.error = FetchError::Timeout; r.message = "timed out (host: fake.test)"; return r; });
    envBad.fetch = slow.fn();
    check(contains(m->test(cfg, envBad).message, "timed out"), id + ": a timeout is reported in the message");
    // Disabled sections are fine and silent.
    json off = {{"connectors", {{id, {{"enabled", false}}}}}};
    FakeNet quiet;
    env.fetch = quiet.fn();
    check(m->check(off, env).ok && quiet.calls == 0 && contains(m->check(off, env).message, "not enabled"), id + ": disabled module is ok and makes no request");
    // Invalid configuration.
    json broken = cfg;
    broken["connectors"][id]["refreshSeconds"] = 5;
    ModuleResult inv = m->check(broken, env);
    check(!inv.ok && contains(inv.message, "60") && !inv.repair.empty(), id + ": invalid configuration reported with a repair hint");
    // Reset only touches its own section.
    json all = {{"connectors", {{id, c.section}, {"todo", {{"enabled", true}}}}}};
    m->reset(all);
    check(all["connectors"][id]["enabled"] == false && all["connectors"]["todo"]["enabled"] == true, id + ": reset restores only its own section");
  }
  {  // missing environment variable
    ModuleEnv env;
    env.getenv = [](const std::string&) { return std::string(); };
    json cfg = {{"connectors", {{"news", {{"enabled", true}, {"urlEnv", "NEWS_URL"}}}}}};
    ModuleResult r = findModule("news")->check(cfg, env);
    check(!r.ok && contains(r.message, "NEWS_URL") && contains(r.message, "not set") && contains(r.repair, "NEWS_URL"), "news: an unset variable is reported by name with a repair hint");
  }
  {  // a private URL that is invalid
    ModuleEnv env;
    env.getenv = [](const std::string&) { return std::string("http://api.example.com/x?t=") + kSecret; };
    json cfg = {{"connectors", {{"calendar-link", {{"enabled", true}, {"urlEnv", "CAL_URL"}}}}}};
    ModuleResult r = findModule("calendar-link")->check(cfg, env);
    check(!r.ok && contains(r.message, "api.example.com") && !contains(r.message, kSecret) && !contains(r.repair, kSecret), "calendar-link: a non-https link is refused, host only in the message");
  }
  {  // todo / notes
    ModuleEnv env;
    env.configDir = dir;
    json cfg = {{"connectors", {{"todo", {{"enabled", true}}}, {"notes", {{"enabled", true}}}}}};
    env.testConnections = true;
    check(findModule("todo")->check(cfg, env).ok && findModule("notes")->check(cfg, env).ok, "todo/notes: the directory test succeeds");
    check(!fs::exists(fs::path(dir) / "todo.json") && !fs::exists(fs::path(dir) / "notes.json"), "todo/notes: the test leaves no file behind");
    { std::ofstream(fs::path(dir) / "blocker") << "x"; }
    env.configDir = (fs::path(dir) / "blocker" / "sub").string();
    ModuleResult r = findModule("todo")->test(cfg, env);
    check(!r.ok && !r.repair.empty(), "todo: an unwritable directory fails the test with a repair hint");
    env.configDir = dir;
    { std::ofstream(fs::path(dir) / "todo.json") << "{corrupt"; }
    check(!findModule("todo")->check(cfg, env).ok, "todo: a corrupt todo.json is reported by doctor");
    fs::remove(fs::path(dir) / "todo.json");
  }
  {  // clock
    ModuleEnv env;
    json cfg = json::object();
    check(findModule("clock")->check(cfg, env).ok, "clock: the real clock answers");
    env.toolCall = [](const std::string&, const json&, json&) { return false; };
    check(!findModule("clock")->check(cfg, env).ok, "clock: a failing clock.now is reported");
    json r;
    HostTools tools;
    check(tools.call("clock.now", json::object(), r) && r.contains("utcOffsetMinutes") && r.contains("weekday") && r.contains("zone"), "clock.now: reports the UTC offset, weekday and zone");
  }
  fs::remove_all(dir);
}

// ───────────────────────── registry integration ─────────────────────────

static void integrationTests() {
  const std::string dir = tempDir("integ");
  FakeNet net;
  Clock clock;
  net.on("https://news.example.test/rss", readData("feed.rss"));
  json cfg = {{"tools", {{"system", false}, {"clock", true}, {"calendar", false}}},
              {"connectors", {{"news", {{"enabled", true}, {"url", "https://news.example.test/rss"}}},
                              {"todo", {{"enabled", true}}},
                              {"weather", {{"enabled", false}}}}}};
  std::string names;
  for (const auto& t : configuredTools(cfg)) names += t.name + " ";
  check(contains(names, "news.latest") && contains(names, "todo.list") && contains(names, "clock.now") && !contains(names, "weather.now") && contains(names, "todo.add") && !contains(names, "notes.write"),
        "registry: configuredTools includes enabled reads and writes (got: " + names + ")");
  check(contains(names, "connectors.status"), "registry: connectors.status is advertised when a connector is enabled");
  check(!contains(names, "calendar.next"), "registry: no calendar tool without a file or link");

  ConnectorEnv cenv = envWith(net, clock, dir);
  auto hub = std::make_shared<ConnectorHub>(cfg["connectors"], cenv);
  openui::ToolFn fn = hubToolFn(hub);
  json r;
  check(fn("news.latest", json::object(), r) && r["count"] == 4, "hubToolFn: calls reach the hub");
  check(!fn("shell.exec", json::object(), r) && !fn("system.cpu", json::object(), r), "hubToolFn: foreign tools refused");
  std::string all = r.dump();
  json st;
  fn("connectors.status", json::object(), st);
  check(st["modules"].size() >= 2, "connectors.status: lists the enabled connectors");

  {  // calendar.next merges the local file and the link
    const std::string icsFile = (fs::path(dir) / "mine.ics").string();
    { std::ofstream f(icsFile, std::ios::binary); f << cal(ev("DTSTART:20310301T090000Z\r\nDTEND:20310301T100000Z\r\nSUMMARY:From file\r\n")); }
    FakeNet cnet;
    cnet.on("https://cal.example.test/", readData("tzid.ics"));
    json cfg2 = {{"tools", {{"system", false}, {"clock", false}, {"calendar", true}}},
                 {"calendar", {{"icsPath", icsFile}}},
                 {"connectors", {{"calendar-link", {{"enabled", true}, {"urlEnv", "CAL_URL"}}}}}};
    std::string n2;
    for (const auto& t : configuredTools(cfg2)) n2 += t.name + " ";
    check(contains(n2, "calendar.next"), "calendar.next: advertised with a file and a link");
    ConnectorEnv e2 = envWith(cnet, clock, dir, {{"CAL_URL", "https://cal.example.test/p.ics"}});
    openui::ToolFn fn2 = makeConfiguredToolFn(cfg2, {}, e2);
    json r2;
    check(fn2("calendar.next", json::object(), r2) && r2["count"] == 2 && r2["events"][0]["summary"] == "From file" && r2["events"][1]["summary"] == "Paris summer meeting" && r2["source"] == "both",
          "calendar.next: file and link events merged and sorted (source both)");
    check(!fn2("calendar.next", json{{"path", "/etc/passwd"}}, r2), "calendar.next: still refuses any argument");
    json onlyLink = {{"tools", {{"system", false}, {"clock", false}, {"calendar", false}}},
                     {"connectors", {{"calendar-link", {{"enabled", true}, {"urlEnv", "CAL_URL"}}}}}};
    std::string n3;
    for (const auto& t : configuredTools(onlyLink)) n3 += t.name + " ";
    check(contains(n3, "calendar.next"), "calendar.next: a link alone is enough");
    openui::ToolFn fn3 = makeConfiguredToolFn(onlyLink, {}, e2);
    check(fn3("calendar.next", json::object(), r2) && r2["source"] == "link" && r2["count"] == 1, "calendar.next: link only");
  }
  fs::remove_all(dir);
}

int main() {
  feedTests();
  icsTests();
  configTests();
  hubTests();
  storeTests();
  moduleTests();
  integrationTests();
  std::printf("%s connectors_test: %d checks, %d failures\n", fails ? "FAIL" : "PASS", total, fails);
  return fails ? 1 : 0;
}
