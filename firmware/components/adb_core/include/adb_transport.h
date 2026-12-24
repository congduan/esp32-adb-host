// Ported from packages/modules/adb/adb_io.h (AOSP, Apache-2.0).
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
#pragma once
#include <cstddef>
#include <cstdint>
namespace adb {
class ITransport {
public:
  virtual ~ITransport() = default;
  virtual bool open() = 0;
  virtual bool upgrade_tls(int timeout_ms) { (void)timeout_ms; return false; }
  virtual void close() = 0;
  virtual int read(uint8_t *, size_t, int) = 0;
  virtual int write(const uint8_t *, size_t, int) = 0;
  virtual bool is_connected() const = 0;
};
} // namespace adb
