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
// kLogCapacity = 64 lines -> 64 * 136 = 8704 bytes (8.5 KiB) total.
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

class LogBuffer {
 public:
  // Sanitizes raw: drops NUL, replaces CR/LF/TAB and other control characters
  // with a space, trims leading/trailing spaces, and truncates long lines on a
  // UTF-8 code point boundary with a trailing "..." ellipsis (total <=
  // kLogLineMax - 1 visible bytes). Empty lines are stored as empty text.
  // Every push increments generation(), including when the ring wraps.
  void push(uint8_t level, uint32_t timestamp_ms, const std::string &raw);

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
