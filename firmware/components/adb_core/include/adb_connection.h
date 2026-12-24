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
#include "adb_features.h"
#include "adb_transport.h"
#include <chrono>
#include <deque>
namespace adb {
// Default window to wait for the user to accept the USB debugging prompt after
// the host sends AUTH_RSAPUBLICKEY.
constexpr int kAuthWaitMs = 60000;
// Host advertises 64 KiB in A_CNXN arg1 (capped by our peer receive budget).
// The A_CNXN banner text itself stays <= 4096 B (AOSP MAX_PAYLOAD_V1) because
// the peer's packet limit is not known yet at connect time.
// Dual-track effective maxdata after the device A_CNXN
// (peer_max = min(device arg1, kMaxDataV2)):
//   - device banner advertises shell_v2 -> peer_max
//   - otherwise (including unparseable features) -> min(peer_max, kMaxDataV1)
// Rationale: AOSP atransport::update_version() converges to min(payload,
// MAX_PAYLOAD), and pre-shell_v2 devices are kept at the v1 4 KiB limit.
constexpr uint32_t kMaxDataV1 = 4096;
constexpr uint32_t kMaxDataV2 = 64 * 1024;
enum class HandshakeEvent {
  Token,                 // device requested authentication
  SignatureSent,         // host answered with an RSA signature
  PublicKeySent,         // host sent its public key; device should show consent UI
  AwaitingAuthorization, // host is now waiting for the user to confirm consent
  Connected,             // device accepted the connection (A_CNXN)
};
using HandshakeCallback = void (*)(void *, HandshakeEvent);
class AdbConnection {
  ITransport &t;
  Crypto &key;
  uint32_t local = 0, remote = 0, maxdata = kMaxDataV1;
  bool ready = false, stream = false;
  BannerInfo device_banner; // worker-only, populated from the device A_CNXN
  std::deque<Bytes> incoming;
  size_t queued_bytes = 0;
  HandshakeCallback event_cb = nullptr;
  void *event_ctx = nullptr;
  bool (*cancel_cb)(void *) = nullptr;
  void *cancel_ctx = nullptr;
  bool awaiting_auth = false;
  bool auth_slice = false;
  using Deadline = std::chrono::steady_clock::time_point;
  Deadline end;
  int remaining() const;
  bool cancel_requested() const { return cancel_cb && cancel_cb(cancel_ctx); }
  void transfer(uint8_t *, size_t, bool);
  void send(const Packet &);
  Packet receive();
  void start(int);
  void emit(HandshakeEvent ev) const {
    if (event_cb)
      event_cb(event_ctx, ev);
  }

public:
  AdbConnection(ITransport &t, Crypto &k) : t(t), key(k) {}
  void set_event_callback(HandshakeCallback cb, void *ctx = nullptr) {
    event_cb = cb;
    event_ctx = ctx;
  }
  // auth_wait_ms <= 0 uses kAuthWaitMs. The authorization window starts after
  // AUTH_RSAPUBLICKEY is sent, independent of timeout_ms.
  void connect(int timeout_ms = 10000, int auth_wait_ms = 0);
  void set_cancel_check(bool (*cb)(void *) = nullptr, void *ctx = nullptr) {
    cancel_cb = cb;
    cancel_ctx = ctx;
  }
  void disconnect();
  bool is_ready() const { return ready; }
  bool awaiting_authorization() const { return awaiting_auth; }
  int auth_wait_remaining_ms() const;
  // Device capabilities from the last A_CNXN banner; only accessed by the
  // worker thread that owns the connection.
  const BannerInfo &device_info() const { return device_banner; }
  bool device_has_feature(const char *name) const {
    return has_feature(device_banner, name);
  }
  bool device_shell_v2() const {
    return device_has_feature(kFeatureShellV2);
  }
  // Effective negotiated maxdata (payload cap for A_WRTE / A_OPEN), at most
  // kMaxDataV2 and governed by the dual-track rule documented above. Only
  // accessed by the worker thread that owns the connection.
  uint32_t effective_maxdata() const { return maxdata; }
  void open_stream(const std::string &, int timeout_ms = 5000);
  void write_stream(const Bytes &, int timeout_ms = 5000);
  Bytes read_stream(int timeout_ms = 5000);
  void close_stream(int timeout_ms = 1000);
  bool stream_open() const { return stream; }
};
struct ShellResult {
  std::string stdout_text, stderr_text;
  int exit_code = -1;
  // False in plain "shell:" mode where the device sends no exit frame.
  bool exit_known = false;
};
ShellResult run_shell(AdbConnection &, const std::string &,
                      int timeout_ms = 10000);
} // namespace adb
