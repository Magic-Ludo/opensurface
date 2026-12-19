// RSS 2.0 / RSS 1.0 (RDF) / Atom reader for the news and GitHub connectors.
//
// A small bounded XML reader, not a general one: no DTD, no external entity and no entity
// expansion beyond the five predefined ones and numeric references (so no "billion laughs");
// nesting, node count and text sizes are capped. Titles and summaries come out as plain text
// (markup removed), links only when they are http(s) (never javascript:, data: ...).
#pragma once
#include <string>
#include <vector>

namespace opensurface::host {

struct FeedItem {
  std::string title;
  std::string link;       // http(s) only, else empty
  std::string published;  // ISO 8601 UTC "YYYY-MM-DDTHH:MM:SSZ", empty when unreadable
  long long publishedUnix = 0;
  std::string summary;    // plain text, truncated
  std::string author;
};

struct Feed {
  std::string title;
  std::string kind;  // "rss" or "atom"
  std::vector<FeedItem> items;
};

struct FeedLimits {
  size_t maxItems = 50;
  size_t maxTitleChars = 160;
  size_t maxSummaryChars = 200;
};

// False with an English `error` (no content echoed) when `xml` is not a readable feed.
bool parseFeed(const std::string& xml, const FeedLimits& limits, Feed& out, std::string& error);

// RFC 822/2822 ("Tue, 03 Dec 2030 10:30:00 GMT", "+0200", US zone names) and ISO 8601
// ("2030-12-03T10:30:00+01:00", fractions allowed, or a bare date). Independent of the host time zone.
bool parseFeedDate(const std::string& text, long long& unixSeconds);
std::string formatIsoUtc(long long unixSeconds);

// At most `maxChars` UTF-8 characters; "…" is appended when something was cut.
std::string truncateUtf8(const std::string& s, size_t maxChars);
// Markup removed, entities decoded, whitespace collapsed.
std::string htmlToText(const std::string& html);

}  // namespace opensurface::host
