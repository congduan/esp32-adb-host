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
#include "adb_connection.h"
#include "adb_features.h"
#include "shell_protocol.h"
#include <algorithm>
#include <stdexcept>
namespace adb {
void AdbConnection::start(int ms) {
  end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
}
int AdbConnection::remaining() const {
  auto n = std::chrono::duration_cast<std::chrono::milliseconds>(
               end - std::chrono::steady_clock::now())
               .count();
  if (n <= 0)
    throw std::runtime_error("ADB timeout");
  return int(n);
}
void AdbConnection::transfer(uint8_t *b, size_t n, bool wr) {
  static constexpr int kAuthSliceMs = 250;
  const bool slicing = auth_slice && !wr;
  while (n) {
    if (slicing && cancel_requested()) {
      ready = stream = false;
      device_banner = BannerInfo{};
      maxdata = kMaxDataV1;
      awaiting_auth = false;
      auth_slice = false;
      t.close();
      throw std::runtime_error("ADB authorization cancelled: 已取消等待授权");
    }
    int wait_ms;
    if (slicing) {
      auto d = std::chrono::duration_cast<std::chrono::milliseconds>(
                   end - std::chrono::steady_clock::now())
                   .count();
      if (d <= 0) {
        ready = stream = false;
        device_banner = BannerInfo{};
        maxdata = kMaxDataV1;
        awaiting_auth = false;
        auth_slice = false;
        t.close();
        throw std::runtime_error(
            "ADB authorization timeout: 等待手机确认授权超时");
      }
      wait_ms = int(d);
    } else {
      wait_ms = remaining();
    }
    int slice = wait_ms;
    if (slicing && slice > kAuthSliceMs)
      slice = kAuthSliceMs;
    if (slice <= 0)
      slice = 1;
    int r = wr ? t.write(b, n, slice) : t.read(b, n, slice);
    if (r == 0 && slicing)
      continue;
    if (r <= 0 || size_t(r) > n) {
      ready = stream = false;
      device_banner = BannerInfo{};
      maxdata = kMaxDataV1;
      t.close();
      if (slicing && cancel_requested()) {
        awaiting_auth = false;
        auth_slice = false;
        throw std::runtime_error(
            "ADB authorization cancelled: 已取消等待授权");
      }
      awaiting_auth = false;
      auth_slice = false;
      throw std::runtime_error("ADB transport timeout/closed");
    }
    b += r;
    n -= r;
  }
}
void AdbConnection::send(const Packet &p) {
  auto b = encode(p);
  // Keep USB header and payload transfers distinct; TCP preserves the same
  // bytes.
  transfer(b.data(), 24, true);
  if (b.size() > 24)
    transfer(b.data() + 24, b.size() - 24, true);
}
Packet AdbConnection::receive() {
  Bytes b(24);
  transfer(b.data(), 24, false);
  auto n = get32(b.data() + 12);
  // Our A_CNXN advertises kMaxDataV2 as the receive budget; align with AOSP
  // check_header(), which rejects data_length > the peer's max_payload.
  if (n > kMaxDataV2 || get32(b.data() + 20) != (get32(b.data()) ^ 0xffffffff))
    throw std::runtime_error("ADB invalid header");
  b.resize(24 + n);
  if (n)
    transfer(b.data() + 24, n, false);
  Packet p;
  // Version 0x01000001 permits peers to omit checksums. Nonzero checksums
  // remain validated; the standalone codec defaults to strict validation.
  if (!decode(b, p, get32(b.data() + 16) != 0))
    throw std::runtime_error("ADB invalid packet");
  return p;
}
int AdbConnection::auth_wait_remaining_ms() const {
  if (!awaiting_auth)
    return 0;
  auto d = std::chrono::duration_cast<std::chrono::milliseconds>(
               end - std::chrono::steady_clock::now())
               .count();
  return d > 0 ? int(d) : 0;
}
void AdbConnection::connect(int ms, int auth_ms) {
  start(ms);
  ready = stream = false;
  awaiting_auth = false;
  auth_slice = false;
  device_banner = BannerInfo{};
  maxdata = kMaxDataV1;
  incoming.clear();
  queued_bytes = 0;
  struct ConnectGuard {
    bool &awaiting;
    bool &slice;
    bool &ready;
    bool &stream;
    uint32_t &maxdata;
    BannerInfo &banner;
    ITransport &t;
    bool ok = false;
    ~ConnectGuard() {
      if (!ok) {
        ready = false;
        stream = false;
        awaiting = false;
        slice = false;
        maxdata = kMaxDataV1;
        banner = BannerInfo{};
        t.close();
      }
    }
  } guard{awaiting_auth, auth_slice, ready, stream, maxdata, device_banner, t};
  if (!t.open())
    throw std::runtime_error("ADB open failed");
  std::string banner = host_banner();
  Bytes b(banner.begin(), banner.end());
  b.push_back(0);
  if (b.size() > kMaxBannerLen)
    throw std::runtime_error("host banner too long");
  send({A_CNXN, VERSION, kMaxDataV2, b});
  bool signed_once = false;
  bool pubkey_sent = false;
  bool tls = false;
  for (;;) {
    if (awaiting_auth && cancel_requested()) {
      ready = stream = false;
      device_banner = BannerInfo{};
      awaiting_auth = false;
      auth_slice = false;
      t.close();
      throw std::runtime_error("ADB authorization cancelled: 已取消等待授权");
    }
    auto p = receive();
    if (p.command == A_STLS) {
      if (tls || signed_once || pubkey_sent || p.arg0 != kStlsVersion ||
          p.arg1 || !p.data.empty()) {
        t.close();
        throw std::runtime_error("ADB invalid/repeated STLS");
      }
      send({A_STLS, kStlsVersion, 0, {}});
      if (!t.upgrade_tls(remaining())) {
        t.close();
        throw std::runtime_error("ADB STARTTLS upgrade failed");
      }
      tls = true;
      continue;
    }
    if (tls && p.command == A_AUTH) {
      t.close();
      throw std::runtime_error("ADB protocol error: AUTH after STARTTLS");
    }
    if (p.command == A_CNXN) {
      if (!p.arg1)
        throw std::runtime_error("invalid maxdata");
      if (awaiting_auth && cancel_requested()) {
        throw std::runtime_error(
            "ADB authorization cancelled: 已取消等待授权");
      }
      // Only the first kMaxBannerLen bytes can be parsed, so bound the NUL
      // search too instead of scanning up to MAX_PAYLOAD.
      auto banner_end = p.data.begin() +
                        std::min<size_t>(p.data.size(), kMaxBannerLen);
      auto nul = std::find(p.data.begin(), banner_end, 0);
      size_t len = size_t(nul - p.data.begin());
      device_banner =
          parse_banner(std::string(p.data.begin(), p.data.begin() + len));
      // Dual-track: only shell_v2 devices may exceed the ADB v1 4 KiB limit;
      // every peer is capped at our 64 KiB budget regardless of its arg1.
      uint32_t peer_max = std::min<uint32_t>(p.arg1, kMaxDataV2);
      maxdata =
          device_shell_v2() ? peer_max : std::min<uint32_t>(peer_max, kMaxDataV1);
      awaiting_auth = false;
      auth_slice = false;
      ready = true;
      emit(HandshakeEvent::Connected);
      guard.ok = true;
      return;
    }
    if (p.command != A_AUTH || p.arg0 != AUTH_TOKEN || p.data.size() != 20)
      throw std::runtime_error("unexpected handshake");
    emit(HandshakeEvent::Token);
    if (!signed_once) {
      send({A_AUTH, AUTH_SIGNATURE, 0, key.adb_sign_token(p.data)});
      signed_once = true;
      emit(HandshakeEvent::SignatureSent);
    } else if (!pubkey_sent) {
      auto pub = key.encode_adb_public_key();
      Bytes data(pub.begin(), pub.end());
      data.push_back(0);
      send({A_AUTH, AUTH_RSAPUBLICKEY, 0, data});
      pubkey_sent = true;
      awaiting_auth = true;
      auth_slice = true;
      start(auth_ms > 0 ? auth_ms : kAuthWaitMs);
      emit(HandshakeEvent::PublicKeySent);
      emit(HandshakeEvent::AwaitingAuthorization);
    } else {
      ready = stream = false;
      device_banner = BannerInfo{};
      awaiting_auth = false;
      auth_slice = false;
      t.close();
      throw std::runtime_error(
          "ADB authorization denied: 手机端拒绝或未确认授权");
    }
  }
}
void AdbConnection::disconnect() {
  try {
    if (stream)
      close_stream(500);
  } catch (...) {
    stream = false;
  }
  ready = false;
  stream = false;
  awaiting_auth = false;
  auth_slice = false;
  device_banner = BannerInfo{};
  maxdata = kMaxDataV1;
  incoming.clear();
  queued_bytes = 0;
  t.close();
}
void AdbConnection::open_stream(const std::string &s, int ms) {
  start(ms);
  if (!ready || stream || s.size() + 1 > maxdata ||
      s.find('\0') != std::string::npos)
    throw std::runtime_error("invalid stream open");
  ++local;
  Bytes b(s.begin(), s.end());
  b.push_back(0);
  send({A_OPEN, local, 0, b});
  auto p = receive();
  if (p.command != A_OKAY || p.arg1 != local || !p.arg0)
    throw std::runtime_error("stream refused");
  remote = p.arg0;
  stream = true;
}
void AdbConnection::write_stream(const Bytes &b, int ms) {
  start(ms);
  if (!stream)
    throw std::runtime_error("stream closed");
  for (size_t off = 0; off < b.size();) {
    size_t n = std::min(size_t(maxdata), b.size() - off);
    send({A_WRTE, local, remote, Bytes(b.begin() + off, b.begin() + off + n)});
    for (;;) {
      auto p = receive();
      if (p.arg0 != remote || p.arg1 != local)
        throw std::runtime_error("stream ID mismatch");
      if (p.command == A_OKAY)
        break;
      if (p.command == A_CLSE) {
        send({A_CLSE, local, remote, {}});
        stream = false;
        throw std::runtime_error("peer closed during write");
      }
      if (p.command != A_WRTE || queued_bytes + p.data.size() > MAX_PAYLOAD)
        throw std::runtime_error("unexpected packet or receive queue limit");
      send({A_OKAY, local, remote, {}});
      queued_bytes += p.data.size();
      incoming.push_back(std::move(p.data));
    }
    off += n;
  }
}
Bytes AdbConnection::read_stream(int ms) {
  start(ms);
  if (!incoming.empty()) {
    Bytes data = std::move(incoming.front());
    incoming.pop_front();
    queued_bytes -= data.size();
    return data;
  }
  if (!stream)
    return {};
  auto p = receive();
  if (p.arg0 != remote || p.arg1 != local)
    throw std::runtime_error("stream ID mismatch");
  if (p.command == A_CLSE) {
    send({A_CLSE, local, remote, {}});
    stream = false;
    return {};
  }
  if (p.command != A_WRTE)
    throw std::runtime_error("unexpected stream packet");
  send({A_OKAY, local, remote, {}});
  return p.data;
}
void AdbConnection::close_stream(int ms) {
  start(ms);
  if (stream) {
    send({A_CLSE, local, remote, {}});
    stream = false;
    incoming.clear();
    queued_bytes = 0;
    for (;;) {
      auto p = receive();
      if (p.arg0 != remote || p.arg1 != local)
        throw std::runtime_error("stream ID mismatch on close");
      if (p.command == A_CLSE)
        break;
      if (p.command == A_WRTE)
        send({A_OKAY, local, remote, {}});
      else if (p.command != A_OKAY)
        throw std::runtime_error("invalid close response");
    }
  }
}
ShellResult run_shell(AdbConnection &c, const std::string &cmd, int ms) {
  auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  auto remaining = [&]() {
    auto n = std::chrono::duration_cast<std::chrono::milliseconds>(
                 end - std::chrono::steady_clock::now())
                 .count();
    if (n <= 0)
      throw std::runtime_error("shell timeout");
    return int(n);
  };
  // AOSP commandline.cpp only uses raw shell type and the shell v2 service
  // when the device advertises shell_v2; otherwise it falls back to "shell:".
  const bool v2 = c.device_shell_v2();
  c.open_stream((v2 ? "shell,v2,raw:" : "shell:") + cmd, remaining());
  ShellResult out;
  try {
    Bytes pending;
    while (c.stream_open()) {
      auto b = c.read_stream(remaining());
      if (v2) {
        pending.insert(pending.end(), b.begin(), b.end());
        ShellFrame f;
        while (decode_shell(pending, f)) {
          if (f.id == 1)
            out.stdout_text.append(f.data.begin(), f.data.end());
          else if (f.id == 2)
            out.stderr_text.append(f.data.begin(), f.data.end());
          else if (f.id == 3) {
            if (f.data.size() != 1)
              throw std::runtime_error("invalid exit status");
            out.exit_code = f.data[0];
            out.exit_known = true;
          }
        }
        if (out.stdout_text.size() + out.stderr_text.size() > MAX_PAYLOAD)
          throw std::runtime_error("shell output limit");
      } else {
        // Plain "shell:" carries raw PTY bytes: stdout and stderr are merged
        // and no exit status is available.
        out.stdout_text.append(b.begin(), b.end());
        if (out.stdout_text.size() > MAX_PAYLOAD)
          throw std::runtime_error("shell output limit");
      }
    }
    if (v2 && (!pending.empty() || !out.exit_known))
      throw std::runtime_error("truncated shell response");
  } catch (...) {
    if (c.stream_open()) {
      try {
        c.close_stream(200);
      } catch (...) {
      }
    }
    throw;
  }
  return out;
}
} // namespace adb
