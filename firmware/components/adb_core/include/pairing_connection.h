// Ported from packages/modules/adb/pairing_connection/pairing_connection.cpp (AOSP, Apache-2.0).
/*
 * Copyright (C) 2020 The Android Open Source Project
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
#include "adb_transport.h"
#include "pairing_auth.h"
#include <cstddef>
#include <cstdint>
#include <string>

namespace adb {

struct PairingResult {
  bool ok = false;
  uint8_t peer_type = 0;
  std::string peer_data;
  std::string error;
};

// Blocking pairing protocol state machine (SPAKE2 message exchange followed by
// encrypted PeerInfo exchange) over an ITransport. The 64-byte TLS exported
// key material is appended to the pairing password before SPAKE2 runs, exactly
// like AOSP's PairingConnectionCtx::SetupTlsConnection(). In M3a the caller
// supplies a fixed 64-byte value for host tests; M3b will pass the value
// exported from the TLS 1.3 session with label "adb-label".
class PairingConnection {
public:
  enum class Role {
    Client,
    Server,
  };

  static constexpr size_t kPeerInfoSize = 8192;
  static constexpr size_t kMaxPayloadSize = kPeerInfoSize * 2;
  static constexpr size_t kExportedKeySize = 64;
  static constexpr uint8_t kHeaderVersion = 1;
  static constexpr uint8_t kTypeSpake2Msg = 0;
  static constexpr uint8_t kTypePeerInfo = 1;

  PairingConnection(Role role, const std::string &password,
                    const uint8_t *exported_key, size_t exported_key_len,
                    uint8_t peer_info_type, const std::string &peer_info_data);

  PairingResult run(ITransport &transport, int timeout_ms = 10000);

private:
  enum class State { Ready, ExchangingMsgs, ExchangingPeerInfo, Stopped };

  struct Header {
    uint8_t version = 0;
    uint8_t type = 0;
    uint32_t payload_len = 0;
  };

  bool read_exact(ITransport &transport, uint8_t *buf, size_t len,
                  int timeout_ms, std::string &error);
  bool write_all(ITransport &transport, const uint8_t *buf, size_t len,
                 int timeout_ms, std::string &error);
  bool write_packet(ITransport &transport, uint8_t type, const uint8_t *payload,
                    size_t len, int timeout_ms, std::string &error);
  bool read_header(ITransport &transport, Header &header, int timeout_ms,
                   std::string &error);
  bool read_payload(ITransport &transport, const Header &header,
                    std::vector<uint8_t> &out, int timeout_ms,
                    std::string &error);
  PairingResult do_exchange_msgs(ITransport &transport, PairingAuth &auth,
                                 int timeout_ms);
  PairingResult do_exchange_peer_info(ITransport &transport, PairingAuth &auth,
                                      int timeout_ms);

  Role role_;
  std::string password_;
  bool valid_ = true;
  uint8_t exported_key_[kExportedKeySize] = {};
  uint8_t peer_info_type_ = 0;
  std::string peer_info_data_;
};

} // namespace adb
