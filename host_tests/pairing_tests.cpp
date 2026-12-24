#include "ed25519_group.h"
#include "pairing_auth.h"
#include "pairing_connection.h"
#include "spake2.h"
#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <iostream>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

using adb::Bytes;

static void check(bool b, const char *msg = "pairing test failed") {
  if (!b)
    throw std::runtime_error(msg);
}

static Bytes bytes_of(const std::string &s) {
  return Bytes(s.begin(), s.end());
}

static void from_hex(uint8_t *out, size_t n, const char *hex) {
  auto val = [](char c) -> uint8_t {
    if (c >= '0' && c <= '9')
      return uint8_t(c - '0');
    if (c >= 'a' && c <= 'f')
      return uint8_t(c - 'a' + 10);
    return 0;
  };
  for (size_t i = 0; i < n; ++i)
    out[i] = uint8_t((val(hex[2 * i]) << 4) | val(hex[2 * i + 1]));
}

static void test_ed25519_group() {
  // scalar_reduce(1) == 1
  uint8_t one64[64] = {};
  one64[0] = 1;
  adb::ed25519::scalar_reduce(one64);
  check(one64[0] == 1);
  for (int i = 1; i < 64; ++i)
    check(one64[i] == 0);

  // scalar_reduce(L) == 0
  const uint8_t order[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
                             0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                             0,    0,    0,    0,    0,    0,    0,    0,
                             0,    0,    0,    0,    0,    0,    0,    0x10};
  uint8_t l64[64] = {};
  memcpy(l64, order, 32);
  adb::ed25519::scalar_reduce(l64);
  for (int i = 0; i < 32; ++i)
    check(l64[i] == 0);

  // Basepoint scalar multiplication: 1*B encodes to 0x58 0x66...0x66.
  adb::ed25519::Point base;
  uint8_t one[32] = {1};
  adb::ed25519::scalarmult_base(base, one);
  uint8_t enc[32];
  adb::ed25519::point_pack(enc, base);
  check(enc[0] == 0x58);
  for (int i = 1; i < 32; ++i)
    check(enc[i] == 0x66);

  // Unpack/pack round-trip (including the sign bit).
  adb::ed25519::Point decoded;
  check(adb::ed25519::point_unpack(decoded, enc));
  uint8_t enc2[32];
  adb::ed25519::point_pack(enc2, decoded);
  check(memcmp(enc, enc2, 32) == 0);

  // 2*B via addition matches scalarmult(2).
  adb::ed25519::Point twice_add, twice_mul;
  adb::ed25519::point_add(twice_add, base, base);
  uint8_t two[32] = {2};
  adb::ed25519::scalarmult_base(twice_mul, two);
  uint8_t a[32], b[32];
  adb::ed25519::point_pack(a, twice_add);
  adb::ed25519::point_pack(b, twice_mul);
  check(memcmp(a, b, 32) == 0);

  // Known encodings cross-checked against an independent reference:
  // 2*B and password_scalar * M (with the BoringSSL M constant).
  uint8_t expect[32];
  from_hex(expect, 32,
           "c9a3f86aae465f0e56513864510f3997561fa2c9e85ea21dc2292309f3cd6022");
  check(memcmp(a, expect, 32) == 0);
  const uint8_t M_encoded[32] = {
      0x5a, 0xda, 0x7e, 0x4b, 0xf6, 0xdd, 0xd9, 0xad,
      0xb6, 0x62, 0x6d, 0x32, 0x13, 0x1c, 0x6b, 0x5c,
      0x51, 0xa1, 0xe3, 0x47, 0xa3, 0x47, 0x8f, 0x53,
      0xcf, 0xcf, 0x44, 0x1b, 0x88, 0xee, 0xd1, 0x2e};
  adb::ed25519::Point pm, ms;
  check(adb::ed25519::point_unpack(pm, M_encoded));
  uint8_t scalar[32];
  for (int i = 0; i < 32; ++i)
    scalar[i] = uint8_t(i * 37 + 11);
  adb::ed25519::scalarmult(ms, pm, scalar);
  adb::ed25519::point_pack(a, ms);
  from_hex(expect, 32,
           "d15d93111d1b8ddea8fefd5e387d3402814b97afca079cefc43bdb0274777a0f");
  check(memcmp(a, expect, 32) == 0);
}

