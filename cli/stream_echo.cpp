#include "stream_echo.hpp"

#include <chrono>

namespace opensurface_cli {

namespace {
double steadyMs() {
  using namespace std::chrono;
  return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}
}  // namespace

StreamEcho::StreamEcho(std::FILE* out, term::Style style, bool sanitize, Clock clock)
    : out_(out), style_(style), sanitize_(sanitize), clock_(clock ? std::move(clock) : Clock(steadyMs)) {}

void StreamEcho::line(const std::string& text) {
  const std::string painted = style_.paint(term::Tone::Dim, text);
  std::fwrite(painted.data(), 1, painted.size(), out_);
  std::fputc('\n', out_);
  std::fflush(out_);
}

void StreamEcho::begin(const std::string& title) {
  if (open_) end();
  open_ = true;
  atLineStart_ = true;
  heldLead_ = false;
  chunks_ = bytes_ = 0;
  firstAt_ = -1;
  startedAt_ = clock_();
  line("--- " + title + " ---");
}

void StreamEcho::put(std::string_view text) {
  if (!sanitize_) {
    std::fwrite(text.data(), 1, text.size(), out_);
    return;
  }
  std::string shown;
  for (const char raw : text) {
    const unsigned char c = static_cast<unsigned char>(raw);
    if (heldLead_) {
      heldLead_ = false;
      if (c >= 0x80 && c <= 0x9F) {  // U+0080..U+009F: a C1 control, among them CSI
        shown += '?';
        continue;
      }
      shown += '\xC2';  // not a control: the held byte was a real lead byte
    }
    if (c == 0xC2) {
      heldLead_ = true;
    } else if (c == '\n' || c == '\t') {
      shown += raw;
    } else if (c < 0x20) {
      shown += '^';
      shown += static_cast<char>('@' + c);  // ESC -> ^[, BEL -> ^G, CR -> ^M
    } else if (c == 0x7F) {
      shown += "^?";
    } else {
      shown += raw;
    }
  }
  std::fwrite(shown.data(), 1, shown.size(), out_);
}

void StreamEcho::chunk(std::string_view text) {
  if (text.empty() || !open_) return;
  if (firstAt_ < 0) firstAt_ = clock_();
  ++chunks_;
  bytes_ += text.size();
  put(text);
  atLineStart_ = text.back() == '\n';
  std::fflush(out_);
}

void StreamEcho::end() {
  if (!open_) return;
  open_ = false;
  if (heldLead_) {  // a lead byte that ended the answer: it was not part of a control
    heldLead_ = false;
    std::fputc('\xC2', out_);
    atLineStart_ = false;
  }
  if (!atLineStart_) std::fputc('\n', out_);
  const std::string when =
      chunks_ == 0 ? "no chunk received"
                   : "first chunk after " + std::to_string(static_cast<long long>(firstAt_ - startedAt_ + 0.5)) + " ms";
  line("--- " + std::to_string(chunks_) + " chunks, " + std::to_string(bytes_) + " bytes, " + when + " ---");
}

}  // namespace opensurface_cli
