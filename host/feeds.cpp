#include "feeds.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "civil.hpp"

namespace opensurface::host {

// ───────────────────────── civil time (no libc time zone involved) ─────────────────────────

namespace {

using civil::daysFromCivil;
using civil::civilFromDays;
using civil::daysInMonth;

bool validDateTime(int y, int mo, int d, int h, int mi, int s) {
  return y >= 1970 && y <= 9999 && mo >= 1 && mo <= 12 && d >= 1 && d <= daysInMonth(y, mo) && h >= 0 && h < 24 &&
         mi >= 0 && mi < 60 && s >= 0 && s <= 60;
}

long long toUnix(int y, int mo, int d, int h, int mi, int s, int offsetSec) {
  return daysFromCivil(y, static_cast<unsigned>(mo), static_cast<unsigned>(d)) * 86400 + h * 3600 + mi * 60 + s - offsetSec;
}

bool readInt(const std::string& s, size_t& i, size_t minDigits, size_t maxDigits, int& out) {
  size_t start = i;
  int v = 0;
  while (i < s.size() && i - start < maxDigits && std::isdigit(static_cast<unsigned char>(s[i]))) v = v * 10 + (s[i++] - '0');
  if (i - start < minDigits) return false;
  out = v;
  return true;
}

std::string lowerStr(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string trimWs(const std::string& s) {
  size_t b = 0, e = s.size();
  while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

}  // namespace

std::string formatIsoUtc(long long t) {
  long long days = t / 86400;
  long long rem = t % 86400;
  if (rem < 0) {
    rem += 86400;
    --days;
  }
  int y;
  unsigned m, d;
  civilFromDays(days, y, m, d);
  char buf[40];
  std::snprintf(buf, sizeof buf, "%04d-%02u-%02uT%02d:%02d:%02dZ", y, m, d, static_cast<int>(rem / 3600),
                static_cast<int>(rem % 3600 / 60), static_cast<int>(rem % 60));
  return buf;
}

bool parseFeedDate(const std::string& textIn, long long& out) {
  const std::string text = trimWs(textIn);
  if (text.size() < 8 || text.size() > 64) return false;
  size_t i = 0;
  int y = 0, mo = 0, d = 0, h = 0, mi = 0, s = 0, off = 0;
  if (std::isdigit(static_cast<unsigned char>(text[0]))) {
    // ISO 8601 first (YYYY-MM-DD...), else RFC 822 without a weekday ("03 Dec 2030 ...").
    if (text.size() >= 10 && text[4] == '-') {
      if (!readInt(text, i, 4, 4, y) || text[i++] != '-' || !readInt(text, i, 2, 2, mo) || text[i++] != '-' ||
          !readInt(text, i, 2, 2, d))
        return false;
      if (i < text.size() && (text[i] == 'T' || text[i] == 't' || text[i] == ' ')) {
        ++i;
        if (!readInt(text, i, 2, 2, h) || i >= text.size() || text[i++] != ':' || !readInt(text, i, 2, 2, mi)) return false;
        if (i < text.size() && text[i] == ':') {
          ++i;
          if (!readInt(text, i, 2, 2, s)) return false;
          if (i < text.size() && (text[i] == '.' || text[i] == ',')) {
            ++i;
            while (i < text.size() && std::isdigit(static_cast<unsigned char>(text[i]))) ++i;
          }
        }
        if (i < text.size() && (text[i] == 'Z' || text[i] == 'z')) {
          ++i;
        } else if (i < text.size() && (text[i] == '+' || text[i] == '-')) {
          const int sign = text[i++] == '-' ? -1 : 1;
          int oh = 0, om = 0;
          if (!readInt(text, i, 2, 2, oh)) return false;
          if (i < text.size() && text[i] == ':') ++i;
          if (i < text.size() && !readInt(text, i, 2, 2, om)) return false;
          if (oh > 23 || om > 59) return false;
          off = sign * (oh * 3600 + om * 60);
        }
      }
      if (i != text.size() || !validDateTime(y, mo, d, h, mi, s)) return false;
      out = toUnix(y, mo, d, h, mi, s, off);
      return true;
    }
  } else {
    // "Tue, " weekday prefix.
    const size_t comma = text.find(',');
    if (comma == std::string::npos || comma > 9) return false;
    i = comma + 1;
  }
  // RFC 822: DD Mon YYYY HH:MM[:SS] [zone]
  while (i < text.size() && text[i] == ' ') ++i;
  if (!readInt(text, i, 1, 2, d)) return false;
  while (i < text.size() && text[i] == ' ') ++i;
  static const char* kMonths[] = {"jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec"};
  if (i + 3 > text.size()) return false;
  const std::string mon = lowerStr(text.substr(i, 3));
  mo = 0;
  for (int k = 0; k < 12; ++k)
    if (mon == kMonths[k]) mo = k + 1;
  if (!mo) return false;
  i += 3;
  while (i < text.size() && std::isalpha(static_cast<unsigned char>(text[i]))) ++i;  // full month names
  while (i < text.size() && text[i] == ' ') ++i;
  const size_t ys = i;
  if (!readInt(text, i, 2, 4, y)) return false;
  if (i - ys <= 2) y += y >= 50 ? 1900 : 2000;
  while (i < text.size() && text[i] == ' ') ++i;
  if (!readInt(text, i, 1, 2, h) || i >= text.size() || text[i++] != ':' || !readInt(text, i, 2, 2, mi)) return false;
  if (i < text.size() && text[i] == ':') {
    ++i;
    if (!readInt(text, i, 2, 2, s)) return false;
  }
  while (i < text.size() && text[i] == ' ') ++i;
  if (i < text.size()) {
    if (text[i] == '+' || text[i] == '-') {
      const int sign = text[i++] == '-' ? -1 : 1;
      int hhmm = 0;
      if (!readInt(text, i, 4, 4, hhmm) || i != text.size()) return false;
      if (hhmm / 100 > 23 || hhmm % 100 > 59) return false;
      off = sign * ((hhmm / 100) * 3600 + (hhmm % 100) * 60);
    } else {
      const std::string zone = lowerStr(text.substr(i));
      struct Z { const char* n; int h; };
      static const Z zones[] = {{"gmt", 0}, {"ut", 0}, {"utc", 0}, {"z", 0}, {"est", -5}, {"edt", -4}, {"cst", -6},
                                {"cdt", -5}, {"mst", -7}, {"mdt", -6}, {"pst", -8}, {"pdt", -7}};
      bool found = false;
      for (const auto& z : zones)
        if (zone == z.n) {
          off = z.h * 3600;
          found = true;
        }
      if (!found) return false;
    }
  }
  if (!validDateTime(y, mo, d, h, mi, s)) return false;
  out = toUnix(y, mo, d, h, mi, s, off);
  return true;
}

// ───────────────────────── text helpers ─────────────────────────

namespace {

void appendUtf8(std::string& out, unsigned long cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
  if (cp < 0x80) out += static_cast<char>(cp);
  else if (cp < 0x800) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp < 0x10000) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

// Decodes the entity starting at s[i] == '&'. Appends the result and returns the index after it;
// returns i unchanged when it is not a known entity (then '&' stays literal).
size_t decodeEntity(const std::string& s, size_t i, std::string& out, bool html) {
  const size_t semi = s.find(';', i + 1);
  if (semi == std::string::npos || semi - i > 10) return i;
  const std::string name = s.substr(i + 1, semi - i - 1);
  if (name.empty()) return i;
  if (name[0] == '#') {
    unsigned long cp = 0;
    if (name.size() > 1 && (name[1] == 'x' || name[1] == 'X')) {
      if (name.size() < 3 || name.size() > 8 || name.find_first_not_of("0123456789abcdefABCDEF", 2) != std::string::npos) return i;
      cp = std::strtoul(name.c_str() + 2, nullptr, 16);
    } else {
      if (name.size() < 2 || name.size() > 8 || name.find_first_not_of("0123456789", 1) != std::string::npos) return i;
      cp = std::strtoul(name.c_str() + 1, nullptr, 10);
    }
    appendUtf8(out, cp);
    return semi + 1;
  }
  if (name == "lt") out += '<';
  else if (name == "gt") out += '>';
  else if (name == "amp") out += '&';
  else if (name == "quot") out += '"';
  else if (name == "apos") out += '\'';
  else if (html) {
    if (name == "nbsp") out += ' ';
    else if (name == "ndash") out += "\xE2\x80\x93";
    else if (name == "mdash") out += "\xE2\x80\x94";
    else if (name == "hellip") out += "\xE2\x80\xA6";
    else if (name == "rsquo" || name == "lsquo") out += '\'';
    else if (name == "rdquo" || name == "ldquo") out += '"';
    else if (name == "copy") out += "\xC2\xA9";
    else return i;
  } else return i;
  return semi + 1;
}

std::string decodeXmlText(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    if (s[i] == '&') {
      const size_t next = decodeEntity(s, i, out, false);
      if (next != i) {
        i = next;
        continue;
      }
    }
    out += s[i++];
  }
  return out;
}

// Collapses whitespace (including U+00A0), drops control characters, trims.
std::string collapse(const std::string& s) {
  std::string out;
  bool space = false;
  for (size_t i = 0; i < s.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    const bool nbsp = c == 0xC2 && i + 1 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0xA0;
    if (nbsp) ++i;
    if (nbsp || c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v') {
      space = true;
      continue;
    }
    if (c < 0x20 || c == 0x7f) continue;
    if (space && !out.empty()) out += ' ';
    space = false;
    out += static_cast<char>(c);
  }
  return out;
}

}  // namespace

std::string truncateUtf8(const std::string& s, size_t maxChars) {
  size_t chars = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    if ((static_cast<unsigned char>(s[i]) & 0xC0) != 0x80) {
      if (chars == maxChars) return s.substr(0, i) + "\xE2\x80\xA6";
      ++chars;
    }
  }
  return s;
}

std::string htmlToText(const std::string& html) {
  static const char* kBlock[] = {"br", "p", "div", "li", "ul", "ol", "tr", "td", "th", "table", "h1", "h2", "h3",
                                 "h4", "h5", "h6", "blockquote", "pre", "hr", "section", "article"};
  std::string out;
  size_t i = 0;
  while (i < html.size()) {
    const char c = html[i];
    if (c == '<' && i + 1 < html.size() &&
        (std::isalpha(static_cast<unsigned char>(html[i + 1])) || html[i + 1] == '/' || html[i + 1] == '!' || html[i + 1] == '?')) {
      if (html.compare(i, 4, "<!--") == 0) {
        const size_t close = html.find("-->", i + 4);
        i = close == std::string::npos ? html.size() : close + 3;
        continue;
      }
      const size_t end = html.find('>', i);
      if (end == std::string::npos) break;  // unterminated tag: drop the rest
      size_t n = i + 1;
      const bool closing = html[n] == '/';
      if (closing) ++n;
      std::string name;
      while (n < end && std::isalnum(static_cast<unsigned char>(html[n]))) name += static_cast<char>(std::tolower(static_cast<unsigned char>(html[n++])));
      if ((name == "script" || name == "style") && !closing) {
        const std::string closeTag = "</" + name;
        size_t at = end;
        bool found = false;
        while ((at = html.find("</", at)) != std::string::npos) {
          if (lowerStr(html.substr(at, closeTag.size())) == closeTag) {
            found = true;
            break;
          }
          at += 2;
        }
        const size_t close = found ? html.find('>', at) : std::string::npos;
        i = close == std::string::npos ? html.size() : close + 1;
        out += ' ';
        continue;
      }
      if (std::find_if(std::begin(kBlock), std::end(kBlock), [&](const char* b) { return name == b; }) != std::end(kBlock)) out += ' ';
      i = end + 1;
      continue;
    }
    if (c == '&') {
      const size_t next = decodeEntity(html, i, out, true);
      if (next != i) {
        i = next;
        continue;
      }
    }
    out += c;
    ++i;
  }
  return collapse(out);
}

// ───────────────────────── XML ─────────────────────────

namespace {

struct Node {
  std::string name;    // local name, lower case ("dc:creator" -> "creator")
  std::string prefix;  // lower case, may be empty
  std::vector<std::pair<std::string, std::string>> attrs;  // lower-case names, decoded values
  std::string text;    // own text, entities decoded (CDATA verbatim)
  bool hadCdata = false;
  int parent = -1;
  std::vector<int> kids;
};

constexpr size_t kMaxNodes = 60000;
constexpr int kMaxDepth = 64;

struct Doc {
  std::vector<Node> nodes;
  std::string error;
};

bool isNameChar(char c) { return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == ':'; }

bool parseXml(const std::string& xml, Doc& doc) {
  size_t i = 0;
  if (xml.compare(0, 3, "\xEF\xBB\xBF") == 0) i = 3;
  int cur = -1;
  int depth = 0;
  bool haveRoot = false;
  auto addNode = [&](Node n) -> int {
    n.parent = cur;
    doc.nodes.push_back(std::move(n));
    const int idx = static_cast<int>(doc.nodes.size()) - 1;
    if (cur >= 0) doc.nodes[static_cast<size_t>(cur)].kids.push_back(idx);
    return idx;
  };
  while (i < xml.size()) {
    if (xml[i] != '<') {
      const size_t next = xml.find('<', i);
      const size_t end = next == std::string::npos ? xml.size() : next;
      if (cur >= 0 && doc.nodes[static_cast<size_t>(cur)].text.size() < (1u << 20))
        doc.nodes[static_cast<size_t>(cur)].text += decodeXmlText(xml.substr(i, end - i));
      i = end;
      continue;
    }
    if (xml.compare(i, 4, "<!--") == 0) {
      const size_t e = xml.find("-->", i + 4);
      if (e == std::string::npos) break;
      i = e + 3;
    } else if (xml.compare(i, 9, "<![CDATA[") == 0) {
      const size_t e = xml.find("]]>", i + 9);
      const size_t stop = e == std::string::npos ? xml.size() : e;
      if (cur >= 0) {
        doc.nodes[static_cast<size_t>(cur)].text += xml.substr(i + 9, stop - i - 9);
        doc.nodes[static_cast<size_t>(cur)].hadCdata = true;
      }
      i = e == std::string::npos ? xml.size() : e + 3;
    } else if (xml.compare(i, 2, "<?") == 0) {
      const size_t e = xml.find("?>", i + 2);
      if (e == std::string::npos) break;
      i = e + 2;
    } else if (xml.compare(i, 2, "<!") == 0) {
      // DOCTYPE and friends: skipped whole, declarations inside are never interpreted.
      int bracket = 0;
      char quote = 0;
      size_t j = i + 2;
      for (; j < xml.size(); ++j) {
        const char c = xml[j];
        if (quote) {
          if (c == quote) quote = 0;
        } else if (c == '"' || c == '\'') quote = c;
        else if (c == '[') ++bracket;
        else if (c == ']') --bracket;
        else if (c == '>' && bracket <= 0) break;
      }
      i = j < xml.size() ? j + 1 : xml.size();
    } else if (xml.compare(i, 2, "</") == 0) {
      const size_t e = xml.find('>', i);
      if (e == std::string::npos) break;
      std::string name = lowerStr(trimWs(xml.substr(i + 2, e - i - 2)));
      const size_t colon = name.rfind(':');
      if (colon != std::string::npos) name = name.substr(colon + 1);
      // Close the nearest open element of that name; a stray end tag is ignored.
      for (int p = cur; p >= 0; p = doc.nodes[static_cast<size_t>(p)].parent) {
        if (doc.nodes[static_cast<size_t>(p)].name == name) {
          while (cur != p) {
            cur = doc.nodes[static_cast<size_t>(cur)].parent;
            --depth;
          }
          cur = doc.nodes[static_cast<size_t>(cur)].parent;
          --depth;
          break;
        }
      }
      i = e + 1;
    } else {
      // Start tag.
      size_t j = i + 1;
      std::string full;
      while (j < xml.size() && isNameChar(xml[j])) full += xml[j++];
      if (full.empty()) {
        ++i;  // a stray '<' in the text
        continue;
      }
      Node n;
      full = lowerStr(full);
      const size_t colon = full.rfind(':');
      n.name = colon == std::string::npos ? full : full.substr(colon + 1);
      n.prefix = colon == std::string::npos ? "" : full.substr(0, colon);
      bool selfClose = false;
      for (;;) {
        while (j < xml.size() && std::isspace(static_cast<unsigned char>(xml[j]))) ++j;
        if (j >= xml.size()) break;
        if (xml[j] == '>') {
          ++j;
          break;
        }
        if (xml[j] == '/') {
          selfClose = true;
          ++j;
          continue;
        }
        std::string an;
        while (j < xml.size() && isNameChar(xml[j])) an += xml[j++];
        if (an.empty()) {
          ++j;
          continue;
        }
        while (j < xml.size() && std::isspace(static_cast<unsigned char>(xml[j]))) ++j;
        std::string av;
        if (j < xml.size() && xml[j] == '=') {
          ++j;
          while (j < xml.size() && std::isspace(static_cast<unsigned char>(xml[j]))) ++j;
          if (j < xml.size() && (xml[j] == '"' || xml[j] == '\'')) {
            const char q = xml[j++];
            const size_t e = xml.find(q, j);
            const size_t stop = e == std::string::npos ? xml.size() : e;
            av = decodeXmlText(xml.substr(j, std::min<size_t>(stop - j, 4096)));
            j = e == std::string::npos ? xml.size() : e + 1;
          }
        }
        if (n.attrs.size() < 16) n.attrs.emplace_back(lowerStr(an), av);
      }
      if (doc.nodes.size() >= kMaxNodes) {
        doc.error = "feed has too many elements";
        return false;
      }
      if (depth >= kMaxDepth) {
        doc.error = "feed is nested too deeply";
        return false;
      }
      if (cur < 0 && haveRoot) break;  // a second root: ignore the rest
      haveRoot = true;
      const int idx = addNode(std::move(n));
      if (!selfClose) {
        cur = idx;
        ++depth;
      }
      i = j;
    }
  }
  return true;
}

const std::string* attr(const Node& n, const char* name) {
  for (const auto& a : n.attrs)
    if (a.first == name) return &a.second;
  return nullptr;
}

// All descendant text (for xhtml content), own text first.
void collectText(const Doc& d, int idx, std::string& out, int guard = 0) {
  if (guard > kMaxDepth || out.size() > (1u << 20)) return;
  const Node& n = d.nodes[static_cast<size_t>(idx)];
  out += n.text;
  for (int k : n.kids) {
    out += ' ';
    collectText(d, k, out, guard + 1);
  }
}

int childNamed(const Doc& d, int idx, const char* name) {
  for (int k : d.nodes[static_cast<size_t>(idx)].kids)
    if (d.nodes[static_cast<size_t>(k)].name == name) return k;
  return -1;
}

bool httpLink(const std::string& s) {
  if (s.size() > 2048) return false;
  if (s.compare(0, 7, "http://") != 0 && s.compare(0, 8, "https://") != 0) return false;
  return std::none_of(s.begin(), s.end(), [](unsigned char c) { return c <= 0x20 || c == 0x7f; });
}

// Text of an element as plain text. `forceHtml`: the content may carry markup (strip it).
std::string plainText(const Doc& d, int idx, bool forceHtml, size_t maxChars) {
  const Node& n = d.nodes[static_cast<size_t>(idx)];
  std::string raw;
  const std::string* type = attr(n, "type");
  const bool xhtml = type && *type == "xhtml";
  if (xhtml) collectText(d, idx, raw);
  else raw = n.text;
  const bool typeText = type && *type == "text";
  const bool html = !typeText && (forceHtml || n.hadCdata || xhtml || (type && *type == "html"));
  const std::string t = html ? htmlToText(raw) : collapse(raw);
  return truncateUtf8(t, maxChars);
}

}  // namespace

bool parseFeed(const std::string& xml, const FeedLimits& limits, Feed& out, std::string& error) {
  out = Feed{};
  error.clear();
  Doc doc;
  if (xml.find_first_not_of(" \t\r\n") == std::string::npos) {
    error = "empty answer";
    return false;
  }
  if (!parseXml(xml, doc)) {
    error = doc.error;
    return false;
  }
  if (doc.nodes.empty()) {
    error = "not an RSS or Atom feed";
    return false;
  }
  const Node& root = doc.nodes[0];
  const bool atom = root.name == "feed";
  const bool rss = root.name == "rss" || root.name == "rdf";
  if (!atom && !rss) {
    error = "not an RSS or Atom feed";
    return false;
  }
  out.kind = atom ? "atom" : "rss";
  int holder = 0;  // the element carrying the feed title
  if (rss) {
    const int ch = childNamed(doc, 0, "channel");
    if (ch >= 0) holder = ch;
  }
  if (const int t = childNamed(doc, holder, "title"); t >= 0) out.title = plainText(doc, t, false, limits.maxTitleChars);

  const char* itemName = atom ? "entry" : "item";
  for (size_t idx = 0; idx < doc.nodes.size() && out.items.size() < limits.maxItems; ++idx) {
    const Node& n = doc.nodes[idx];
    if (n.name != itemName) continue;
    const int me = static_cast<int>(idx);
    FeedItem item;
    if (const int t = childNamed(doc, me, "title"); t >= 0) item.title = plainText(doc, t, false, limits.maxTitleChars);
    // Link.
    if (atom) {
      std::string best;
      bool bestIsAlternate = false;
      for (int k : n.kids) {
        const Node& l = doc.nodes[static_cast<size_t>(k)];
        if (l.name != "link") continue;
        const std::string* href = attr(l, "href");
        const std::string* rel = attr(l, "rel");
        if (!href || !httpLink(*href)) continue;
        const bool alternate = rel && *rel == "alternate";
        if ((!rel || alternate) && (best.empty() || (alternate && !bestIsAlternate))) {
          best = *href;
          bestIsAlternate = alternate;
        }
      }
      item.link = best;
    } else {
      if (const int l = childNamed(doc, me, "link"); l >= 0) {
        const std::string t = trimWs(doc.nodes[static_cast<size_t>(l)].text);
        if (httpLink(t)) item.link = t;
      }
      if (item.link.empty()) {
        if (const int g = childNamed(doc, me, "guid"); g >= 0) {
          const std::string t = trimWs(doc.nodes[static_cast<size_t>(g)].text);
          if (httpLink(t)) item.link = t;
        }
      }
    }
    // Date: the first readable one.
    for (const char* dn : {"published", "updated", "pubdate", "date"}) {
      const int dd = childNamed(doc, me, dn);
      if (dd < 0) continue;
      long long u = 0;
      if (parseFeedDate(doc.nodes[static_cast<size_t>(dd)].text, u)) {
        item.publishedUnix = u;
        item.published = formatIsoUtc(u);
        break;
      }
    }
    // Summary: the first non-empty one.
    for (const char* sn : {"summary", "description", "encoded", "content"}) {
      const int s = childNamed(doc, me, sn);
      if (s < 0) continue;
      const std::string text = plainText(doc, s, !atom, limits.maxSummaryChars);
      if (!text.empty()) {
        item.summary = text;
        break;
      }
    }
    // Author.
    if (atom) {
      if (const int a = childNamed(doc, me, "author"); a >= 0)
        if (const int nm = childNamed(doc, a, "name"); nm >= 0) item.author = plainText(doc, nm, false, 80);
    } else if (const int a = childNamed(doc, me, "author"); a >= 0) {
      item.author = plainText(doc, a, false, 80);
    } else if (const int c = childNamed(doc, me, "creator"); c >= 0) {
      item.author = plainText(doc, c, false, 80);
    }
    out.items.push_back(std::move(item));
  }
  return true;
}

}  // namespace opensurface::host
