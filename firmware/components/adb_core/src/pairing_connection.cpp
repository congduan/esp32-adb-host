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
#include "pairing_connection.h"
#include "spake2.h"
#include <cstring>

namespace adb {

PairingConnection::PairingConnection(Role role, const std::string &password,
                                     const uint8_t *exported_key,
                                     size_t exported_key_len,
                                     uint8_t peer_info_type,
                                     const std::string &peer_info_data)
    : role_(role), password_(password), peer_info_type_(peer_info_type),
      peer_info_data_(peer_info_data) {
  if (!exported_key || exported_key_len != kExportedKeySize ||
      peer_info_data_.size() > kPeerInfoSize - 1) {
    valid_ = false;
  } else {
    memcpy(exported_key_, exported_key, kExportedKeySize);
  }
}

bool PairingConnection::read_exact(ITransport &transport, uint8_t *buf,
                                   size_t len, int timeout_ms,
                                   std::string &error) {
  size_t done = 0;
  while (done < len) {
    int n = transport.read(buf + done, len - done, timeout_ms);
    if (n == 0) {
      error = "read timeout";
      return false;
    }
    if (n < 0 || size_t(n) > len - done) {
      error = "read failed";
      return false;
    }
    done += size_t(n);
  }
  return true;
}

bool PairingConnection::write_all(ITransport &transport, const uint8_t *buf,
                                  size_t len, int timeout_ms,
                                  std::string &error) {
  size_t done = 0;
  while (done < len) {
    int n = transport.write(buf + done, len - done, timeout_ms);
    if (n == 0) {
      error = "write timeout";
      return false;
    }
    if (n < 0 || size_t(n) > len - done) {
      error = "write failed";
      return false;
    }
    done += size_t(n);
  }
  return true;
}

bool PairingConnection::write_packet(ITransport &transport, uint8_t type,
                                     const uint8_t *payload, size_t len,
                                     int timeout_ms, std::string &error) {
  uint8_t header[6];
  header[0] = kHeaderVersion;
  header[1] = type;
  header[2] = uint8_t(len >> 24);
  header[3] = uint8_t(len >> 16);
  header[4] = uint8_t(len >> 8);
  header[5] = uint8_t(len);
  if (!write_all(transport, header, sizeof(header), timeout_ms, error))
    return false;
  if (len && !write_all(transport, payload, len, timeout_ms, error))
    return false;
  return true;
}

bool PairingConnection::read_header(ITransport &transport, Header &header,
                                    int timeout_ms, std::string &error) {
  uint8_t buf[6];
  if (!read_exact(transport, buf, sizeof(buf), timeout_ms, error))
    return false;
  header.version = buf[0];
  if (header.version != kHeaderVersion) {
    error = "invalid header version";
    return false;
  }
  header.type = buf[1];
  if (header.type != kTypeSpake2Msg && header.type != kTypePeerInfo) {
    error = "unknown packet type";
    return false;
  }
  header.payload_len = uint32_t(buf[2]) << 24 | uint32_t(buf[3]) << 16 |
                       uint32_t(buf[4]) << 8 | uint32_t(buf[5]);
  if (header.payload_len == 0 || header.payload_len > kMaxPayloadSize) {
    error = "invalid payload length";
    return false;
  }
  return true;
}

bool PairingConnection::read_payload(ITransport &transport, const Header &header,
                                     std::vector<uint8_t> &out,
                                     int timeout_ms, std::string &error) {
  out.resize(header.payload_len);
  return read_exact(transport, out.data(), out.size(), timeout_ms, error);
}

PairingResult PairingConnection::do_exchange_msgs(ITransport &transport,
                                                  PairingAuth &auth,
                                                  int timeout_ms) {
  PairingResult res;
  const Bytes &msg = auth.msg();
  if (msg.size() != Spake2::kMsgSize) {
    res.error = "spake2 msg generation failed";
    return res;
  }
  std::string error;
  if (!write_packet(transport, kTypeSpake2Msg, msg.data(), msg.size(),
                    timeout_ms, error)) {
    res.error = error;
    return res;
  }

  Header header;
  if (!read_header(transport, header, timeout_ms, error)) {
    res.error = error;
    return res;
  }
  if (header.type != kTypeSpake2Msg) {
    res.error = "unexpected packet type";
    return res;
  }
  std::vector<uint8_t> their_msg;
  if (!read_payload(transport, header, their_msg, timeout_ms, error)) {
    res.error = error;
    return res;
  }
  if (!auth.init_cipher(their_msg)) {
    res.error = "spake2 init failed";
    return res;
  }
  res.ok = true;
  return res;
}

PairingResult PairingConnection::do_exchange_peer_info(ITransport &transport,
                                                       PairingAuth &auth,
                                                       int timeout_ms) {
  PairingResult res;
  std::vector<uint8_t> info(kPeerInfoSize, 0);
  info[0] = peer_info_type_;
  if (!peer_info_data_.empty())
    memcpy(info.data() + 1, peer_info_data_.data(), peer_info_data_.size());

  Bytes encrypted;
  if (!auth.encrypt(info.data(), info.size(), encrypted)) {
    res.error = "encrypt failed";
    return res;
  }

  std::string error;
  if (!write_packet(transport, kTypePeerInfo, encrypted.data(),
                    encrypted.size(), timeout_ms, error)) {
    res.error = error;
    return res;
  }

  Header header;
  if (!read_header(transport, header, timeout_ms, error)) {
    res.error = error;
    return res;
  }
  if (header.type != kTypePeerInfo) {
    res.error = "unexpected packet type";
    return res;
  }
  std::vector<uint8_t> their_encrypted;
  if (!read_payload(transport, header, their_encrypted, timeout_ms, error)) {
    res.error = error;
    return res;
  }
  Bytes decrypted;
  if (!auth.decrypt(their_encrypted.data(), their_encrypted.size(),
                    decrypted)) {
    res.error = "decrypt failed";
    return res;
  }
  if (decrypted.size() != kPeerInfoSize) {
    res.error = "peer info size mismatch";
    return res;
  }

  res.peer_type = decrypted[0];
  size_t n = 0;
  while (n < kPeerInfoSize - 1 && decrypted[1 + n] != 0)
    ++n;
  res.peer_data.assign(reinterpret_cast<const char *>(decrypted.data() + 1), n);
  res.ok = true;
  return res;
}

PairingResult PairingConnection::run(ITransport &transport, int timeout_ms) {
  PairingResult res;
  if (!valid_) {
    res.error = "invalid pairing configuration";
    return res;
  }

  Bytes pswd(password_.begin(), password_.end());
  pswd.insert(pswd.end(), exported_key_,
              exported_key_ + kExportedKeySize);
  PairingAuth auth(role_ == Role::Client ? PairingAuth::Role::Client
                                         : PairingAuth::Role::Server,
                   pswd);

  State state = State::Ready;
  if (state == State::Ready)
    state = State::ExchangingMsgs;
  for (;;) {
    if (state == State::ExchangingMsgs) {
      PairingResult step = do_exchange_msgs(transport, auth, timeout_ms);
      if (!step.ok)
        return step;
      state = State::ExchangingPeerInfo;
    } else if (state == State::ExchangingPeerInfo) {
      PairingResult step = do_exchange_peer_info(transport, auth, timeout_ms);
      state = State::Stopped;
      return step;
    } else {
      res.error = "invalid pairing state";
      return res;
    }
  }
}

} // namespace adb
