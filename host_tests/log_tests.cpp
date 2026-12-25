#include "adb_log_buffer.h"
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>
using namespace adb;
static void check(bool b, const char *what) {
  if (!b)
    throw std::runtime_error(std::string("log test failed: ") + what);
}
int main() {
  check(kLogLineMax == 128, "line max");
  check(kLogCapacity == 64, "capacity");
  check(sizeof(LogLine) == 136, "LogLine layout budget");
  check(sizeof(LogBuffer) >= kLogCapacity * sizeof(LogLine),
        "buffer holds all lines inline");

  LogBuffer b;
  check(b.count() == 0, "empty count");
  check(b.capacity() == kLogCapacity, "capacity getter");
  check(b.generation() == 0, "empty generation");
  LogLine line{};
  check(!b.at(0, line), "empty at");
  std::vector<LogLine> snap;
  check(b.snapshot(snap, 10) == 0 && snap.empty(), "empty snapshot");

  b.push(1, 123, "first");
  check(b.count() == 1, "count after push");
  check(b.generation() == 1, "generation increments on push");
  check(b.at(0, line) && line.level == 1 && line.timestamp_ms == 123 &&
            std::string(line.text) == "first",
        "newest line details");
  check(!b.at(1, line), "out of range at");

  b.clear();
  check(b.count() == 0, "count after clear");
  check(b.generation() == 2, "generation increments on clear");
  check(!b.at(0, line), "at after clear");
  b.push(2, 456, "after clear");
  check(b.count() == 1 && b.generation() == 3, "push after clear");
  check(b.at(0, line) && std::string(line.text) == "after clear",
        "no stale line after clear");

  // Ring wrap: push 2x capacity, only the newest capacity lines remain.
  LogBuffer ring;
  for (size_t i = 0; i < kLogCapacity * 2; ++i)
    ring.push(3, static_cast<uint32_t>(i), std::to_string(i));
  check(ring.count() == kLogCapacity, "count capped at capacity");
  check(ring.generation() == kLogCapacity * 2, "generation counts every push");
  check(ring.at(0, line) && std::string(line.text) ==
                                std::to_string(kLogCapacity * 2 - 1),
        "at(0) is newest");
  check(ring.at(kLogCapacity - 1, line) && std::string(line.text) ==
                                               std::to_string(kLogCapacity),
        "at(capacity-1) is oldest retained");
  check(!ring.at(kLogCapacity, line), "at(capacity) out of range");
  check(ring.snapshot(snap, 100) == kLogCapacity, "snapshot full ring");
  for (size_t i = 0; i < kLogCapacity; ++i)
    check(std::string(snap[i].text) == std::to_string(kLogCapacity + i) &&
              snap[i].timestamp_ms == kLogCapacity + i,
          "snapshot chronological order");
  snap[0].text[0] = 'X';
  check(ring.at(kLogCapacity - 1, line) &&
            std::string(line.text) == std::to_string(kLogCapacity),
        "snapshot is a value copy");

  // Sanitization: control chars, CRLF, TAB, embedded NUL, leading/trailing space.
  LogBuffer s;
  s.push(1, 7, std::string("  a\r\nb\tc\x01\x7f""d\0""e  ", 16));
  check(s.at(0, line), "sanitized at");
  check(std::string(line.text) == "a  b c  de", "sanitized text (NUL dropped)");
  s.push(1, 8, "   \r\n\t  ");
  check(s.at(0, line) && std::string(line.text) == "",
        "empty line stored as empty text");
  check(s.count() == 2, "empty line counts");

  // Exact boundary lengths: kLogLineMax-1, kLogLineMax, kLogLineMax+1.
  const std::string exact(kLogLineMax - 1, 'A');
  s.push(3, 9, exact);
  check(s.at(0, line) && std::string(line.text) == exact,
        "exact kLogLineMax-1 unchanged");
  s.push(3, 10, std::string(kLogLineMax, 'B'));
  check(s.at(0, line) && std::string(line.text).size() == kLogLineMax - 1 &&
            std::string(line.text) == std::string(kLogLineMax - 4, 'B') +
                                          "\xe2\x80\xa6",
        "kLogLineMax truncated with ellipsis");
  s.push(3, 11, std::string(kLogLineMax + 1, 'C'));
  check(s.at(0, line) && std::string(line.text).size() == kLogLineMax - 1 &&
            std::string(line.text) == std::string(kLogLineMax - 4, 'C') +
                                          "\xe2\x80\xa6",
        "kLogLineMax+1 truncated with ellipsis");

  // UTF-8 boundary: Chinese (3 bytes) and emoji (4 bytes) must not be split.
  // 41 Chinese chars = 123 bytes, plus a 4-byte emoji = 127 bytes -> truncated
  // at 124 bytes (41 Chinese = 123 bytes, emoji does not fit).
  std::string zh;
  for (int i = 0; i < 41; ++i)
    zh += "\xe4\xb8\xad";  // U+4E2D
  const std::string emoji = "\xf0\x9f\x9a\x80";  // U+1F680
  s.push(4, 12, zh + emoji + "tail");
  check(s.at(0, line), "utf8 at");
  const std::string out = line.text;
  check(out.size() == 123 + 3 &&
            out.substr(out.size() - 3) == "\xe2\x80\xa6",
        "utf8 ellipsis at limit");
  check(out.compare(0, 123, zh) == 0,
        "utf8 prefix ends on complete code points");
  // 40 Chinese (120 bytes) + 1 emoji (4 bytes) = 124 bytes exactly, ellipsis 3.
  s.push(4, 13, zh.substr(0, 120) + emoji + "tail");
  check(s.at(0, line), "utf8 boundary at");
  const std::string out2 = line.text;
  check(out2.size() == kLogLineMax - 1 &&
            out2.substr(0, 124) == zh.substr(0, 120) + emoji &&
            out2.substr(124) == "\xe2\x80\xa6",
        "utf8 emoji kept whole at exact budget");
  // Stray continuation / malformed lead must not leave half a code point.
  s.push(4, 14, std::string("\xe4\xb8\xad\x80\xff", 5));
  check(s.at(0, line) && std::string(line.text) == "\xe4\xb8\xad??",
        "malformed bytes replaced");

  // snapshot max_lines truncation and value semantics.
  LogBuffer small;
  for (size_t i = 0; i < 5; ++i)
    small.push(3, static_cast<uint32_t>(100 + i), std::to_string(i));
  check(small.snapshot(snap, 3) == 3, "snapshot max_lines");
  check(std::string(snap[0].text) == "2" && std::string(snap[1].text) == "3" &&
            std::string(snap[2].text) == "4",
        "snapshot keeps newest max_lines in chronological order");
  check(small.snapshot(snap, 0) == 0 && snap.empty(), "snapshot zero limit");

  // 10x capacity stress: bounded count, no stale old lines, stable generation.
  LogBuffer stress;
  const uint64_t total = kLogCapacity * 10;
  for (uint64_t i = 0; i < total; ++i)
    stress.push(static_cast<uint8_t>(i % 5), static_cast<uint32_t>(i),
                "line-" + std::to_string(i));
  check(stress.count() == kLogCapacity, "stress count bounded");
  check(stress.generation() == total, "stress generation exact");
  check(stress.snapshot(snap, kLogCapacity) == kLogCapacity, "stress snapshot");
  for (size_t i = 0; i < kLogCapacity; ++i) {
    const uint64_t expected = total - kLogCapacity + i;
    check(std::string(snap[i].text) == "line-" + std::to_string(expected) &&
              snap[i].timestamp_ms == expected &&
              snap[i].level == static_cast<uint8_t>(expected % 5),
          "stress no stale lines");
  }
  stress.clear();
  check(stress.count() == 0 && stress.generation() == total + 1,
        "stress clear");

  // Explicit (const char*, size_t) API equivalence with the std::string
  // overload, including a non-NUL-terminated slice with embedded NUL.
  LogBuffer api;
  const std::string raw("  a\x01" "b\0" "c  ", 10);
  api.push(2, 77, raw);
  LogLine line2{};
  check(api.at(0, line2) && line2.level == 2 && line2.timestamp_ms == 77 &&
            std::string(line2.text) == "a bc",
        "std::string overload");
  api.push(2, 77, raw.data(), raw.size());
  check(api.at(0, line2) && line2.level == 2 && line2.timestamp_ms == 77 &&
            std::string(line2.text) == "a bc",
        "ptr/len overload equivalent");
  const char unterminated[] = {'x', 'y', 'z', 'Q'};
  api.push(3, 78, unterminated, 3);
  check(api.at(0, line2) && std::string(line2.text) == "xyz",
        "ptr/len respects explicit length");

  // Truncated UTF-8 at end of string (2-byte lead alone, partial 3-byte).
  LogBuffer utf;
  utf.push(3, 1, "\xc3", 1);
  check(utf.at(0, line2) && std::string(line2.text) == "?",
        "truncated 2-byte lead replaced");
  utf.push(3, 2, "\xe4\xb8", 2);
  check(utf.at(0, line2) && std::string(line2.text) == "??",
        "truncated 3-byte tail replaced");
  utf.push(3, 3, "\xc3\xa9", 2);
  check(utf.at(0, line2) && std::string(line2.text) == "\xc3\xa9",
        "complete 2-byte sequence preserved");
  utf.push(3, 4, "\xe4\xb8\xad\xf0", 4);
  check(utf.at(0, line2) && std::string(line2.text) == "\xe4\xb8\xad?",
        "truncated 4-byte tail replaced");

  // RFC 3629: overlong encodings, surrogates, > U+10FFFF rejected; valid
  // boundary code points preserved.
  utf.push(3, 5, "\xe0\x80\xaf", 3);
  check(utf.at(0, line2) && std::string(line2.text) == "???",
        "overlong 3-byte rejected");
  utf.push(3, 6, "\xed\xa0\x80", 3);
  check(utf.at(0, line2) && std::string(line2.text) == "???",
        "UTF-16 surrogate rejected");
  utf.push(3, 7, "\xf0\x80\x80\xaf", 4);
  check(utf.at(0, line2) && std::string(line2.text) == "????",
        "overlong 4-byte rejected");
  utf.push(3, 8, "\xf4\x90\x80\x80", 4);
  check(utf.at(0, line2) && std::string(line2.text) == "????",
        "code point above U+10FFFF rejected");
  const char valid_bounds[] = "\xe0\xa0\x80\xed\x9f\xbf\xf0\x90\x80\x80\xf4\x8f\xbf\xbf";
  utf.push(3, 9, valid_bounds, sizeof(valid_bounds) - 1);
  check(utf.at(0, line2) && std::string(line2.text) == valid_bounds,
        "RFC 3629 boundary code points preserved");

  // Full ring wrap (head_ != 0), then clear(), then push(): no stale lines.
  LogBuffer wrap_clear;
  for (size_t i = 0; i < kLogCapacity + 5; ++i)
    wrap_clear.push(1, static_cast<uint32_t>(i), "wrap-" + std::to_string(i));
  check(wrap_clear.at(0, line2) &&
            std::string(line2.text) == "wrap-" + std::to_string(kLogCapacity + 4),
        "ring wrapped");
  const uint64_t gen_wrapped = wrap_clear.generation();
  wrap_clear.clear();
  check(wrap_clear.count() == 0 && wrap_clear.generation() == gen_wrapped + 1,
        "clear after wrap");
  wrap_clear.push(4, 999, "fresh");
  check(wrap_clear.count() == 1 && wrap_clear.generation() == gen_wrapped + 2 &&
            wrap_clear.at(0, line2) && line2.level == 4 &&
            line2.timestamp_ms == 999 && std::string(line2.text) == "fresh" &&
            !wrap_clear.at(1, line2),
        "push after clear following wrap has no stale lines");
  check(wrap_clear.snapshot(snap, kLogCapacity) == 1 &&
            std::string(snap[0].text) == "fresh",
        "snapshot after clear following wrap");

  // Pure ANSI stripping and ESP_LOG_VERSION=1 header parsing.
  char clean[64];
  check(strip_ansi("\x1b[0;31mE (42) tag: hi\x1b[0m", 25, clean,
                   sizeof(clean)) == 14 &&
            std::string(clean) == "E (42) tag: hi",
        "strip_ansi removes SGR sequences");
  check(strip_ansi("plain", 5, clean, 4) == 3 && std::string(clean) == "pla",
        "strip_ansi respects output capacity");
  uint8_t lvl = 3;
  uint32_t ts = 0;
  const char *headers[] = {"E (1234) tag: msg", "W (5) tag: msg",
                           "I (0) tag: msg", "D (99) tag: msg",
                           "V (7) tag: msg"};
  const uint8_t levels[] = {1, 2, 3, 4, 5};
  const uint32_t stamps[] = {1234, 5, 0, 99, 7};
  for (size_t i = 0; i < 5; ++i) {
    lvl = 0;
    ts = 0;
    const size_t len = std::strlen(headers[i]);
    const size_t consumed = parse_log_header(headers[i], len, lvl, ts);
    check(consumed > 0 && lvl == levels[i] && ts == stamps[i] &&
              std::string(headers[i] + consumed) == "tag: msg",
          "parse_log_header strips standard prefix");
  }
  lvl = 3;
  ts = 88;
  check(parse_log_header("I am a plain line", 17, lvl, ts) == 0 && lvl == 3 &&
            ts == 88,
        "parse_log_header keeps non-header line (P2-1)");
  check(parse_log_header("E = 5", 5, lvl, ts) == 0 && lvl == 3 && ts == 88,
        "parse_log_header rejects missing timestamp");
  check(parse_log_header("E (12x) tag", 11, lvl, ts) == 0 && lvl == 3,
        "parse_log_header rejects non-digit timestamp");
  check(parse_log_header("E () tag", 8, lvl, ts) == 0 && lvl == 3,
        "parse_log_header rejects empty timestamp");
  check(parse_log_header("W (999)", 7, lvl, ts) == 7 && lvl == 2 && ts == 999,
        "parse_log_header accepts header without trailing space");
  check(parse_log_header("E (999999999999999999999999999999) x", 36, lvl,
                         ts) == 35 &&
            lvl == 1 && ts == 0xffffffffu,
        "parse_log_header saturates huge timestamp");

  // Trim-before-truncate equivalence (review P1-1): whitespace padding must not
  // be measured against the 127 B visible budget.
  LogBuffer trim;
  trim.push(1, 1, "   \t   ");
  check(trim.at(0, line) && std::string(line.text).empty(),
        "whitespace-only line stored empty");
  std::string ws_only(200, ' ');
  trim.push(1, 2, ws_only);
  check(trim.at(0, line) && std::string(line.text).empty(),
        "long whitespace-only line stored empty, not ellipsis");
  trim.push(1, 3, std::string(120, ' ') + "hello world");
  check(trim.at(0, line) && std::string(line.text) == "hello world",
        "leading padding does not trigger truncation");
  trim.push(1, 4, std::string(120, 'A') + std::string(10, ' '));
  check(trim.at(0, line) && std::string(line.text) == std::string(120, 'A'),
        "trailing padding trimmed before length check");
  trim.push(1, 5, std::string(3, ' ') + std::string(122, 'A') + "\xe4\xb8\xad");
  check(trim.at(0, line) &&
            std::string(line.text) == std::string(122, 'A') + "\xe4\xb8\xad",
        "leading padding + multibyte char at 127 B boundary kept intact");
  trim.push(1, 6, std::string(127, 'B'));
  check(trim.at(0, line) && std::string(line.text) == std::string(127, 'B'),
        "exactly 127 visible bytes not ellipsized");
  trim.push(1, 7, std::string(128, 'B'));
  check(trim.at(0, line) &&
            std::string(line.text) == std::string(124, 'B') + "\xe2\x80\xa6",
        "128 bytes truncated at 124 B with ellipsis");
  // 123 'C' + 2-byte UTF-8 at bytes 123..124 + tail: truncation at 124 B must
  // drop the straddling character whole instead of splitting it.
  trim.push(1, 8, std::string(123, 'C') + "\xc3\xa9" + "tail");
  check(trim.at(0, line) &&
            std::string(line.text) == std::string(123, 'C') + "\xe2\x80\xa6",
        "2-byte UTF-8 straddling the 124 B boundary dropped whole");
  // 122 'D' + 2-byte UTF-8 at bytes 122..123 + tail: the character ends exactly
  // at the 124 B budget, so it is kept and the tail is elided.
  trim.push(1, 9, std::string(122, 'D') + "\xc3\xa9" + "tail");
  check(trim.at(0, line) &&
            std::string(line.text) ==
                std::string(122, 'D') + "\xc3\xa9" + "\xe2\x80\xa6",
        "2-byte UTF-8 ending at the 124 B boundary kept whole");
  trim.push(1, 10, "\xe4\xb8");
  check(trim.at(0, line) && std::string(line.text) == "??",
        "dangling multibyte bytes become '?'");
  // ASCII at the very end of the slice must not read past the buffer.
  {
    char raw[128];
    std::memset(raw, 'E', sizeof(raw));
    raw[126] = 'Z';
    trim.push(1, 11, raw, 127);
    check(trim.at(0, line) &&
              std::string(line.text) == std::string(126, 'E') + "Z",
          "127-byte ASCII line ending at slice edge read safely");
  }

  // Additional parser/strip edge cases (review P2-3).
  check(parse_log_header("W (12", 6, lvl, ts) == 0 && lvl == 1,
        "parse_log_header rejects missing closing paren");
  check(strip_ansi("abc", 3, clean, 0) == 0,
        "strip_ansi with zero capacity writes nothing");
  clean[0] = 'X';
  check(strip_ansi("abc", 3, clean, 1) == 0 && clean[0] == '\0',
        "strip_ansi with single-byte capacity");
  check(strip_ansi("\x1b[0;31", 6, clean, sizeof(clean)) == 0 &&
            clean[0] == '\0',
        "strip_ansi drops unterminated CSI sequence");

  std::cout << "log_tests OK\n";
  return 0;
}
