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
#include "sync_protocol.h"
#include <stdexcept>
namespace adb {
static bool payload(uint32_t id) {
  return id == STAT || id == SEND || id == RECV || id == DATA || id == FAIL;
}
static bool valid(uint32_t id) {
  return payload(id) || id == DONE || id == OKAY;
}
Bytes encode_sync(const SyncFrame &p) {
  if (!valid(p.id) || p.data.size() > 65536 ||
      (!payload(p.id) && !p.data.empty()))
    throw std::invalid_argument("sync frame");
  Bytes b(8 + p.data.size());
  put32(b.data(), p.id);
  put32(b.data() + 4, payload(p.id) ? p.data.size() : p.value);
  std::copy(p.data.begin(), p.data.end(), b.begin() + 8);
  return b;
}
bool decode_sync(Bytes &b, SyncFrame &p) {
  if (b.size() < 8)
    return false;
  auto id = get32(b.data()), v = get32(b.data() + 4);
  if (!valid(id) || (payload(id) && v > 65536))
    throw std::invalid_argument("sync frame");
  size_t n = payload(id) ? v : 0;
  if (b.size() < 8 + n)
    return false;
  p = {id, v, Bytes(b.begin() + 8, b.begin() + 8 + n)};
  b.erase(b.begin(), b.begin() + 8 + n);
  return true;
}
} // namespace adb

#include "adb_connection.h"
namespace adb {
static void request(AdbConnection &c, uint32_t id, const std::string &path) {
  if (path.empty() || path.size() > 1024 ||
      path.find('\0') != std::string::npos)
    throw std::invalid_argument("sync path");
  c.open_stream("sync:");
  c.write_stream(encode_sync({id, 0, Bytes(path.begin(), path.end())}));
}
void begin_push(AdbConnection &c, const std::string &path, uint32_t mode) {
  request(c, SEND, path + "," + std::to_string(mode));
}
void begin_pull(AdbConnection &c, const std::string &path) {
  request(c, RECV, path);
}
} // namespace adb
