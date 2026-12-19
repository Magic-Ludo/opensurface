// Source preparation, lexer, statement splitter and expression parser (language.md sections 1 and 4).
#include <algorithm>
#include <cstdlib>
#include <regex>

#include "internal.hpp"

namespace openui {

// ═════════════════════════ Source preparation (1.2) ═════════════════════════

namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r'; }

std::string trimCopy(std::string_view s) {
  size_t b = 0, e = s.size();
  while (b < e && (isSpace(s[b]) || s[b] == '\n')) ++b;
  while (e > b && (isSpace(s[e - 1]) || s[e - 1] == '\n')) --e;
  return std::string(s.substr(b, e - b));
}

bool isIdStart(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
bool isIdChar(char c) { return isIdStart(c) || (c >= '0' && c <= '9'); }

// A line that starts a statement: `name =` / `$name =` (not `==`).
bool startsStatement(std::string_view line) {
  size_t i = 0;
  while (i < line.size() && isSpace(line[i])) ++i;
  if (i < line.size() && line[i] == '$') ++i;
  if (i >= line.size() || !isIdStart(line[i])) return false;
  while (i < line.size() && isIdChar(line[i])) ++i;
  while (i < line.size() && isSpace(line[i])) ++i;
  return i < line.size() && line[i] == '=' && !(i + 1 < line.size() && line[i + 1] == '=');
}

bool isCommentLine(std::string_view line) {
  size_t i = 0;
  while (i < line.size() && isSpace(line[i])) ++i;
  return i < line.size() && (line[i] == '#' || (line[i] == '/' && i + 1 < line.size() && line[i + 1] == '/'));
}

// Updates the double-quoted-string state across a line (comments do not open strings).
bool scanStringState(std::string_view line, bool inStr) {
  for (size_t i = 0; i < line.size(); ++i) {
    char c = line[i];
    if (inStr) {
      if (c == '\\') ++i;
      else if (c == '"') inStr = false;
    } else {
      if (c == '"') inStr = true;
      else if (c == '#' || (c == '/' && i + 1 < line.size() && line[i + 1] == '/')) break;
    }
  }
  return inStr;
}

struct Block {
  std::string tag;
  std::vector<std::string> lines;
};

std::string stripComments(std::string_view src) {
  std::string out;
  out.reserve(src.size());
  char quote = 0;
  for (size_t i = 0; i < src.size(); ++i) {
    char c = src[i];
    if (quote) {
      out += c;
      if (c == '\\' && i + 1 < src.size()) { out += src[++i]; }
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') { quote = c; out += c; continue; }
    if (c == '#' || (c == '/' && i + 1 < src.size() && src[i + 1] == '/')) {
      while (i < src.size() && src[i] != '\n') ++i;
      if (i < src.size()) out += '\n';
      continue;
    }
    out += c;
  }
  return out;
}

struct MarkerParse {
  std::vector<MessageSection> sections;
  bool hasMarkers = false;
};

std::vector<std::string_view> splitLines(std::string_view raw) {
  std::vector<std::string_view> lines;
  size_t b = 0;
  while (true) {
    size_t nl = raw.find('\n', b);
    if (nl == std::string_view::npos) { lines.push_back(raw.substr(b)); break; }
    lines.push_back(raw.substr(b, nl - b));
    b = nl + 1;
  }
  return lines;
}

std::string_view trimmedLine(std::string_view line) {
  size_t ws = 0;
  while (ws < line.size() && isSpace(line[ws])) ++ws;
  std::string_view t = line.substr(ws);
  while (!t.empty() && (t.back() == '\r' || t.back() == ' ' || t.back() == '\t')) t.remove_suffix(1);
  return t;
}

bool isPartialMarker(std::string_view lt, bool isLast, bool rawEndsWithNewline) {
  if (!isLast || rawEndsWithNewline || lt.empty()) return false;
  const std::string prefix = "]]>openui:";
  if (lt.size() < prefix.size()) return prefix.compare(0, lt.size(), lt) == 0;
  if (lt.substr(0, prefix.size()) != prefix) return false;
  std::string_view rest = lt.substr(prefix.size());
  while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
  size_t k = 0;
  while (k < rest.size() && (isIdChar(rest[k]) || rest[k] == '-')) ++k;
  if (k != rest.size()) return false;
  std::string name(rest.substr(0, k));
  return !name.empty() && name != "content" && name != "context" &&
         (std::string("content").compare(0, name.size(), name) == 0 ||
          std::string("context").compare(0, name.size(), name) == 0);
}

MarkerParse parseMarkers(std::string_view raw) {
  MarkerParse out;
  std::vector<std::string_view> lines = splitLines(raw);
  bool endsNl = !raw.empty() && raw.back() == '\n';
  MessageSection* cur = nullptr;
  for (size_t li = 0; li < lines.size(); ++li) {
    std::string_view line = lines[li];
    std::string_view lt = trimmedLine(line);
    bool last = li + 1 == lines.size();
    if (isPartialMarker(lt, last, endsNl)) continue;  // a partial marker line is held back
    const std::string prefix = "]]>openui:";
    if (lt.size() >= prefix.size() && lt.substr(0, prefix.size()) == prefix) {
      out.hasMarkers = true;
      MessageSection sec;
      std::string_view rest = lt.substr(prefix.size());
      while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
      // A first token followed by '=' is an attribute of the legacy unnamed form.
      size_t k = 0;
      while (k < rest.size() && (isIdChar(rest[k]) || rest[k] == '-')) ++k;
      bool firstIsAttr = k < rest.size() && rest[k] == '=';
      std::string inlineBody;
      if (k > 0 && !firstIsAttr) {
        sec.name = std::string(rest.substr(0, k));
        rest = rest.substr(k);
      }
      while (true) {
        while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
        size_t kk = 0;
        while (kk < rest.size() && (isIdChar(rest[kk]) || rest[kk] == '-')) ++kk;
        if (kk == 0 || kk >= rest.size() || rest[kk] != '=') break;
        std::string key(rest.substr(0, kk));
        rest = rest.substr(kk + 1);
        std::string value;
        if (!rest.empty() && (rest.front() == '"' || rest.front() == '\'')) {
          char q = rest.front();
          size_t e = rest.find(q, 1);
          if (e == std::string_view::npos) { value = std::string(rest.substr(1)); rest = {}; }
          else { value = std::string(rest.substr(1, e - 1)); rest = rest.substr(e + 1); }
        } else {
          size_t e = 0;
          while (e < rest.size() && rest[e] != ' ' && rest[e] != '\t') ++e;
          value = std::string(rest.substr(0, e));
          rest = rest.substr(e);
        }
        sec.attributes[key] = value;
      }
      while (!rest.empty() && rest.front() == ' ') rest.remove_prefix(1);
      if (!rest.empty()) inlineBody = std::string(rest);
      sec.body = inlineBody;
      out.sections.push_back(std::move(sec));
      cur = &out.sections.back();
      continue;
    }
    if (!out.hasMarkers) continue;  // the preamble before the first marker is not a section
    if (cur) {
      if (!cur->body.empty()) cur->body += '\n';
      cur->body += std::string(line);
    }
  }
  return out;
}

}  // namespace

std::vector<MessageSection> parseMessageSections(std::string_view raw) {
  MarkerParse p = parseMarkers(raw);
  if (!p.hasMarkers) {
    MessageSection sec;
    sec.body = std::string(raw);
    return {std::move(sec)};
  }
  return p.sections;
}

std::string writeMessageSection(const std::string& name, std::string_view body,
                                const std::map<std::string, std::string>& attributes) {
  std::string out = "]]>openui:";
  out += name;
  for (const auto& kv : attributes) {
    out += ' ';
    out += kv.first;
    out += "=\"";
    for (char c : kv.second) {
      if (c == '"' || c == '\\') out += '\\';
      out += c;
    }
    out += '"';
  }
  out += '\n';
  out += body;
  if (!body.empty() && body.back() != '\n') out += '\n';
  return out;
}

std::string stripMessageMarkers(std::string_view raw) {
  MarkerParse p = parseMarkers(raw);
  if (!p.hasMarkers) return std::string(raw);
  std::string out;
  for (const auto& sec : p.sections) {
    if (!out.empty() && !sec.body.empty()) out += '\n';
    out += sec.body;
  }
  return out;
}

std::string prepareSource(std::string_view rawInput) {
  // 0. Message markers (prompt.md section 7): only the last content section is rendered.
  std::string markerBody;
  std::string_view raw = rawInput;
  {
    MarkerParse p = parseMarkers(rawInput);
    if (p.hasMarkers) {
      const MessageSection* last = nullptr;
      for (const auto& sec : p.sections)
        if (sec.name.empty() || sec.name == "content") last = &sec;
      if (!last) return "";
      markerBody = last->body;
      raw = markerBody;
    }
  }
  // 1. Fence extraction.
  std::vector<std::string_view> lines = splitLines(raw);
  std::vector<Block> blocks;
  std::vector<std::string> outside;
  bool inBlock = false, inStr = false, outsideInStr = false;
  for (std::string_view line : lines) {
    std::string_view lt = line;
    size_t ws = 0;
    while (ws < lt.size() && isSpace(lt[ws])) ++ws;
    lt = lt.substr(ws);
    bool fence = lt.size() >= 3 && lt.substr(0, 3) == "```";
    if (!inBlock) {
      if (fence && outsideInStr) {  // a ``` line inside a string outside a block is string content (L1.4)
        outside.emplace_back(line);
        outsideInStr = scanStringState(line, outsideInStr);
        continue;
      }
      if (fence) {
        std::string_view rest = lt.substr(3);
        if (rest.find("```") != std::string_view::npos) {  // inline code, not a fence
          outside.emplace_back(line);
          continue;
        }
        Block blk;
        size_t k = 0;
        while (k < rest.size() && (isIdChar(rest[k]) || rest[k] == '-')) ++k;
        blk.tag = std::string(rest.substr(0, k));
        std::string_view code = rest.substr(k);
        std::string codeTrim = trimCopy(code);
        if (!codeTrim.empty()) {
          blk.lines.push_back(codeTrim);
          inStr = scanStringState(codeTrim, false);
        } else {
          inStr = false;
        }
        blocks.push_back(std::move(blk));
        inBlock = true;
      } else {
        outside.emplace_back(line);
        outsideInStr = scanStringState(line, outsideInStr);
      }
    } else {
      if (fence && !inStr) {
        inBlock = false;
      } else {
        blocks.back().lines.emplace_back(line);
        inStr = scanStringState(line, inStr);
      }
    }
  }

  auto joinLines = [](const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) {
      if (i) s += '\n';
      s += v[i];
    }
    return s;
  };

  std::string program;
  if (blocks.empty()) {
    program = std::string(raw);
  } else {
    bool anyBlockStarts = false;
    std::string joinedBlocks;
    bool firstBlock = true;
    for (const auto& blk : blocks) {
      if (blk.tag == "openui-js") continue;
      for (const auto& l : blk.lines) {
        if (l.empty() || trimCopy(l).empty() || isCommentLine(l)) continue;
        if (startsStatement(l)) anyBlockStarts = true;
        break;
      }
      if (!firstBlock) joinedBlocks += '\n';
      firstBlock = false;
      joinedBlocks += joinLines(blk.lines);
    }
    bool outsideHasStatement = false;
    for (const auto& l : outside)
      if (startsStatement(l)) { outsideHasStatement = true; break; }
    if (anyBlockStarts || !outsideHasStatement) program = joinedBlocks;
    else program = joinLines(outside);
  }

  // 2. Comment stripping, 3. trimming.
  return trimCopy(stripComments(program));
}

// ═════════════════════════ Lexer (1.3) ═════════════════════════

namespace {

bool decodeJsonString(std::string_view body, std::string& out) {
  out.clear();
  for (size_t i = 0; i < body.size(); ++i) {
    char c = body[i];
    if (c != '\\') { out += c; continue; }
    if (++i >= body.size()) return false;
    switch (body[i]) {
      case '"': out += '"'; break;
      case '\\': out += '\\'; break;
      case '/': out += '/'; break;
      case 'b': out += '\b'; break;
      case 'f': out += '\f'; break;
      case 'n': out += '\n'; break;
      case 'r': out += '\r'; break;
      case 't': out += '\t'; break;
      case 'u': {
        auto hex4 = [&](size_t at, unsigned& cp) {
          if (at + 4 > body.size()) return false;
          cp = 0;
          for (size_t k = 0; k < 4; ++k) {
            char h = body[at + k];
            unsigned d;
            if (h >= '0' && h <= '9') d = h - '0';
            else if (h >= 'a' && h <= 'f') d = h - 'a' + 10;
            else if (h >= 'A' && h <= 'F') d = h - 'A' + 10;
            else return false;
            cp = cp * 16 + d;
          }
          return true;
        };
        unsigned cp;
        if (!hex4(i + 1, cp)) return false;
        i += 4;
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 + 6 <= body.size() && body[i + 1] == '\\' && body[i + 2] == 'u') {
          unsigned lo;
          if (hex4(i + 3, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            i += 6;
          } else {
            cp = 0xFFFD;  // a high surrogate with no low surrogate becomes U+FFFD
          }
        } else if (cp >= 0xD800 && cp <= 0xDFFF) {
          cp = 0xFFFD;  // a lone surrogate becomes U+FFFD
        }
        appendUtf8(out, cp);
        break;
      }
      default: return false;
    }
  }
  return true;
}

}  // namespace

LexResult tokenize(std::string_view src) {
  LexResult res;
  auto& toks = res.tokens;
  size_t i = 0, n = src.size();
  auto push = [&](T t, size_t start, size_t end) {
    Token tk;
    tk.t = t; tk.start = start; tk.end = end;
    toks.push_back(std::move(tk));
  };
  auto isDigit = [](char c) { return c >= '0' && c <= '9'; };

  while (i < n) {
    while (i < n && (src[i] == ' ' || src[i] == '\t' || src[i] == '\r')) ++i;
    if (i >= n) break;
    char c = src[i];
    size_t start = i;
    if (c == '\n') { push(T::Newline, i, i + 1); ++i; continue; }
    switch (c) {
      case '(': push(T::LParen, i, i + 1); ++i; continue;
      case ')': push(T::RParen, i, i + 1); ++i; continue;
      case '[': push(T::LBrack, i, i + 1); ++i; continue;
      case ']': push(T::RBrack, i, i + 1); ++i; continue;
      case '{': push(T::LBrace, i, i + 1); ++i; continue;
      case '}': push(T::RBrace, i, i + 1); ++i; continue;
      case ',': push(T::Comma, i, i + 1); ++i; continue;
      case ':': push(T::Colon, i, i + 1); ++i; continue;
      case '.': push(T::Dot, i, i + 1); ++i; continue;
      case '?': push(T::Question, i, i + 1); ++i; continue;
      case '+': push(T::Plus, i, i + 1); ++i; continue;
      case '*': push(T::Star, i, i + 1); ++i; continue;
      case '%': push(T::Percent, i, i + 1); ++i; continue;
      case '=':
        if (i + 1 < n && src[i + 1] == '=') { push(T::EqEq, i, i + 2); i += 2; }
        else { push(T::Equals, i, i + 1); ++i; }
        continue;
      case '!':
        if (i + 1 < n && src[i + 1] == '=') { push(T::NotEq, i, i + 2); i += 2; }
        else { push(T::Not, i, i + 1); ++i; }
        continue;
      case '>':
        if (i + 1 < n && src[i + 1] == '=') { push(T::GreaterEq, i, i + 2); i += 2; }
        else { push(T::Greater, i, i + 1); ++i; }
        continue;
      case '<':
        if (i + 1 < n && src[i + 1] == '=') { push(T::LessEq, i, i + 2); i += 2; }
        else { push(T::Less, i, i + 1); ++i; }
        continue;
      case '&':
        if (i + 1 < n && src[i + 1] == '&') { push(T::And, i, i + 2); i += 2; }
        else { push(T::And, i, i + 1); ++i; }
        continue;
      case '|':
        if (i + 1 < n && src[i + 1] == '|') { push(T::Or, i, i + 2); i += 2; }
        else { push(T::Or, i, i + 1); ++i; }
        continue;
      default: break;
    }
    if (c == '#' || (c == '/' && i + 1 < n && src[i + 1] == '/')) {  // comments are normally stripped already
      while (i < n && src[i] != '\n') ++i;
      continue;
    }
    if (c == '/') { push(T::Slash, i, i + 1); ++i; continue; }

    if (c == '"') {
      ++i;
      bool closed = false;
      size_t bodyStart = i;
      while (i < n) {
        if (src[i] == '\\') i += 2;
        else if (src[i] == '"') { closed = true; break; }
        else ++i;
      }
      size_t bodyEnd = std::min(i, n);
      std::string_view body = src.substr(bodyStart, bodyEnd - bodyStart);
      if (closed) ++i;
      else { res.unterminatedString = true; i = n; }
      Token tk;
      tk.t = T::Str; tk.start = start; tk.end = std::min(i, n);
      if (!decodeJsonString(body, tk.v)) tk.v = std::string(body);
      toks.push_back(std::move(tk));
      continue;
    }
    if (c == '\'') {
      ++i;
      std::string result;
      bool closed = false;
      while (i < n) {
        if (src[i] == '\\') {
          ++i;
          if (i < n) {
            char e = src[i];
            if (e == 'n') result += '\n';
            else if (e == 't') result += '\t';
            else result += e;  // \' and \\ and any other escaped character
            ++i;
          }
        } else if (src[i] == '\'') { ++i; closed = true; break; }
        else result += src[i++];
      }
      if (!closed) res.unterminatedString = true;
      Token tk;
      tk.t = T::Str; tk.v = std::move(result); tk.start = start; tk.end = std::min(i, n);
      toks.push_back(std::move(tk));
      continue;
    }

    bool numberStart = isDigit(c);
    if (c == '-') {
      const Token* prev = toks.empty() ? nullptr : &toks.back();
      bool afterValue = prev && (prev->t == T::Num || prev->t == T::Str || prev->t == T::Ident ||
                                 prev->t == T::Type || prev->t == T::RParen || prev->t == T::RBrack ||
                                 prev->t == T::True || prev->t == T::False || prev->t == T::Null ||
                                 prev->t == T::State || prev->t == T::Func);
      if (!afterValue && i + 1 < n && isDigit(src[i + 1])) numberStart = true;
      else { push(T::Minus, i, i + 1); ++i; continue; }
    }
    if (numberStart) {
      if (src[i] == '-') ++i;
      while (i < n && isDigit(src[i])) ++i;
      if (i + 1 < n && src[i] == '.' && isDigit(src[i + 1])) {
        ++i;
        while (i < n && isDigit(src[i])) ++i;
      }
      if (i < n && (src[i] == 'e' || src[i] == 'E')) {
        ++i;
        if (i < n && (src[i] == '+' || src[i] == '-')) ++i;
        while (i < n && isDigit(src[i])) ++i;
      }
      Token tk;
      tk.t = T::Num; tk.start = start; tk.end = i;
      tk.n = std::strtod(std::string(src.substr(start, i - start)).c_str(), nullptr);
      toks.push_back(std::move(tk));
      continue;
    }

    if (c == '$' && i + 1 < n && isIdStart(src[i + 1])) {
      ++i;
      while (i < n && isIdChar(src[i])) ++i;
      Token tk;
      tk.t = T::State; tk.v = std::string(src.substr(start, i - start)); tk.start = start; tk.end = i;
      toks.push_back(std::move(tk));
      continue;
    }
    if (isIdStart(c)) {
      while (i < n && isIdChar(src[i])) ++i;
      std::string word(src.substr(start, i - start));
      Token tk;
      tk.start = start; tk.end = i;
      if (word == "true") tk.t = T::True;
      else if (word == "false") tk.t = T::False;
      else if (word == "null") tk.t = T::Null;
      else { tk.t = (c >= 'A' && c <= 'Z') ? T::Type : T::Ident; tk.v = std::move(word); }
      toks.push_back(std::move(tk));
      continue;
    }
    if (c == '@' && i + 1 < n && isIdStart(src[i + 1])) {
      ++i;
      size_t b = i;
      while (i < n && isIdChar(src[i])) ++i;
      Token tk;
      tk.t = T::Func; tk.v = std::string(src.substr(b, i - b)); tk.start = start; tk.end = i;
      toks.push_back(std::move(tk));
      continue;
    }
    ++i;  // any other character is skipped; lexing never fails
  }
  Token e;
  e.t = T::End; e.start = e.end = n;
  toks.push_back(e);
  return res;
}

AutoClosed autoClose(std::string_view input) {
  std::vector<char> stack;
  char inStr = 0;
  bool esc = false;
  for (char c : input) {
    if (esc) { esc = false; continue; }
    if (c == '\\' && inStr) { esc = true; continue; }
    if (inStr) { if (c == inStr) inStr = 0; continue; }
    if (c == '"' || c == '\'') { inStr = c; continue; }
    if (c == '(' || c == '[' || c == '{') stack.push_back(c);
    else if (c == ')' && !stack.empty() && stack.back() == '(') stack.pop_back();
    else if (c == ']' && !stack.empty() && stack.back() == '[') stack.pop_back();
    else if (c == '}' && !stack.empty() && stack.back() == '{') stack.pop_back();
  }
  AutoClosed r;
  r.wasIncomplete = inStr != 0 || !stack.empty();
  r.text = std::string(input);
  if (!r.wasIncomplete) return r;
  if (inStr) {
    if (esc) r.text += '\\';
    r.text += inStr;
  }
  for (size_t j = stack.size(); j-- > 0;) r.text += stack[j] == '(' ? ')' : stack[j] == '[' ? ']' : '}';
  return r;
}

// ═════════════════════════ Statement splitter (1.4) ═════════════════════════

std::vector<RawStmt> splitStatements(const std::vector<Token>& toks) {
  std::vector<RawStmt> out;
  size_t pos = 0;
  auto isEnd = [&](size_t p) { return p >= toks.size() || toks[p].t == T::End; };
  auto skipLine = [&]() { while (!isEnd(pos) && toks[pos].t != T::Newline) ++pos; };

  while (true) {
    while (!isEnd(pos) && toks[pos].t == T::Newline) ++pos;
    if (isEnd(pos)) break;
    const Token& tok = toks[pos];
    if (tok.t != T::Ident && tok.t != T::Type && tok.t != T::State) { skipLine(); continue; }
    if (isEnd(pos + 1) || toks[pos + 1].t != T::Equals) { skipLine(); continue; }

    RawStmt st;
    st.id = tok.v;
    st.idType = tok.t;
    st.start = tok.start;
    pos += 2;
    int depth = 0, open = 0;
    bool ended = false;
    while (!isEnd(pos)) {
      T tt = toks[pos].t;
      if (tt == T::Newline && depth <= 0) {
        size_t peek = pos + 1;
        while (!isEnd(peek) && toks[peek].t == T::Newline) ++peek;
        const Token* last = st.tokens.empty() ? nullptr : &st.tokens.back();
        bool cont = false;
        if (open > 0) cont = true;                                                    // awaiting ':'
        else if (last && (last->t == T::Question || last->t == T::Colon)) cont = true;  // empty branch
        else if (!isEnd(peek) && toks[peek].t == T::Question) cont = true;            // next line starts with ?
        if (cont) { ++pos; continue; }
        st.complete = !isEnd(peek);  // provisional until the next line's first token has arrived
        ended = true;
        break;
      }
      if (tt == T::Newline) { ++pos; continue; }
      if (tt == T::LParen || tt == T::LBrack || tt == T::LBrace) ++depth;
      else if ((tt == T::RParen || tt == T::RBrack || tt == T::RBrace) && depth > 0) --depth;
      else if (tt == T::Question && depth == 0) ++open;
      else if (tt == T::Colon && depth == 0 && open > 0) --open;
      st.tokens.push_back(toks[pos++]);
    }
    if (!ended) st.complete = false;
    if (!st.tokens.empty()) out.push_back(std::move(st));
  }
  return out;
}

// ═════════════════════════ Expression parser (1.5, 1.6) ═════════════════════════

namespace {

struct Parser {
  const std::vector<Token>& t;
  size_t i = 0;
  int depth = 0;
  explicit Parser(const std::vector<Token>& toks) : t(toks) {}