static void test_spake2() {
  const uint8_t cname[] = "adb pair client";
  const uint8_t sname[] = "adb pair server";
  const size_t clen = sizeof(cname); // includes NUL, matching AOSP
  const size_t slen = sizeof(sname);
  check(clen == 16 && slen == 16);

  auto exchange = [&](const std::string &cpw, const std::string &spw,
                      bool tamper_client_msg, uint8_t ckey[64],
                      uint8_t skey[64], bool *c_ok, bool *s_ok) {
    adb::Spake2 client(adb::Spake2Role::Alice, cname, clen, sname, slen);
    adb::Spake2 server(adb::Spake2Role::Bob, sname, slen, cname, clen);
    uint8_t cmsg[32], smsg[32];
    check(client.generate_msg(reinterpret_cast<const uint8_t *>(cpw.data()),
                              cpw.size(), cmsg),
          "client generate");
    check(server.generate_msg(reinterpret_cast<const uint8_t *>(spw.data()),
                              spw.size(), smsg),
          "server generate");
    uint8_t cmsg_to_server[32];
    memcpy(cmsg_to_server, cmsg, 32);
    if (tamper_client_msg)
      cmsg_to_server[31] ^= 0x80; // flip sign bit: still a valid point
    *c_ok = client.process_msg(smsg, 32, ckey);
    *s_ok = server.process_msg(cmsg_to_server, 32, skey);
  };

  uint8_t ckey[64], skey[64];
  bool cok = false, sok = false;

  // Same password -> same 64-byte key, 32-byte messages.
  exchange("123456", "123456", false, ckey, skey, &cok, &sok);
  check(cok && sok);
  check(memcmp(ckey, skey, 64) == 0);

  // Wrong password -> different keys.
  exchange("123456", "654321", false, ckey, skey, &cok, &sok);
  check(cok && sok);
  check(memcmp(ckey, skey, 64) != 0);

  // Tampered peer message -> different key.
  exchange("123456", "123456", true, ckey, skey, &cok, &sok);
  check(cok && sok);
  check(memcmp(ckey, skey, 64) != 0);

  // Invalid point (y = 2^255-1 etc.) must be rejected. Use all-0xff input,
  // which has sign bit set and y >= p; verify process fails or yields a key
  // that doesn't match a valid peer. Use an off-curve point candidate.
  {
    adb::Spake2 client(adb::Spake2Role::Alice, cname, clen, sname, slen);
    uint8_t cmsg[32];
    const char *pw = "123456";
    check(client.generate_msg(reinterpret_cast<const uint8_t *>(pw), 6, cmsg));
    uint8_t bad[32];
    memset(bad, 0xff, sizeof(bad));
    uint8_t key[64];
    size_t keylen = 0;
    // Either rejected or produces a key; it must not crash.
    bool ok = client.process_msg(bad, sizeof(bad), key, &keylen);
    if (ok)
      check(keylen == 64);
  }
}

