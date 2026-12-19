// stream_echo — the console echo of `--stream` (`opensurface "<request>" --live --stream`, `demo --stream`).
//
// Each text chunk is written to a stream (stderr in production) as soon as it is received, between a header
// line and a footer line:
//
//   --- response stream ---
//   <the chunks, concatenated, exactly as received>
//   --- 12 chunks, 345 bytes, first chunk after 820 ms ---
//
// Only the text of the answer goes through here (never an HTTP header, a URL or a key: the caller only has
// those inside the transport). Colour (dim) applies to the header and the footer, never to the text; with
// NO_COLOR, a pipe or a file the output is plain text. When the stream is a terminal, `sanitize` shows
// control characters (ESC, BEL, a lone CR, C1 controls) as ^X or ? so that a model answer cannot drive the
// terminal; anywhere else the bytes are written untouched.
#pragma once

#include <cstdio>
#include <functional>
#include <string>
#include <string_view>

#include "term.hpp"

namespace opensurface_cli {

class StreamEcho {
 public:
  using Clock = std::function<double()>;  // monotonic milliseconds; the default reads steady_clock
  StreamEcho(std::FILE* out, term::Style style, bool sanitize, Clock clock = {});

  // Starts a block: writes the header and starts the clock of "first chunk after". A block still open is
  // closed first.
  void begin(const std::string& title);
  // Writes `text` now. An empty text is not a chunk.
  void chunk(std::string_view text);
  // Ends the block: a newline when the text did not end with one, then the footer. Silent when no block is open.
  void end();
  bool open() const { return open_; }

 private:
  void put(std::string_view text);
  void line(const std::string& text);

  std::FILE* out_;
  term::Style style_;
  bool sanitize_;
  Clock clock_;
  bool open_ = false;
  bool atLineStart_ = true;
  bool heldLead_ = false;  // sanitize: a 0xC2 byte waits for the byte that says whether it starts a C1 control
  double startedAt_ = 0;
  double firstAt_ = -1;
  size_t chunks_ = 0;
  size_t bytes_ = 0;
};

}  // namespace opensurface_cli