  // Depth bound (K2): beyond kMaxParseDepth the parse degrades to null.
  struct DepthGuard {
    Parser& p;
    bool ok;
    explicit DepthGuard(Parser& pp) : p(pp) {
      ok = ++p.depth <= static_cast<int>(kMaxParseDepth);
      if (!ok) p.ok = false;
    }
    ~DepthGuard() { --p.depth; }
  };

  const Token& cur() const {
    static const Token endTok;
    return i < t.size() ? t[i] : endTok;
  }
  bool at(T x) const { return cur().t == x; }
  bool atEnd() const { return cur().t == T::End; }

  static ExprP mk(EK k) {
    auto e = std::make_shared<Expr>();
    e->k = k;
    return e;
  }

  ExprP ternary() {
    DepthGuard guard(*this);
    if (!guard.ok) return mk(EK::Null);
    ExprP c = orExpr();
    if (at(T::Question)) {
      ++i;
      auto e = mk(EK::Ternary);
      e->a = c;
      e->b2 = ternary();
      if (at(T::Colon)) ++i;
      e->c = ternary();
      return e;
    }
    return c;
  }
  ExprP bin(ExprP l, const char* op, ExprP r) {
    auto e = mk(EK::Binary);
    e->s = op;
    e->a = std::move(l);
    e->b2 = std::move(r);
    return e;
  }
  ExprP orExpr() {
    ExprP l = andExpr();
    while (at(T::Or)) { ++i; l = bin(l, "||", andExpr()); }
    return l;
  }
  ExprP andExpr() {
    ExprP l = equality();
    while (at(T::And)) { ++i; l = bin(l, "&&", equality()); }
    return l;
  }
  ExprP equality() {
    ExprP l = comparison();
    while (at(T::EqEq) || at(T::NotEq)) {
      const char* op = at(T::EqEq) ? "==" : "!=";
      ++i;
      l = bin(l, op, comparison());
    }
    return l;
  }
  ExprP comparison() {
    ExprP l = additive();
    while (at(T::Greater) || at(T::Less) || at(T::GreaterEq) || at(T::LessEq)) {
      const char* op = at(T::Greater) ? ">" : at(T::Less) ? "<" : at(T::GreaterEq) ? ">=" : "<=";
      ++i;
      l = bin(l, op, additive());
    }
    return l;
  }
  ExprP additive() {
    ExprP l = multiplicative();
    while (at(T::Plus) || at(T::Minus)) {
      const char* op = at(T::Plus) ? "+" : "-";
      ++i;
      l = bin(l, op, multiplicative());
    }
    return l;
  }
  ExprP multiplicative() {
    ExprP l = unary();
    while (at(T::Star) || at(T::Slash) || at(T::Percent)) {
      const char* op = at(T::Star) ? "*" : at(T::Slash) ? "/" : "%";
      ++i;
      l = bin(l, op, unary());
    }
    return l;
  }
  ExprP unary() {
    DepthGuard guard(*this);
    if (!guard.ok) return mk(EK::Null);
    if (at(T::Not) || at(T::Minus)) {
      auto e = mk(EK::Unary);
      e->s = at(T::Not) ? "!" : "-";
      ++i;
      e->a = unary();
      return e;
    }
    return postfix();
  }