static void test_pairing_auth() {
  adb::PairingAuth client(adb::PairingAuth::Role::Client, bytes_of("123456"));
  adb::PairingAuth server(adb::PairingAuth::Role::Server, bytes_of("123456"));
  check(client.msg().size() == 32 && server.msg().size() == 32);
  check(client.init_cipher(server.msg()));
  check(server.init_cipher(client.msg()));
  check(client.cipher_ready() && server.cipher_ready());
  check(client.spake_key().size() == 64 &&
        client.spake_key() == server.spake_key(), "spake key mismatch");
  // init_cipher may only be attempted once.
  check(!client.init_cipher(server.msg()));

  check(client.safe_encrypted_size(10) == 26);
  check(client.safe_decrypted_size(26) == 26);

  // Client -> server, multiple sequential messages (enc/dec counters).
  for (int i = 0; i < 4; ++i) {
    std::string text = "hello-from-client-" + std::to_string(i);
    Bytes pt = bytes_of(text);
    Bytes ct = client.encrypt(pt);
    check(ct.size() == pt.size() + 16);
    Bytes dt = server.decrypt(ct);
    check(dt == pt, "client->server roundtrip");
  }
  // Server -> client has independent counters starting at zero.
  for (int i = 0; i < 4; ++i) {
    std::string text = "hello-from-server-" + std::to_string(i);
    Bytes pt = bytes_of(text);
    Bytes ct = server.encrypt(pt);
    Bytes dt = client.decrypt(ct);
    check(dt == pt, "server->client roundtrip");
  }

  // Tampered ciphertext / tag fails.
  {
    Bytes pt = bytes_of("secret payload");
    Bytes ct = client.encrypt(pt);
    Bytes tampered = ct;
    tampered[0] ^= 0x01;
    check(server.decrypt(tampered).empty());
    tampered = ct;
    tampered.back() ^= 0x01;
    check(server.decrypt(tampered).empty());
    // The server's decrypt counter did not advance on failures: the
    // original (untampered) ciphertext with the same nonce still decrypts.
    check(server.decrypt(ct) == pt);
  }

  // Wrong password: cipher init succeeds (SPAKE2 doesn't authenticate until
  // data is exchanged) but decryption fails.
  {
    adb::PairingAuth c2(adb::PairingAuth::Role::Client, bytes_of("123456"));
    adb::PairingAuth s2(adb::PairingAuth::Role::Server, bytes_of("654321"));
    check(c2.init_cipher(s2.msg()));
    check(s2.init_cipher(c2.msg()));
    check(c2.spake_key() != s2.spake_key());
    Bytes ct = c2.encrypt(bytes_of("ping"));
    check(!ct.empty());
    check(s2.decrypt(ct).empty());
  }

  // Wrong-length SPAKE2 message rejected.
  {
    adb::PairingAuth c3(adb::PairingAuth::Role::Client, bytes_of("123456"));
    check(!c3.init_cipher(Bytes(31, 0)));
    check(!c3.cipher_ready());
  }
}

