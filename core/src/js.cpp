// JavaScript-compatible value semantics required by the OpenUI Lang spec (section 3.1):
// ToNumber, IsLooselyEqual, Number::toString, localeCompare approximation.
#include <algorithm>
#include <charconv>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <regex>

#include "internal.hpp"

namespace openui {

const Value* Value::get(const std::string& key) const {
  if (!obj) return nullptr;
  for (auto it = obj->rbegin(); it != obj->rend(); ++it)
    if (it->first == key) return &it->second;
  return nullptr;
}

void Value::set(const std::string& key, Value v) {
  if (!obj) obj = std::make_shared<std::vector<std::pair<std::string, Value>>>();
  for (auto& kv : *obj)
    if (kv.first == key) { kv.second = std::move(v); return; }
  obj->emplace_back(key, std::move(v));
}

void appendUtf8(std::string& out, unsigned cp) {
  if ((cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF) cp = 0xFFFD;  // a lone surrogate becomes U+FFFD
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

// ───────────────────── Number::toString (ECMA-262 6.1.6.1.20) ─────────────────────

std::string jsNumberToString(double d) {
  if (std::isnan(d)) return "NaN";
  if (d == 0) return "0";
  if (std::isinf(d)) return d < 0 ? "-Infinity" : "Infinity";
  std::string sign;
  if (d < 0) { sign = "-"; d = -d; }
  char buf[64];
  auto res = std::to_chars(buf, buf + sizeof buf, d, std::chars_format::scientific);
  std::string sci(buf, res.ptr);  // e.g. "1.2345e+02"
  size_t epos = sci.find('e');
  std::string mant = sci.substr(0, epos);
  int e10 = std::atoi(sci.c_str() + epos + 1);
  std::string digits;
  for (char c : mant) if (c != '.') digits += c;
  while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
  int k = static_cast<int>(digits.size());
  int n = e10 + 1;  // decimal point position
  std::string out;
  if (k <= n && n <= 21) {
    out = digits + std::string(n - k, '0');
  } else if (0 < n && n <= 21) {
    out = digits.substr(0, n) + "." + digits.substr(n);
  } else if (-6 < n && n <= 0) {
    out = "0." + std::string(-n, '0') + digits;
  } else {
    int ex = n - 1;
    std::string es = (ex < 0 ? "-" : "+") + std::to_string(std::abs(ex));
    if (k == 1) out = digits + "e" + es;
    else out = digits.substr(0, 1) + "." + digits.substr(1) + "e" + es;
  }
  return sign + out;
}

// ───────────────────── StringToNumber (ECMA-262 7.1.4.1.1) ─────────────────────

static bool isJsSpaceCp(unsigned cp) {
  return cp == 0x09 || cp == 0x0A || cp == 0x0B || cp == 0x0C || cp == 0x0D || cp == 0x20 || cp == 0xA0 ||
         cp == 0x1680 || (cp >= 0x2000 && cp <= 0x200A) || cp == 0x2028 || cp == 0x2029 || cp == 0x202F ||
         cp == 0x205F || cp == 0x3000 || cp == 0xFEFF;
}

// Decodes one UTF-8 code point; an invalid byte decodes as U+FFFD of length 1.
static unsigned decodeCp(std::string_view s, size_t at, size_t& len) {
  unsigned char c = static_cast<unsigned char>(s[at]);
  if (c < 0x80) { len = 1; return c; }
  int n = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 0;
  if (n == 0 || at + static_cast<size_t>(n) > s.size()) { len = 1; return 0xFFFD; }
  unsigned cp = (n == 4) ? (c & 0x07) : (n == 3) ? (c & 0x0F) : (c & 0x1F);
  for (int k = 1; k < n; ++k) {
    unsigned char cc = static_cast<unsigned char>(s[at + static_cast<size_t>(k)]);
    if ((cc & 0xC0) != 0x80) { len = 1; return 0xFFFD; }
    cp = (cp << 6) | (cc & 0x3F);
  }
  len = static_cast<size_t>(n);
  return cp;
}

std::string_view trimJsSpace(std::string_view s) {
  size_t b = 0;
  while (b < s.size()) {
    size_t len = 1;
    if (!isJsSpaceCp(decodeCp(s, b, len))) break;
    b += len;
  }
  size_t e = s.size();
  while (e > b) {
    size_t start = e - 1;
    while (start > b && (static_cast<unsigned char>(s[start]) & 0xC0) == 0x80) --start;
    size_t len = 1;
    if (!isJsSpaceCp(decodeCp(s, start, len)) || start + len != e) break;
    e = start;
  }
  return s.substr(b, e - b);
}

bool isJsBlank(std::string_view s) { return trimJsSpace(s).empty(); }

std::string sanitizeUtf8(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  size_t i = 0;
  while (i < s.size()) {
    size_t len = 1;
    unsigned cp = decodeCp(s, i, len);
    bool valid = !(cp == 0xFFFD && static_cast<unsigned char>(s[i]) >= 0x80) &&
                 !(cp >= 0xD800 && cp <= 0xDFFF);
    if (valid && len > 1) {  // reject overlong and out-of-range sequences
      unsigned minCp = len == 2 ? 0x80 : len == 3 ? 0x800 : 0x10000;
      if (cp < minCp || cp > 0x10FFFF) valid = false;
    }
    if (valid) out.append(s.substr(i, len));
    else appendUtf8(out, 0xFFFD);
    i += len;
  }
  return out;
}

double jsStringToNumber(std::string_view sv) {
  const double NaN = std::numeric_limits<double>::quiet_NaN();
  std::string s(trimJsSpace(sv));
  if (s.empty()) return 0;
  if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X' || s[1] == 'o' || s[1] == 'O' || s[1] == 'b' || s[1] == 'B')) {
    int base = (s[1] == 'x' || s[1] == 'X') ? 16 : (s[1] == 'o' || s[1] == 'O') ? 8 : 2;
    double v = 0;
    for (size_t i = 2; i < s.size(); ++i) {
      int dgt;
      char c = s[i];
      if (c >= '0' && c <= '9') dgt = c - '0';
      else if (c >= 'a' && c <= 'f') dgt = c - 'a' + 10;
      else if (c >= 'A' && c <= 'F') dgt = c - 'A' + 10;
      else return NaN;
      if (dgt >= base) return NaN;
      v = v * base + dgt;
    }
    return v;
  }
  size_t i = 0;
  bool neg = false;
  if (s[i] == '+' || s[i] == '-') { neg = s[i] == '-'; ++i; }
  if (s.compare(i, std::string::npos, "Infinity") == 0)
    return neg ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
  size_t j = i, digitsBefore = 0, digitsAfter = 0;
  while (j < s.size() && s[j] >= '0' && s[j] <= '9') { ++j; ++digitsBefore; }
  if (j < s.size() && s[j] == '.') {
    ++j;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') { ++j; ++digitsAfter; }
  }
  if (digitsBefore + digitsAfter == 0) return NaN;
  if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
    ++j;
    if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
    size_t expDigits = 0;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') { ++j; ++expDigits; }
    if (expDigits == 0) return NaN;
  }
  if (j != s.size()) return NaN;
  return std::strtod(s.c_str(), nullptr);
}

// ───────────────────── Coercions ─────────────────────

static std::string arrayToString(const Value& v);

std::string jsToString(const Value& v) {
  switch (v.kind) {
    case Kind::Null: return "null";
    case Kind::Bool: return v.b ? "true" : "false";
    case Kind::Num: return jsNumberToString(v.n);
    case Kind::Str: return v.s;
    case Kind::Arr: return arrayToString(v);
    default: return "[object Object]";
  }
}

static std::string arrayToString(const Value& v) {
  std::string out;
  bool first = true;
  for (const auto& e : *v.arr) {
    if (!first) out += ",";
    first = false;
    if (e.kind != Kind::Null) out += jsToString(e);  // null elements join as empty
  }
  return out;
}

double toNumber(const Value& v) {
  switch (v.kind) {
    case Kind::Num: return v.n;
    case Kind::Str: {
      double d = jsStringToNumber(v.s);
      return std::isnan(d) ? 0 : d;
    }
    case Kind::Bool: return v.b ? 1 : 0;
    default: return 0;
  }
}

bool truthy(const Value& v) {
  switch (v.kind) {
    case Kind::Null: return false;
    case Kind::Bool: return v.b;
    case Kind::Num: return v.n != 0 && !std::isnan(v.n);
    case Kind::Str: return !v.s.empty();
    default: return true;
  }
}

// IsLooselyEqual with null as the only nullish value.
static double rawToNumber(const Value& v) {
  const double NaN = std::numeric_limits<double>::quiet_NaN();
  switch (v.kind) {
    case Kind::Num: return v.n;
    case Kind::Bool: return v.b ? 1 : 0;
    case Kind::Null: return 0;
    case Kind::Str: return jsStringToNumber(v.s);
    case Kind::Arr: return jsStringToNumber(arrayToString(v));
    default: return NaN;
  }
}

static bool isObjectLike(const Value& v) {
  return v.kind == Kind::Arr || v.kind == Kind::Obj || v.kind == Kind::Comp || v.kind == Kind::Action ||
         v.kind == Kind::Binding;
}

static const void* identity(const Value& v) {
  if (v.kind == Kind::Arr) return v.arr.get();
  if (v.kind == Kind::Obj || v.kind == Kind::Comp) return v.obj.get();
  if (v.kind == Kind::Action) return v.steps.get();
  return nullptr;
}

bool looseEquals(const Value& a, const Value& b) {
  if (a.kind == b.kind) {
    switch (a.kind) {
      case Kind::Null: return true;
      case Kind::Bool: return a.b == b.b;
      case Kind::Num: return a.n == b.n;
      case Kind::Str: return a.s == b.s;
      default: return identity(a) != nullptr && identity(a) == identity(b);
    }
  }
  if (a.kind == Kind::Null || b.kind == Kind::Null) return false;
  if (a.kind == Kind::Bool) return looseEquals(Value::number(a.b ? 1 : 0), b);
  if (b.kind == Kind::Bool) return looseEquals(a, Value::number(b.b ? 1 : 0));
  if (isObjectLike(a) && !isObjectLike(b)) return looseEquals(Value::str(jsToString(a)), b);
  if (isObjectLike(b) && !isObjectLike(a)) return looseEquals(a, Value::str(jsToString(b)));
  if (isObjectLike(a) && isObjectLike(b)) return false;
  // number vs string
  double x = rawToNumber(a), y = rawToNumber(b);
  return x == y;
}

// ───────────────────── localeCompare approximation ─────────────────────
// Approximates ICU root collation for common Latin text: primary = base letters
// (accent- and case-insensitive; punctuation < digits < letters), secondary = accents,
// tertiary = lowercase before uppercase. Documented limitation: not full UCA/ICU.

namespace {
struct CollKey {
  std::vector<int> primary;
  std::vector<int> secondary;
  std::vector<int> tertiary;
};

unsigned nextCp(std::string_view s, size_t& i) {
  unsigned char c = s[i];
  if (c < 0x80) { ++i; return c; }
  int len = (c >= 0xF0) ? 4 : (c >= 0xE0) ? 3 : (c >= 0xC0) ? 2 : 1;
  unsigned cp = (len == 4) ? (c & 0x07) : (len == 3) ? (c & 0x0F) : (len == 2) ? (c & 0x1F) : c;
  for (int k = 1; k < len && i + k < s.size(); ++k) cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
  i += len;
  return cp;
}

// Fold Latin-1 / Latin Extended-A letters with diacritics to (base letter, accent id).
std::pair<unsigned, int> foldAccent(unsigned cp) {
  struct M { unsigned lo, hi; const char* base; };
  static const M table[] = {
      {0xC0, 0xC5, "AAAAAA"}, {0xC7, 0xC7, "C"}, {0xC8, 0xCB, "EEEE"}, {0xCC, 0xCF, "IIII"}, {0xD1, 0xD1, "N"},
      {0xD2, 0xD6, "OOOOO"}, {0xD9, 0xDC, "UUUU"}, {0xDD, 0xDD, "Y"}, {0xE0, 0xE5, "aaaaaa"}, {0xE7, 0xE7, "c"},
      {0xE8, 0xEB, "eeee"}, {0xEC, 0xEF, "iiii"}, {0xF1, 0xF1, "n"}, {0xF2, 0xF6, "ooooo"}, {0xF9, 0xFC, "uuuu"},
      {0xFD, 0xFD, "y"}, {0xFF, 0xFF, "y"}};
  for (const auto& m : table)
    if (cp >= m.lo && cp <= m.hi) return {static_cast<unsigned>(m.base[cp - m.lo]), static_cast<int>(cp - m.lo + 1)};
  return {cp, 0};
}

CollKey makeKey(std::string_view s) {
  CollKey k;
  size_t i = 0;
  while (i < s.size()) {
    unsigned cp = nextCp(s, i);
    auto [base, accent] = foldAccent(cp);
    bool upper = base >= 'A' && base <= 'Z';
    unsigned lower = upper ? base + 32 : base;
    int cls;  // 0 whitespace/punct, 1 digit, 2 letter, 3 other symbols/non-latin
    if (lower >= 'a' && lower <= 'z') cls = 2;
    else if (lower >= '0' && lower <= '9') cls = 1;
    else if (lower < 0x80) cls = 0;
    else cls = 3;
    k.primary.push_back(cls * 0x200000 + static_cast<int>(lower));
    k.secondary.push_back(accent);
    k.tertiary.push_back(upper ? 1 : 0);
  }
  return k;
}
}  // namespace

int localeCompare(std::string_view a, std::string_view b) {
  CollKey x = makeKey(a), y = makeKey(b);
  if (x.primary != y.primary) return x.primary < y.primary ? -1 : 1;
  if (x.secondary != y.secondary) return x.secondary < y.secondary ? -1 : 1;
  if (x.tertiary != y.tertiary) return x.tertiary < y.tertiary ? -1 : 1;
  return 0;
}

// ═════════════════════════ Validation rules (5.4) ═════════════════════════

namespace {

bool isEmptyField(const json& v) {
  if (v.is_null()) return true;
  if (v.is_string()) return v.get_ref<const std::string&>().empty();
  if (v.is_array() || v.is_object()) return v.empty();
  return false;
}

// String(value) for the scalar values a field can hold.
std::string fieldText(const json& v) {
  if (v.is_string()) return v.get<std::string>();
  if (v.is_number()) return jsNumberToString(v.get<double>());
  if (v.is_boolean()) return v.get<bool>() ? "true" : "false";
  return v.is_null() ? "" : v.dump();
}

// Length as ECMAScript counts it: UTF-16 code units for text, elements for a list.
double fieldLength(const json& v) {
  if (v.is_array()) return static_cast<double>(v.size());
  std::string t = fieldText(v);
  size_t n = 0;
  for (size_t i = 0; i < t.size(); ++i) {
    unsigned char c = static_cast<unsigned char>(t[i]);
    if ((c & 0xC0) == 0x80) continue;  // continuation byte
    n += c >= 0xF0 ? 2 : 1;            // astral characters take a surrogate pair
  }
  return static_cast<double>(n);
}

bool isBlank(const std::string& t) { return isJsBlank(t); }

// `parseFloat(text)` is not NaN: after leading white space, a sign, then Infinity or a decimal prefix.
bool parseFloatIsNumber(const std::string& t) {
  size_t i = 0;
  while (i < t.size()) {
    std::string_view tail(t.data() + i, t.size() - i);
    std::string_view tr = trimJsSpace(tail);
    if (tr.data() == tail.data()) break;
    i += static_cast<size_t>(tr.data() - tail.data());
  }
  if (i < t.size() && (t[i] == '+' || t[i] == '-')) ++i;
  if (t.compare(i, 8, "Infinity") == 0) return true;
  size_t digits = 0;
  while (i < t.size() && t[i] >= '0' && t[i] <= '9') { ++i; ++digits; }
  if (i < t.size() && t[i] == '.') {
    ++i;
    while (i < t.size() && t[i] >= '0' && t[i] <= '9') { ++i; ++digits; }
  }
  return digits > 0;
}

bool ruleOn(const json& rules, const char* key) {
  auto it = rules.find(key);
  return it != rules.end() && !it->is_null() && !(it->is_boolean() && !it->get<bool>());
}

}  // namespace

Validation validateField(const json& rules, const json& value) {
  Validation out;
  auto fail = [&](const char* rule) {
    out.valid = false;
    out.failedRule = rule;
    return out;
  };
  if (!rules.is_object()) return out;
  const bool empty = isEmptyField(value);

  if (ruleOn(rules, "required") && empty) return fail("required");
  if (empty) return out;  // every other rule skips empty values

  const std::string text = fieldText(value);
  if (ruleOn(rules, "email")) {
    static const std::regex re(R"(^[^\s@]+@[^\s@]+\.[^\s@]+$)");
    if (!std::regex_search(text, re)) return fail("email");
  }
  if (ruleOn(rules, "url")) {
    // An absolute URL: a scheme, "//", then a non-empty host.
    static const std::regex re(R"(^[A-Za-z][A-Za-z0-9+.\-]*://[^\s/?#]+([/?#].*)?$)");
    if (!std::regex_search(text, re)) return fail("url");
  }
  if (ruleOn(rules, "numeric")) {
    bool ok = value.is_number() ? !std::isnan(value.get<double>())
              : value.is_string() ? (!isBlank(text) && parseFloatIsNumber(text))
                                  : false;
    if (!ok) return fail("numeric");
  }
  if (rules.contains("minLength") && rules["minLength"].is_number() && fieldLength(value) < rules["minLength"].get<double>())
    return fail("minLength");
  if (rules.contains("maxLength") && rules["maxLength"].is_number() && fieldLength(value) > rules["maxLength"].get<double>())
    return fail("maxLength");
  for (const char* key : {"min", "max"}) {
    if (!rules.contains(key) || !rules[key].is_number()) continue;
    double bound = rules[key].get<double>(), x = std::numeric_limits<double>::quiet_NaN();
    if (value.is_number()) x = value.get<double>();
    else if (value.is_string() && !isBlank(text)) x = jsStringToNumber(text);
    // A value that is not a number cannot satisfy a numeric bound.
    bool ok = !std::isnan(x) && (key[1] == 'i' ? x >= bound : x <= bound);
    if (!ok) return fail(key);
  }
  if (rules.contains("pattern") && rules["pattern"].is_string()) {
    try {
      std::regex re(rules["pattern"].get<std::string>(), std::regex::ECMAScript);
      if (!std::regex_search(text, re)) return fail("pattern");
    } catch (const std::regex_error&) {
      // A pattern the engine cannot compile constrains nothing.
    }
  }
  return out;
}

}  // namespace openui
