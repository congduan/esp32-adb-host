#include "adb_connection.h"
#include "mbedtls_compat.h"
#include "shell_protocol.h"
#include <algorithm>
#include <deque>
#include <mbedtls/pk.h>
#include <stdexcept>
using namespace adb;
void check(bool b) {
  if (!b)
    throw std::runtime_error("fake device assertion");
}
class FakeTransport : public ITransport {
  Bytes input;
  std::deque<uint8_t> output;
  Crypto &key;
  bool fallback;
  bool upload;
  bool double_fallback;
  bool connected = false;
  int step = 0;
  uint32_t local = 0;
  void queue(Packet p) {
    auto b = encode(p);
    output.insert(output.end(), b.begin(), b.end());
  }
  void packet(Packet p) {
    if (tls_mode) {
      ++sent;
      if (sent == 1) {
        check(p.command == A_CNXN);
        queue({A_STLS, tls_mode == 4 ? 0u : kStlsVersion, 0, {}});
      } else {
        check(sent == 2 && p.command == A_STLS && p.arg0 == kStlsVersion &&
              p.arg1 == 0 && p.data.empty() && upgrades == 0);
      }
      return;
    }
    if (step == 0) {
      check(p.command == A_CNXN);
      queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 42)});
      step = 1;
    } else if (step == 1) {
      check(p.command == A_AUTH && p.arg0 == AUTH_SIGNATURE);
      auto pem = key.export_pem();
      mbedtls_pk_context pk;
      mbedtls_pk_init(&pk);
      check(!test_pk_parse_private_key(&pk, (const unsigned char *)pem.c_str(),
                                       pem.size() + 1));
      Bytes token(20, 42);
      check(!mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA1, token.data(), 20,
                               p.data.data(), p.data.size()));
      mbedtls_pk_free(&pk);
      if (fallback) {
        queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 43)});
        step = 2;
      } else {
        queue({A_CNXN, VERSION, 4096, {}});
        step = 3;
      }
    } else if (step == 2) {
      auto pub = key.encode_adb_public_key();
      check(p.command == A_AUTH && p.arg0 == AUTH_RSAPUBLICKEY &&
            p.data.back() == 0 &&
            std::string(p.data.begin(), p.data.end() - 1) == pub);
      if (double_fallback) {
        queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 44)});
        step = 5;
      } else {
        queue({A_CNXN, VERSION, 4096, {}});
        step = 3;
      }
    } else if (step == 5) {
      auto pub = key.encode_adb_public_key();
      check(p.command == A_AUTH && p.arg0 == AUTH_RSAPUBLICKEY &&
            p.data.back() == 0 &&
            std::string(p.data.begin(), p.data.end() - 1) == pub);
      queue({A_CNXN, VERSION, 4096, {}});
      step = 3;
    } else if (step == 3) {
      check(p.command == A_OPEN);
      local = p.arg0;
      queue({A_OKAY, 99, local, {}});
      if (upload) {
        queue({A_WRTE, 99, local, {'i'}});
        step = 4;
        return;
      }
      Bytes all;
      for (auto f : {ShellFrame{1, {'o', 'k'}}, ShellFrame{2, {'e'}},
                     ShellFrame{3, {7}}}) {
        auto b = encode_shell(f);
        all.insert(all.end(), b.begin(), b.end());
      }
      queue({A_WRTE, 99, local, Bytes(all.begin(), all.begin() + 3)});
      queue({A_WRTE, 99, local, Bytes(all.begin() + 3, all.end())});
      queue({A_CLSE, 99, local, {}});
      step = 4;
    } else if (upload && p.command == A_WRTE) {
      check(p.arg0 == local && p.arg1 == 99 && p.data.size() <= 4096);
      uploaded += p.data.size();
      ++write_packets;
      queue({A_OKAY, 99, local, {}});
    } else if (upload && p.command == A_CLSE) {
      queue({A_CLSE, 99, local, {}});
    } else
      check((p.command == A_OKAY || p.command == A_CLSE) && p.arg0 == local &&
            p.arg1 == 99);
  }

