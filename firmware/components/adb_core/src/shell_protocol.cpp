// Ported from packages/modules/adb/shell_protocol.h (AOSP, Apache-2.0).
/*
 * Copyright (C) 2015 The Android Open Source Project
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
#include "shell_protocol.h"
#include <stdexcept>
namespace adb {
Bytes encode_shell(const ShellFrame &p) {
  if (p.id > 5 || p.data.size() > MAX_PAYLOAD)
    throw std::invalid_argument("shell frame");
  Bytes b(5 + p.data.size());
  b[0] = p.id;
  put32(b.data() + 1, p.data.size());
  std::copy(p.data.begin(), p.data.end(), b.begin() + 5);
  return b;
}
bool decode_shell(Bytes &b, ShellFrame &p) {
  if (b.size() < 5)
    return false;
  auto n = get32(b.data() + 1);
  if (b[0] > 5 || n > MAX_PAYLOAD)
    throw std::invalid_argument("shell frame");
  if (b.size() < 5 + n)
    return false;
  p = {b[0], Bytes(b.begin() + 5, b.begin() + 5 + n)};
  b.erase(b.begin(), b.begin() + 5 + n);
  return true;
}
} // namespace adb
