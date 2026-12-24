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
#include "adb_crypto.h"
#include "adb_transport.h"
#include <chrono>
#include <deque>
namespace adb {
class AdbConnection {
  ITransport &t;
  Crypto &key;
  uint32_t local = 0, remote = 0, maxdata = 4096;
  bool ready = false, stream = false;
  std::deque<Bytes> incoming;
  size_t queued_bytes = 0;
  using Deadline = std::chrono::steady_clock::time_point;
  Deadline end;
  int remaining() const;
  void transfer(uint8_t *, size_t, bool);
  void send(const Packet &);
  Packet receive();
  void start(int);

public:
  AdbConnection(ITransport &t, Crypto &k) : t(t), key(k) {}
  void connect(int timeout_ms = 10000);
  void open_stream(const std::string &, int timeout_ms = 5000);
  void write_stream(const Bytes &, int timeout_ms = 5000);
  Bytes read_stream(int timeout_ms = 5000);
  void close_stream(int timeout_ms = 1000);
  bool stream_open() const { return stream; }
};
struct ShellResult {
  std::string stdout_text, stderr_text;
  int exit_code = -1;
};
ShellResult run_shell(AdbConnection &, const std::string &,
                      int timeout_ms = 10000);
} // namespace adb