public:
  int tls_mode = 0, sent = 0, upgrades = 0;
  bool upgrade_tls(int ms) override {
    check(ms > 0 && sent == 2);
    ++upgrades;
    if (tls_mode == 2) return false;
    if (tls_mode == 3) queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 42)});
    else if (tls_mode == 5) queue({A_STLS, kStlsVersion, 0, {}});
    else queue({A_CNXN, VERSION, 4096, {}});
    return true;
  }
  size_t uploaded = 0, write_packets = 0;
  FakeTransport(Crypto &k, bool f, bool u = false, bool df = false)
      : key(k), fallback(f), upload(u), double_fallback(df) {}
  bool open() override {
    connected = true;
    return true;
  }
  void close() override { connected = false; }
  bool is_connected() const override { return connected; }
  int read(uint8_t *b, size_t n, int) override {
    n = std::min({n, output.size(), size_t(7)});
    for (size_t i = 0; i < n; i++) {
      b[i] = output.front();
      output.pop_front();
    }
    return n;
  }
  int write(const uint8_t *b, size_t n, int) override {
    n = std::min(n, size_t(11));
    input.insert(input.end(), b, b + n);
    if (input.size() >= 24 && input.size() == 24 + get32(input.data() + 12)) {
      Packet p;
      check(decode(input, p));
      input.clear();
      packet(p);
    }
    return n;
  }
};
class StallTransport : public ITransport {
  bool connected = false;

public:
  bool open() override {
    connected = true;
    return true;
  }
  void close() override { connected = false; }
  bool is_connected() const override { return connected; }
  int read(uint8_t *, size_t, int) override { return 0; }
  int write(const uint8_t *, size_t n, int) override { return int(n); }
};
std::vector<HandshakeEvent> seen;
void on_event(void *, HandshakeEvent ev) { seen.push_back(ev); }
int main() {
  Crypto key;
  key.generate_rsa2048();
  for (int mode = 1; mode <= 5; ++mode) {
    FakeTransport t(key, false);
    t.tls_mode = mode;
    AdbConnection c(t, key);
    std::string error;
    try { c.connect(); } catch (const std::runtime_error& e) { error = e.what(); }
    check(c.is_ready() == (mode == 1));
    check(t.sent == (mode == 4 ? 1 : 2));
    check(t.upgrades == (mode == 4 ? 0 : 1));
    if (mode != 1) check(!error.empty() && !t.is_connected());
    if (mode == 2) check(error.find("upgrade failed") != std::string::npos);
    if (mode == 3) check(error.find("protocol error") != std::string::npos);
  }
  for (bool f : {false, true}) {
    FakeTransport t(key, f);
    AdbConnection c(t, key);
    seen.clear();
    c.set_event_callback(on_event);
    c.connect();
    std::vector<HandshakeEvent> expected = {
        HandshakeEvent::Token, HandshakeEvent::SignatureSent};
    if (f)
      expected.insert(expected.end(),
                      {HandshakeEvent::Token, HandshakeEvent::PublicKeySent});
    expected.push_back(HandshakeEvent::Connected);
    check(seen == expected && c.is_ready());
    auto r = run_shell(c, "id");
    check(r.stdout_text == "ok" && r.stderr_text == "e" && r.exit_code == 7);
  }
  {
    FakeTransport t(key, true, false, true);
    AdbConnection c(t, key);
    seen.clear();
    c.set_event_callback(on_event);
    c.connect();
    std::vector<HandshakeEvent> expected = {
        HandshakeEvent::Token, HandshakeEvent::SignatureSent,
        HandshakeEvent::Token, HandshakeEvent::PublicKeySent,
        HandshakeEvent::Token, HandshakeEvent::PublicKeySent,
        HandshakeEvent::Connected};
    check(seen == expected);
    c.disconnect();
    check(!c.is_ready() && !t.is_connected());
  }
  {
    StallTransport t;
    AdbConnection c(t, key);
    bool failed = false;
    try {
      c.connect(10);
    } catch (const std::runtime_error &) {
      failed = true;
    }
    check(failed && !c.is_ready() && !t.is_connected());
  }
  FakeTransport t(key, false, true);
  AdbConnection c(t, key);
  c.connect();
  c.open_stream("sync:");
  c.write_stream(Bytes(10000, 42));
  check(t.uploaded == 10000 && t.write_packets == 3);
  check(c.read_stream() == Bytes{'i'});
  c.close_stream();
  check(!c.stream_open());
  bool timeout = false;
  try {
    c.open_stream("shell:id", 0);
  } catch (const std::runtime_error &) {
    timeout = true;
  }
  check(timeout);
}
