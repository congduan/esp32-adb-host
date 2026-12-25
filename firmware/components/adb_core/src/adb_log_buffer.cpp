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
#include <limits>

namespace adb {
namespace {

constexpr char kEllipsis[] = "\xe2\x80\xa6";  // UTF-8 "..." (3 bytes)
constexpr size_t kEllipsisLen = sizeof(kEllipsis) - 1;
constexpr size_t kVisibleMax = kLogLineMax - 1;

// Length of a UTF-8 lead byte, or 1 for a stray continuation/invalid byte.
size_t utf8_lead_len(unsigned char c) {
  if (c >= 0xC2 && c <= 0xDF)
    return 2;
  if (c >= 0xE0 && c <= 0xEF)
    return 3;
  if (c >= 0xF0 && c <= 0xF4)
    return 4;
  return 1;
}

// RFC 3629 validation: rejects overlong encodings (E0 80..9F, F0 80..8F),
// UTF-16 surrogates (ED A0..BF) and code points > U+10FFFF (F4 90..BF).
bool valid_utf8_seq(const char *s, size_t pos, size_t len, size_t total) {
  if (pos + len > total)
    return false;
  if (len == 1)
    return true;  // single ASCII byte, no look-ahead past the slice
  unsigned char lead = static_cast<unsigned char>(s[pos]);
  unsigned char second = static_cast<unsigned char>(s[pos + 1]);
  {
    bool bad_second = false;
    if (lead == 0xE0)
      bad_second = second < 0xA0;
    else if (lead == 0xED)
      bad_second = second > 0x9F;
    else if (lead == 0xF0)
      bad_second = second < 0x90;
    else if (lead == 0xF4)
      bad_second = second > 0x8F;
    if (bad_second || (second & 0xC0) != 0x80)
      return false;
  }
  for (size_t i = 2; i < len; ++i) {
    if ((static_cast<unsigned char>(s[pos + i]) & 0xC0) != 0x80)
      return false;
  }
  return true;
}

// Replace malformed UTF-8 bytes with '?' in place (1:1 byte length), so stored
// text never contains a dangling lead byte or stray continuation byte.
void sanitize_utf8_inplace(char *s, size_t len) {
  size_t pos = 0;
  while (pos < len) {
    unsigned char lead = static_cast<unsigned char>(s[pos]);
    size_t n = utf8_lead_len(lead);
    if (n == 1 && lead >= 0x80) {
      s[pos++] = '?';
      continue;
    }
    if (!valid_utf8_seq(s, pos, n, len)) {
      s[pos++] = '?';
      continue;
    }
    pos += n;
  }
}

// Largest prefix of `len` bytes that stays within `limit` without splitting a
// UTF-8 code point. Input is assumed to be valid UTF-8.
size_t truncate_utf8_len(const char *s, size_t len, size_t limit) {
  size_t pos = 0;
  while (pos < len) {
    size_t n = utf8_lead_len(static_cast<unsigned char>(s[pos]));
    if (pos + n > limit)
      break;
    pos += n;
  }
  return pos;
}

}  // namespace

size_t strip_ansi(const char *raw, size_t len, char *out, size_t out_cap) {
  if (out_cap == 0)
    return 0;
  size_t n = 0;
  for (size_t i = 0; i < len; ++i) {
    if (raw[i] == '\x1b' && i + 1 < len && raw[i + 1] == '[') {
      i += 2;
      while (i < len && !(raw[i] >= '@' && raw[i] <= '~'))
        ++i;
      continue;  // for-loop ++i skips the CSI final byte
    }
    if (n + 1 >= out_cap)
      break;
    out[n++] = raw[i];
  }
  out[n] = '\0';
  return n;
}

size_t parse_log_header(const char *line, size_t len, uint8_t &level,
                        uint32_t &timestamp_ms) {
  if (len < 2)
    return 0;
  uint8_t parsed = 0;
  switch (line[0]) {
  case 'E':
    parsed = 1;
    break;
  case 'W':
    parsed = 2;
    break;
  case 'I':
    parsed = 3;
    break;
  case 'D':
    parsed = 4;
    break;
  case 'V':
    parsed = 5;
    break;
  default:
    return 0;
  }
  if (line[1] != ' ')
    return 0;
  size_t pos = 2;
  if (pos >= len || line[pos] != '(')
    return 0;
  ++pos;
  const size_t digits_start = pos;
  uint32_t value = 0;
  while (pos < len && line[pos] >= '0' && line[pos] <= '9') {
    uint32_t digit = static_cast<uint32_t>(line[pos] - '0');
    const uint32_t kMax = std::numeric_limits<uint32_t>::max();
    if (value > (kMax - digit) / 10)
      value = kMax;
    else
      value = value * 10 + digit;
    ++pos;
  }
  if (pos == digits_start || pos >= len || line[pos] != ')')
    return 0;
  ++pos;
  if (pos < len && line[pos] == ' ')
    ++pos;
  level = parsed;
  timestamp_ms = value;
  return pos;
}

void LogBuffer::push(uint8_t level, uint32_t timestamp_ms, const char *raw,
                     size_t len) {
  LogLine line{};
  line.level = level;
  line.timestamp_ms = timestamp_ms;

  // Trim leading/trailing whitespace, control characters and NULs on the input
  // slice first, so truncation below measures the *trimmed* line length. This
  // matches the previous "sanitize whole string, then trim, then truncate"
  // behavior without any heap allocation.
  auto is_trim = [](unsigned char c) {
    return c == 0 || c <= 0x20 || c == 0x7F;
  };
  size_t begin = 0;
  size_t end = len;
  while (begin < end && is_trim(static_cast<unsigned char>(raw[begin])))
    ++begin;
  while (end > begin && is_trim(static_cast<unsigned char>(raw[end - 1])))
    --end;

  size_t n = 0;
  bool overflow = false;
  for (size_t i = begin; i < end; ++i) {
    unsigned char c = static_cast<unsigned char>(raw[i]);
    if (c == 0)
      continue;  // NUL is dropped
    if (n < kVisibleMax) {
      line.text[n++] = (c < 0x20 || c == 0x7F) ? ' ' : static_cast<char>(c);
    } else {
      overflow = true;
      break;
    }
  }
  line.text[n] = '\0';

  sanitize_utf8_inplace(line.text, n);
  if (overflow) {
    const size_t cut = truncate_utf8_len(line.text, n, kVisibleMax - kEllipsisLen);
    line.text[cut] = '\0';
    std::memcpy(line.text + cut, kEllipsis, kEllipsisLen);
    line.text[cut + kEllipsisLen] = '\0';
  }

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
