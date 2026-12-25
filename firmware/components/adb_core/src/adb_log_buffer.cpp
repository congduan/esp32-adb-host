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
#include "adb_log_buffer.h"
#include <algorithm>
#include <cstring>

namespace adb {
namespace {

// Length of a UTF-8 lead byte, or 0 for a stray continuation/invalid byte.
size_t utf8_lead_len(unsigned char c) {
  if (c >= 0xC2 && c <= 0xDF)
    return 2;
  if (c >= 0xE0 && c <= 0xEF)
    return 3;
  if (c >= 0xF0 && c <= 0xF4)
    return 4;
  return 1;
}

bool valid_utf8_seq(const std::string &s, size_t pos, size_t len) {
  if (pos + len > s.size())
    return false;
  for (size_t i = 1; i < len; ++i) {
    if ((static_cast<unsigned char>(s[pos + i]) & 0xC0) != 0x80)
      return false;
  }
  return true;
}

// Replace malformed UTF-8 bytes with '?' so stored text never contains a
// dangling lead byte or stray continuation byte.
std::string sanitize_utf8(const std::string &s) {
  std::string out;
  out.reserve(s.size());
  size_t pos = 0;
  while (pos < s.size()) {
    unsigned char lead = static_cast<unsigned char>(s[pos]);
    size_t len = utf8_lead_len(lead);
    if (len == 1 && lead >= 0x80) {
      out.push_back('?');
      ++pos;
      continue;
    }
    if (!valid_utf8_seq(s, pos, len)) {
      out.push_back('?');
      ++pos;
      continue;
    }
    out.append(s, pos, len);
    pos += len;
  }
  return out;
}

// Keep at most `limit` bytes without splitting a UTF-8 code point.
// Input is assumed to be valid UTF-8 (from sanitize_utf8).
std::string truncate_utf8(const std::string &s, size_t limit) {
  std::string out;
  out.reserve(limit);
  size_t pos = 0;
  while (pos < s.size()) {
    size_t len = utf8_lead_len(static_cast<unsigned char>(s[pos]));
    if (out.size() + len > limit)
      break;
    out.append(s, pos, len);
    pos += len;
  }
  return out;
}

}  // namespace

void LogBuffer::push(uint8_t level, uint32_t timestamp_ms,
                     const std::string &raw) {
  std::string clean;
  clean.reserve(std::min(raw.size(), kLogLineMax * 2));
  for (unsigned char c : raw) {
    if (c == 0)
      continue;  // NUL is dropped
    if (c < 0x20 || c == 0x7F)
      clean.push_back(' ');
    else
      clean.push_back(static_cast<char>(c));
  }
  size_t first = 0;
  size_t last = clean.size();
  while (first < last && clean[first] == ' ')
    ++first;
  while (last > first && clean[last - 1] == ' ')
    --last;
  clean = sanitize_utf8(clean.substr(first, last - first));

  const size_t kVisibleMax = kLogLineMax - 1;
  if (clean.size() > kVisibleMax) {
    // "\xe2\x80\xa6" is the UTF-8 ellipsis (3 bytes).
    const char kEllipsis[] = "\xe2\x80\xa6";
    clean = truncate_utf8(clean, kVisibleMax - 3) + kEllipsis;
  }

  LogLine line{};
  line.level = level;
  line.timestamp_ms = timestamp_ms;
  std::memcpy(line.text, clean.data(), clean.size());
  line.text[clean.size()] = '\0';

  if (count_ < kLogCapacity) {
    lines_[(head_ + count_) % kLogCapacity] = line;
    ++count_;
  } else {
    lines_[head_] = line;
    head_ = (head_ + 1) % kLogCapacity;
  }
  ++generation_;
}

void LogBuffer::clear() {
  head_ = 0;
  count_ = 0;
  ++generation_;
}

bool LogBuffer::at(size_t offset_from_newest, LogLine &out) const {
  if (offset_from_newest >= count_)
    return false;
  size_t idx = (head_ + count_ - 1 - offset_from_newest) % kLogCapacity;
  out = lines_[idx];
  return true;
}

size_t LogBuffer::snapshot(std::vector<LogLine> &out,
                           size_t max_lines) const {
  out.clear();
  size_t n = std::min(count_, max_lines);
  out.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    LogLine line{};
    at(n - 1 - i, line);  // from oldest of the newest n to newest
    out.push_back(line);
  }
  return out.size();
}

}  // namespace adb