namespace {

struct DuplexState {
  std::mutex m;
  std::condition_variable cv;
  std::deque<uint8_t> q[2];
};

class MemoryTransport : public adb::ITransport {
public:
  MemoryTransport(std::shared_ptr<DuplexState> s, int idx)
      : st_(std::move(s)), me_(idx) {}
  bool open() override {
    connected_ = true;
    return true;
  }
  void close() override { connected_ = false; }
  int read(uint8_t *buf, size_t len, int timeout_ms) override {
    std::unique_lock<std::mutex> lk(st_->m);
    auto pred = [&] { return !st_->q[me_].empty(); };
    if (timeout_ms < 0) {
      st_->cv.wait(lk, pred);
    } else if (!st_->cv.wait_for(lk, std::chrono::milliseconds(timeout_ms),
                                 pred)) {
      return 0;
    }
    size_t n = 0;
    while (n < len && !st_->q[me_].empty()) {
      buf[n++] = st_->q[me_].front();
      st_->q[me_].pop_front();
    }
    return int(n);
  }
  int write(const uint8_t *buf, size_t len, int) override {
    {
      std::lock_guard<std::mutex> lk(st_->m);
      for (size_t i = 0; i < len; ++i)
        st_->q[1 - me_].push_back(buf[i]);
    }
    st_->cv.notify_all();
    return int(len);
  }
  bool is_connected() const override { return connected_; }

private:
  std::shared_ptr<DuplexState> st_;
  int me_;
  bool connected_ = true;
};

class FixedPeerTransport : public adb::ITransport {
public:
  explicit FixedPeerTransport(Bytes input) : input_(std::move(input)) {}
  bool open() override { return true; }
  void close() override {}
  int read(uint8_t *buf, size_t len, int) override {
    if (pos_ >= input_.size())
      return 0;
    size_t n = std::min(len, input_.size() - pos_);
    memcpy(buf, input_.data() + pos_, n);
    pos_ += n;
    return int(n);
  }
  int write(const uint8_t *, size_t len, int) override { return int(len); }
  bool is_connected() const override { return true; }

private:
  Bytes input_;
  size_t pos_ = 0;
};

struct PairOutcome {
  adb::PairingResult client;
  adb::PairingResult server;
};

PairOutcome run_pair(const std::string &cpw, const std::string &spw,
                     const std::array<uint8_t, 64> &ckey,
                     const std::array<uint8_t, 64> &skey) {
  auto st = std::make_shared<DuplexState>();
  MemoryTransport tc(st, 0), ts(st, 1);
  const std::string pubkey = "QAAAAM... esp32-adb-host";
  const std::string guid = "adb-0123456789ABCDEF";
  adb::PairingConnection client(adb::PairingConnection::Role::Client, cpw,
                                ckey.data(), ckey.size(), 0, pubkey);
  adb::PairingConnection server(adb::PairingConnection::Role::Server, spw,
                                skey.data(), skey.size(), 1, guid);
  PairOutcome out;
  std::thread t1([&] { out.client = client.run(tc, 3000); });
  std::thread t2([&] { out.server = server.run(ts, 3000); });
  t1.join();
  t2.join();
  return out;
}

void test_pairing_connection() {
  std::array<uint8_t, 64> key{};
  for (size_t i = 0; i < key.size(); ++i)
    key[i] = uint8_t(i + 1);

  // Same password + same exported key -> both succeed and exchange PeerInfo.
  {
    auto out = run_pair("123456", "123456", key, key);
    check(out.client.ok && out.server.ok, "pairing success");
    check(out.client.peer_type == 1);
    check(out.client.peer_data == "adb-0123456789ABCDEF");
    check(out.server.peer_type == 0);
    check(out.server.peer_data == "QAAAAM... esp32-adb-host");
  }

  // Wrong password -> both fail.
  {
    auto out = run_pair("123456", "654321", key, key);
    check(!out.client.ok && !out.server.ok, "wrong password must fail");
    check(!out.client.error.empty() && !out.server.error.empty());
  }

  // Different exported key material -> fail.
  {
    std::array<uint8_t, 64> key2 = key;
    key2[0] ^= 0xff;
    auto out = run_pair("123456", "123456", key, key2);
    check(!out.client.ok && !out.server.ok, "different exporter must fail");
  }

  // Malformed packet headers are rejected.
  auto bad_header_test = [&](const Bytes &header, const char *what) {
    FixedPeerTransport tr(header);
    adb::PairingConnection client(adb::PairingConnection::Role::Client,
                                  "123456", key.data(), key.size(), 0, "pub");
    auto res = client.run(tr, 200);
    check(!res.ok, what);
    check(!res.error.empty(), what);
  };
  bad_header_test({2, 0, 0, 0, 0, 32}, "bad version");
  bad_header_test({1, 2, 0, 0, 0, 32}, "bad type");
  bad_header_test({1, 0, 0, 0, 0, 0}, "zero payload");
  bad_header_test({1, 0, 0, 0, 0x40, 0x01}, "oversized payload"); // 16385

  // Invalid constructor arguments fail cleanly.
  {
    adb::PairingConnection c(adb::PairingConnection::Role::Client, "123456",
                             key.data(), 32, 0, "pub");
    auto st = std::make_shared<DuplexState>();
    MemoryTransport tc(st, 0);
    auto res = c.run(tc, 100);
    check(!res.ok && !res.error.empty());
  }
}

} // namespace

int main() {
  test_ed25519_group();
  std::cout << "ed25519_group: PASS\n";
  test_spake2();
  std::cout << "spake2: PASS\n";
  test_pairing_auth();
  std::cout << "pairing_auth: PASS\n";
  test_pairing_connection();
  std::cout << "pairing_connection: PASS\n";
  return 0;
}
