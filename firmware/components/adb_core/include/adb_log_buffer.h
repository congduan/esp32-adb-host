// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace adb {

// Fixed-size, heap-free ring buffer for device log lines.
//
// Layout budget: kLogLineMax = 128 bytes (127 visible chars + NUL),
// sizeof(LogLine) = 136 bytes (1 level + 3 padding + 4 timestamp + 128 text),
// kLogCapacity = 64 lines -> 64 * 136 = 8704 bytes of lines, plus 16 bytes of
// head_/count_/generation_ metadata = 8720 bytes total.
// Because this exceeds the 4 KiB internal-RAM threshold, firmware callers
// allocate the LogBuffer instance in PSRAM (see app_log.cpp).
//
// Thread safety: this pure data structure has NO locking. Firmware callers
// must serialize concurrent push/snapshot/clear/get access with their own
// mutex; host tests are single-threaded.
constexpr size_t kLogLineMax = 128;
constexpr size_t kLogCapacity = 64;

struct LogLine {
  uint8_t level = 0;
  uint32_t timestamp_ms = 0;
  char text[kLogLineMax] = {};
};

// Pure, allocation-free ANSI CSI/SGR stripping helpers for the log path.
// Strips raw[0..len) into out[0..out_cap), NUL-terminates the result, and
// returns the number of bytes written (excluding the NUL).
size_t strip_ansi(const char *raw, size_t len, char *out, size_t out_cap);

// ESP_LOG_VERSION=1 header: "X (1234) tag: msg" where X is E/W/I/D/V.
// `level` uses the numeric ESP-IDF log levels (1..5). Returns the number of
// header bytes consumed (level letter, space, '(', decimal digits, ')',
// optional space) only when the complete "X (<digits>)" prefix is present;
// otherwise returns 0 and leaves level/timestamp_ms unchanged.
size_t parse_log_header(const char *line, size_t len, uint8_t &level,
                        uint32_t &timestamp_ms);

class LogBuffer {
 public:
  // Zero-allocation core: all sanitization runs in-place in the destination
  // LogLine. Sanitizes raw: drops NUL, replaces CR/LF/TAB and other control
  // characters with a space, trims leading/trailing spaces, replaces malformed
  // UTF-8 with '?', and truncates overlong lines on a UTF-8 code point boundary
  // with a trailing "..." ellipsis (total <= kLogLineMax - 1 visible bytes).
  // Empty lines are stored as empty text. Every push increments generation(),
  // including when the ring wraps.
  void push(uint8_t level, uint32_t timestamp_ms, const char *raw, size_t len);

  // Convenience overload for host tests; delegates to the zero-allocation API.
  void push(uint8_t level, uint32_t timestamp_ms, const std::string &raw) {
    push(level, timestamp_ms, raw.data(), raw.size());
  }

  size_t count() const { return count_; }
  size_t capacity() const { return kLogCapacity; }
  // Monotonically increasing counter (0 on a fresh buffer). Incremented by
  // every push() and clear(); observers can skip expensive reads when unchanged.
  uint64_t generation() const { return generation_; }
  // Resets the ring (count -> 0) and increments generation().
  void clear();

  // offset_from_newest: 0 = newest, count() - 1 = oldest. Returns false if out
  // of range. Copies by value.
  bool at(size_t offset_from_newest, LogLine &out) const;

  // Outputs at most max_lines of the newest retained lines in chronological
  // order (oldest first), clearing `out` first. Returns out.size().
  size_t snapshot(std::vector<LogLine> &out, size_t max_lines) const;

 private:
  LogLine lines_[kLogCapacity] = {};
  size_t head_ = 0;  // index of the oldest line
  size_t count_ = 0;
  uint64_t generation_ = 0;
};

}  // namespace adb
