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
static std::string visible(const std::string &s) {
  return std::string(s.data(), s.size());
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

  std::cout << "log_tests OK\n";
  return 0;
}