  // Object keys and member fields accept names, strings, numbers, component names and $ names.
  std::string keyToken() {
    const Token& k = cur();
    std::string key;
    switch (k.t) {
      case T::Ident: case T::Type: case T::Str: key = k.v; break;
      case T::State: key = k.v.substr(1); break;
      case T::Num: key = jsNumberToString(k.n); break;
      case T::True: key = "true"; break;
      case T::False: key = "false"; break;
      case T::Null: key = "null"; break;
      default: key = "?"; break;
    }
    ++i;
    return key;
  }

  ExprP postfix() {
    ExprP e = primary();
    while (true) {
      if (at(T::Dot)) {
        ++i;
        if (atEnd()) break;
        auto m = mk(EK::Member);
        m->a = e;
        m->s = keyToken();
        e = m;
      } else if (at(T::LBrack)) {
        ++i;
        auto m = mk(EK::Index);
        m->a = e;
        m->b2 = ternary();
        if (at(T::RBrack)) ++i;
        e = m;
      } else break;
    }
    return e;
  }

  void parseArgs(T closer, std::vector<ExprP>& out) {
    while (!atEnd() && !at(closer)) {
      size_t before = i;
      if (at(T::Comma)) { ++i; continue; }
      if (at(T::RParen) || at(T::RBrack) || at(T::RBrace)) { ++i; continue; }  // stray closer
      ExprP arg = ternary();
      if (out.size() < kMaxArgs) out.push_back(std::move(arg));
      if (i == before) ++i;  // guarantee progress
    }
    if (at(closer)) ++i;
  }

