// Ported from packages/modules/adb/adb.cpp (AOSP, Apache-2.0).
/*
 * Copyright (C) 2007 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include "adb_protocol.h"
#include <stdexcept>
namespace adb {
uint32_t checksum(const Bytes &b) {
  uint32_t s = 0;
  for (auto v : b)
    s += v;
  return s;
}
Bytes encode(const Packet &p) {
  if (p.data.size() > MAX_PAYLOAD)
    throw std::length_error("ADB payload");
  Bytes b(24 + p.data.size());
  uint32_t h[] = {p.command,        p.arg0,
                  p.arg1,           uint32_t(p.data.size()),
                  checksum(p.data), p.command ^ 0xffffffff};
  for (int i = 0; i < 6; i++)
    put32(b.data() + i * 4, h[i]);
  std::copy(p.data.begin(), p.data.end(), b.begin() + 24);
  return b;
}
bool decode(const Bytes &b, Packet &p, bool verify_checksum) {
  if (b.size() < 24)
    return false;
  auto n = get32(b.data() + 12);
  if (n > MAX_PAYLOAD || b.size() != 24 + n ||
      get32(b.data() + 20) != (get32(b.data()) ^ 0xffffffff))
    return false;
  Packet q{get32(b.data()), get32(b.data() + 4), get32(b.data() + 8),
           Bytes(b.begin() + 24, b.end())};
  if (verify_checksum && checksum(q.data) != get32(b.data() + 16))
    return false;
  p = std::move(q);
  return true;
}
} // namespace adb
