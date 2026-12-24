// Ported from packages/modules/adb/file_sync_protocol.h (AOSP, Apache-2.0).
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
#include "adb_protocol.h"
#include <string>
namespace adb {
constexpr uint32_t STAT = 0x54415453, SEND = 0x444e4553, RECV = 0x56434552,
                   DATA = 0x41544144, DONE = 0x454e4f44, OKAY = 0x59414b4f,
                   FAIL = 0x4c494146;
// Request/data/status envelope. STAT replies have their own 16-byte layout.
struct SyncFrame {
  uint32_t id;
  uint32_t value;
  Bytes data;
};
Bytes encode_sync(const SyncFrame &);
bool decode_sync(Bytes &, SyncFrame &);
} // namespace adb

namespace adb {
class AdbConnection;
// M1 service request builders; file streaming is intentionally left to M4.
void begin_push(AdbConnection &, const std::string &path, uint32_t mode = 0644);
void begin_pull(AdbConnection &, const std::string &path);
} // namespace adb