  ExprP primary() {
    const Token& k = cur();
    switch (k.t) {
      case T::Num: { auto e = mk(EK::Num); e->n = k.n; ++i; return e; }
      case T::Str: { auto e = mk(EK::Str); e->s = k.v; ++i; return e; }
      case T::True: { auto e = mk(EK::Bool); e->b = true; ++i; return e; }
      case T::False: { auto e = mk(EK::Bool); e->b = false; ++i; return e; }
      case T::Null: { ++i; return mk(EK::Null); }
      case T::Ident: { auto e = mk(EK::Ref); e->s = k.v; ++i; return e; }
      case T::State: {
        std::string name = k.v;
        ++i;
        if (at(T::Equals)) {  // binding assignment inside an expression
          ++i;
          auto e = mk(EK::Assign);
          e->s = name;
          e->b2 = ternary();
          return e;
        }
        auto e = mk(EK::State);
        e->s = name;
        return e;
      }
      case T::Type: {
        std::string head = k.v;
        ++i;
        if (at(T::LParen)) {
          ++i;
          EK kind = head == "Query" ? EK::Query : head == "Mutation" ? EK::Mutation
                    : head == "Action" ? EK::ActionList : EK::Call;
          auto e = mk(kind);
          e->s = head;
          parseArgs(T::RParen, e->args);
          return e;
        }
        auto e = mk(EK::Ref);
        e->s = head;
        return e;
      }
      case T::Func: {
        std::string name = k.v;
        ++i;
        if (at(T::LParen)) {
          ++i;
          auto e = mk(name == "Action" ? EK::ActionList : EK::Func);
          e->s = name;
          parseArgs(T::RParen, e->args);
          return e;
        }
        return mk(EK::Null);
      }
      case T::LParen: {
        ++i;
        ExprP e = ternary();
        if (at(T::RParen)) ++i;
        return e;
      }
      case T::LBrack: {
        ++i;
        auto e = mk(EK::Array);
        parseArgs(T::RBrack, e->args);
        return e;
      }
      case T::LBrace: {
        ++i;
        auto e = mk(EK::Object);
        while (!atEnd() && !at(T::RBrace)) {
          size_t before = i;
          if (at(T::Comma)) { ++i; continue; }
          std::string key = keyToken();
          if (at(T::Colon)) {
            ++i;
            e->entries.emplace_back(key, ternary());
          }
          if (i == before) ++i;
        }
        if (at(T::RBrace)) ++i;
        return e;
      }
      default: {
        ok = false;
        return mk(EK::Null);
      }
    }
  }
  bool ok = true;
};

}  // namespace

ExprP parseExpression(const std::vector<Token>& toks, bool* ok) {
  Parser p(toks);
  ExprP e = p.ternary();
  if (ok) *ok = p.ok;
  return e;
}

static Stmt makeStmt(const RawStmt& raw, bool* ok) {
  Stmt s;
  s.id = raw.id;
  s.expr = parseExpression(raw.tokens, ok);
  if (s.expr->k == EK::Query) s.kind = SK::Query;
  else if (s.expr->k == EK::Mutation) s.kind = SK::Mutation;
  else if (!s.id.empty() && s.id[0] == '$') s.kind = SK::State;
  else s.kind = SK::Value;
  return s;
}

std::vector<Stmt> parseProgram(std::string_view prepared, bool finalize, bool* incomplete) {
  std::vector<Stmt> out;
  if (incomplete) *incomplete = false;
  LexResult lex = tokenize(prepared);
  std::vector<RawStmt> raws = splitStatements(lex.tokens);
  std::set<std::string> completedNames;
  for (const RawStmt& raw : raws) {
    bool ok = true;
    if (raw.complete) {
      Stmt s = makeStmt(raw, &ok);
      if (!ok && raw.tokens.empty()) continue;
      completedNames.insert(s.id);
      out.push_back(std::move(s));
      continue;
    }
    // The pending tail: implicit closing, then parse (language.md section 4, rules 2 and 3).
    AutoClosed ac = autoClose(prepared.substr(raw.start));
    if (incomplete) *incomplete = ac.wasIncomplete;
    LexResult lex2 = tokenize(ac.text);
    std::vector<RawStmt> raws2 = splitStatements(lex2.tokens);
    if (raws2.empty()) continue;
    Stmt s = makeStmt(raws2.front(), &ok);
    if (!finalize && ac.wasIncomplete && completedNames.count(s.id)) continue;
    if (!finalize && !ok) continue;
    out.push_back(std::move(s));
  }
  return out;
}

}  // namespace openui
