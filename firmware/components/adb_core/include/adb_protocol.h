// Ported from packages/modules/adb/adb.h (AOSP, Apache-2.0).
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
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
namespace adb {
constexpr uint32_t A_SYNC = 0x434e5953, A_CNXN = 0x4e584e43,
                   A_OPEN = 0x4e45504f, A_OKAY = 0x59414b4f,
                   A_CLSE = 0x45534c43, A_WRTE = 0x45545257,
                   A_AUTH = 0x48545541, A_STLS = 0x534C5453;
constexpr uint32_t kStlsVersion = 0x01000000;
constexpr uint32_t AUTH_TOKEN = 1, AUTH_SIGNATURE = 2, AUTH_RSAPUBLICKEY = 3,
                   VERSION = 0x01000001;
constexpr size_t MAX_PAYLOAD = 1024 * 1024;
using Bytes = std::vector<uint8_t>;
inline uint32_t get32(const uint8_t *p) {
  return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
         uint32_t(p[3]) << 24;
}
inline void put32(uint8_t *p, uint32_t n) {
  for (int i = 0; i < 4; ++i)
    p[i] = n >> (8 * i);
}
struct PacketHeader {
  uint32_t command, arg0, arg1, data_length, data_check, magic;
};
static_assert(sizeof(PacketHeader) == 24);
struct Packet {
  uint32_t command = 0, arg0 = 0, arg1 = 0;
  Bytes data;
};
uint32_t checksum(const Bytes &);
Bytes encode(const Packet &);
bool decode(const Bytes &, Packet &, bool verify_checksum = true);
} // namespace adb
