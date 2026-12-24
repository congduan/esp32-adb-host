#include "adb_connection.h"
#include "adb_features.h"
#include "mbedtls_compat.h"
#include "shell_protocol.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <deque>
#include <mbedtls/pk.h>
#include <stdexcept>
#include <thread>
#include <unistd.h>
using namespace adb;
void check(bool b) {
  if (!b)
    throw std::runtime_error("fake device assertion");
}
std::string banner_text(const Bytes &b) {
  auto nul = std::find(b.begin(), b.end(), 0);
  return std::string(b.begin(), nul);
}
Bytes encoded_frames(const std::vector<ShellFrame> &frames) {
  Bytes all;
  for (const auto &f : frames) {
    auto b = encode_shell(f);
    all.insert(all.end(), b.begin(), b.end());
  }
  return all;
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
  Bytes cnxn_reply() const {
    return Bytes(cnxn_banner.begin(), cnxn_banner.end());
  }
  void packet(Packet p) {
    if (p.command == A_AUTH && p.arg0 == AUTH_RSAPUBLICKEY)
      ++pubkey_writes;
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
      host_maxdata = p.arg1;
      host_banner = banner_text(p.data);
      check(host_banner == "host::features=shell_v2;");
      check(p.data.size() <= kMaxBannerLen);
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
        queue({A_CNXN, VERSION, cnxn_maxdata, cnxn_reply()});
        step = 3;
      }
    } else if (step == 2) {
      auto pub = key.encode_adb_public_key();
      check(p.command == A_AUTH && p.arg0 == AUTH_RSAPUBLICKEY &&
            p.data.back() == 0 &&
            std::string(p.data.begin(), p.data.end() - 1) == pub);
      if (double_fallback) {
        queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 44)});
        step = 3;
      } else {
        queue({A_CNXN, VERSION, cnxn_maxdata, cnxn_reply()});
        step = 3;
      }
    } else if (step == 3) {
      check(p.command == A_OPEN);
      opened_service = banner_text(p.data);
      local = p.arg0;
      queue({A_OKAY, 99, local, {}});
      if (upload) {
        queue({A_WRTE, 99, local, {'i'}});
        step = 4;
        return;
      }
      if (has_custom_reply) {
        queue({A_WRTE, 99, local, custom_shell_reply});
      } else if (plain_shell) {
        queue({A_WRTE, 99, local, Bytes{'o', '\r', '\n', 'k', '\r', '\n'}});
      } else {
        Bytes all;
        for (auto f : {ShellFrame{1, {'o', 'k'}}, ShellFrame{2, {'e'}},
                       ShellFrame{3, {7}}}) {
          auto b = encode_shell(f);
          all.insert(all.end(), b.begin(), b.end());
        }
        queue({A_WRTE, 99, local, Bytes(all.begin(), all.begin() + 3)});
        queue({A_WRTE, 99, local, Bytes(all.begin() + 3, all.end())});
      }
      queue({A_CLSE, 99, local, {}});
      step = 4;
    } else if (upload && p.command == A_WRTE) {
      check(p.arg0 == local && p.arg1 == 99 &&
            p.data.size() <= cnxn_maxdata);
      uploads.push_back(p.data);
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
    else queue({A_CNXN, VERSION, cnxn_maxdata, cnxn_reply()});
    return true;
  }
  size_t uploaded = 0, write_packets = 0;
  uint32_t host_maxdata = 0;
  void push_raw(Packet p) { queue(std::move(p)); }
  uint32_t cnxn_maxdata = 4096;
  std::vector<Bytes> uploads;
  int pubkey_writes = 0;
  std::string cnxn_banner = "device::features=shell_v2;";
  std::string host_banner;
  std::string opened_service;
  bool plain_shell = false;
  bool has_custom_reply = false;
  Bytes custom_shell_reply;
  FakeTransport(Crypto &k, bool f, bool u = false, bool df = false)
      : key(k), fallback(f), upload(u), double_fallback(df) {}
  bool open() override {
    step = 0;
    input.clear();
    output.clear();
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
class AuthScriptTransport : public ITransport {
public:
  enum Mode { DelayCnxn, Silent, Deny, BadAuth, StlsAfterPubkey };

private:
  Crypto &key;
  Mode mode;
  int delay_ms;
  bool connected = false;
  bool got_pubkey = false;
  bool sent_cnxn = false;
  std::deque<uint8_t> output;
  std::chrono::steady_clock::time_point pubkey_at;
  void queue(Packet p) {
    auto b = encode(p);
    output.insert(output.end(), b.begin(), b.end());
  }
  void packet(Packet p) {
    if (p.command == A_CNXN) {
      check(p.data.size() >= 4);
      queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 42)});
    } else if (p.command == A_AUTH && p.arg0 == AUTH_SIGNATURE) {
      auto pem = key.export_pem();
      mbedtls_pk_context pk;
      mbedtls_pk_init(&pk);
      check(!test_pk_parse_private_key(&pk, (const unsigned char *)pem.c_str(),
                                       pem.size() + 1));
      Bytes token(20, 42);
      check(!mbedtls_pk_verify(&pk, MBEDTLS_MD_SHA1, token.data(), 20,
                               p.data.data(), p.data.size()));
      mbedtls_pk_free(&pk);
      queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 43)});
    } else if (p.command == A_AUTH && p.arg0 == AUTH_RSAPUBLICKEY) {
      ++pubkey_writes;
      check(!got_pubkey);
      got_pubkey = true;
      pubkey_at = std::chrono::steady_clock::now();
      if (mode == Deny)
        queue({A_AUTH, AUTH_TOKEN, 0, Bytes(20, 44)});
      else if (mode == BadAuth)
        queue({A_AUTH, AUTH_SIGNATURE, 0, Bytes(20, 44)});
      else if (mode == StlsAfterPubkey)
        queue({A_STLS, kStlsVersion, 0, {}});
    } else {
      check(false);
    }
  }

public:
  int pubkey_writes = 0;
  int max_auth_read_ms = 0;
  AuthScriptTransport(Crypto &k, Mode m, int delay = 0)
      : key(k), mode(m), delay_ms(delay) {}
  bool open() override {
    connected = true;
    return true;
  }
  void close() override { connected = false; }
  bool is_connected() const override { return connected; }
  int read(uint8_t *b, size_t n, int ms) override {
    if (got_pubkey && ms > max_auth_read_ms)
      max_auth_read_ms = ms;
    if (!output.empty()) {
      size_t count = std::min({n, output.size(), size_t(7)});
      for (size_t i = 0; i < count; ++i) {
        b[i] = output.front();
        output.pop_front();
      }
      return int(count);
    }
    if (mode == DelayCnxn && got_pubkey && !sent_cnxn) {
      auto elapsed = std::chrono::steady_clock::now() - pubkey_at;
      if (elapsed >= std::chrono::milliseconds(delay_ms)) {
        sent_cnxn = true;
        queue({A_CNXN, VERSION, 4096, {}});
        return read(b, n, ms);
      }
    }
    if (ms > 0)
      usleep(useconds_t(ms) * 1000);
    return 0;
  }
  int write(const uint8_t *b, size_t n, int) override {
    size_t count = std::min(n, size_t(11));
    input.insert(input.end(), b, b + count);
    if (input.size() >= 24 &&
        input.size() == 24 + get32(input.data() + 12)) {
      Packet p;
      check(decode(input, p));
      input.clear();
      packet(p);
    }
    return int(count);
  }

private:
  Bytes input;
};
struct CancelCtx {
  std::atomic<bool> flag{false};
};
bool cancel_flag_cb(void *ctx) {
  return static_cast<CancelCtx *>(ctx)->flag.load();
}
struct AuthEventCtx {
  AdbConnection *conn = nullptr;
  std::vector<HandshakeEvent> *events = nullptr;
  bool awaiting_ok = false;
  bool remaining_ok = false;
};
void auth_event_cb(void *ctx, HandshakeEvent ev) {
  auto *c = static_cast<AuthEventCtx *>(ctx);
  c->events->push_back(ev);
  if (ev == HandshakeEvent::AwaitingAuthorization) {
    c->awaiting_ok = c->conn->awaiting_authorization();
    c->remaining_ok = c->conn->auth_wait_remaining_ms() > 0;
  }
}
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
                      {HandshakeEvent::Token, HandshakeEvent::PublicKeySent,
                       HandshakeEvent::AwaitingAuthorization});
    expected.push_back(HandshakeEvent::Connected);
    check(seen == expected && c.is_ready());
    check(c.device_shell_v2() && c.device_has_feature("shell_v2") &&
          !c.device_has_feature("cmd"));
    auto r = run_shell(c, "id");
    check(t.opened_service == "shell,v2,raw:id");
    check(r.stdout_text == "ok" && r.stderr_text == "e" && r.exit_code == 7 &&
          r.exit_known);
    check(t.host_banner == "host::features=shell_v2;");
    check(parse_banner(t.host_banner).features ==
          std::vector<std::string>{"shell_v2"});
  }
  {
    FakeTransport t(key, true, false, true);
    AdbConnection c(t, key);
    seen.clear();
    c.set_event_callback(on_event);
    std::string error;
    bool failed = false;
    try {
      c.connect();
    } catch (const std::runtime_error &e) {
      failed = true;
      error = e.what();
    }
    check(failed && error.find("denied") != std::string::npos);
    check(t.pubkey_writes == 1);
    std::vector<HandshakeEvent> expected = {
        HandshakeEvent::Token, HandshakeEvent::SignatureSent,
        HandshakeEvent::Token, HandshakeEvent::PublicKeySent,
        HandshakeEvent::AwaitingAuthorization, HandshakeEvent::Token};
    check(seen == expected && !c.is_ready());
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
  // Normal first-time authorization: CNXN arrives after the initial handshake
  // timeout, but inside the authorization window.
  {
    AuthScriptTransport t(key, AuthScriptTransport::DelayCnxn, 300);
    AdbConnection c(t, key);
    std::vector<HandshakeEvent> events;
    AuthEventCtx ec;
    ec.conn = &c;
    ec.events = &events;
    c.set_event_callback(auth_event_cb, &ec);
    auto start = std::chrono::steady_clock::now();
    c.connect(200, 2000);
    auto elapsed = std::chrono::steady_clock::now() - start;
    check(c.is_ready() && t.pubkey_writes == 1);
    check(elapsed > std::chrono::milliseconds(200));
    check(elapsed < std::chrono::milliseconds(1800));
    check(t.max_auth_read_ms > 0 && t.max_auth_read_ms <= 250);
    std::vector<HandshakeEvent> expected = {
        HandshakeEvent::Token, HandshakeEvent::SignatureSent,
        HandshakeEvent::Token, HandshakeEvent::PublicKeySent,
        HandshakeEvent::AwaitingAuthorization, HandshakeEvent::Connected};
    check(events == expected);
    check(ec.awaiting_ok && ec.remaining_ok);
    check(!c.awaiting_authorization() && c.auth_wait_remaining_ms() == 0);
  }
  // Authorization timeout: device stays silent after the public key.
  {
    AuthScriptTransport t(key, AuthScriptTransport::Silent);
    AdbConnection c(t, key);
    std::string error;
    bool failed = false;
    auto start = std::chrono::steady_clock::now();
    try {
      c.connect(100, 150);
    } catch (const std::runtime_error &e) {
      failed = true;
      error = e.what();
    }
    auto elapsed = std::chrono::steady_clock::now() - start;
    check(failed && error.find("授权") != std::string::npos);
    check(error.find("authorization timeout") != std::string::npos);
    check(elapsed >= std::chrono::milliseconds(120));
    check(elapsed < std::chrono::milliseconds(2000));
    check(t.max_auth_read_ms > 0 && t.max_auth_read_ms <= 250);
    check(!c.is_ready() && !c.awaiting_authorization() &&
          c.auth_wait_remaining_ms() == 0 && !t.is_connected());
  }
  // Denied authorization: another AUTH_TOKEN after the public key must not
  // resend the public key.
  {
    AuthScriptTransport t(key, AuthScriptTransport::Deny);
    AdbConnection c(t, key);
    std::string error;
    bool failed = false;
    try {
      c.connect(200, 2000);
    } catch (const std::runtime_error &e) {
      failed = true;
      error = e.what();
    }
    check(failed && error.find("denied") != std::string::npos);
    check(error.find("授权") != std::string::npos);
    check(t.pubkey_writes == 1);
    check(!c.is_ready() && !c.awaiting_authorization() &&
          c.auth_wait_remaining_ms() == 0 && !t.is_connected());
  }
  // Unexpected packet while awaiting authorization resets auth state and closes
  // the transport.
  {
    AuthScriptTransport t(key, AuthScriptTransport::BadAuth);
    AdbConnection c(t, key);
    std::string error;
    bool failed = false;
    try {
      c.connect(200, 2000);
    } catch (const std::runtime_error &e) {
      failed = true;
      error = e.what();
    }
    check(failed && error.find("unexpected handshake") != std::string::npos);
    check(!c.is_ready() && !c.awaiting_authorization() &&
          c.auth_wait_remaining_ms() == 0 && !t.is_connected());
  }
  // Repeated STLS after the public key is a protocol error and closes the
  // transport.
  {
    AuthScriptTransport t(key, AuthScriptTransport::StlsAfterPubkey);
    AdbConnection c(t, key);
    std::string error;
    bool failed = false;
    try {
      c.connect(200, 2000);
    } catch (const std::runtime_error &e) {
      failed = true;
      error = e.what();
    }
    check(failed && error.find("STLS") != std::string::npos);
    check(!c.is_ready() && !c.awaiting_authorization() &&
          c.auth_wait_remaining_ms() == 0 && !t.is_connected());
  }
  // Cancellation during the authorization wait returns promptly.
  {
    AuthScriptTransport t(key, AuthScriptTransport::Silent);
    AdbConnection c(t, key);
    CancelCtx ctx;
    c.set_cancel_check(cancel_flag_cb, &ctx);
    auto start = std::chrono::steady_clock::now();
    std::thread canceller([&ctx] {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      ctx.flag.store(true);
    });
    std::string error;
    bool failed = false;
    try {
      c.connect(1000, 5000);
    } catch (const std::runtime_error &e) {
      failed = true;
      error = e.what();
    }
    canceller.join();
    auto elapsed = std::chrono::steady_clock::now() - start;
    check(failed && ctx.flag.load());
    check(error.find("cancel") != std::string::npos ||
          error.find("取消") != std::string::npos);
    check(elapsed < std::chrono::milliseconds(600));
    check(t.max_auth_read_ms > 0 && t.max_auth_read_ms <= 250);
    check(!c.is_ready() && !c.awaiting_authorization() &&
          c.auth_wait_remaining_ms() == 0 && !t.is_connected());
  }
  // Banner parsing: AOSP semantics (last features= wins, colon-delimited
  // property section, key=value must split into exactly two parts) plus
  // token trimming / empty-token removal / deduplication.
  {
    struct BannerCase {
      const char *banner;
      std::vector<std::string> features;
    };
    const BannerCase cases[] = {
        {"device::features=shell_v2,cmd;", {"shell_v2", "cmd"}},
        {"device::features=shell_v2;features=cmd;", {"cmd"}},
        {"device::ro.product.model=x;features=shell_v2,cmd;",
         {"shell_v2", "cmd"}},
        {"device::features=shell_v2,,cmd,;", {"shell_v2", "cmd"}},
        {"device::features= shell_v2 , cmd ;", {"shell_v2", "cmd"}},
        {"device::features=shell_v2,cmd,shell_v2;", {"shell_v2", "cmd"}},
        {"device::features=;", {}},
        {"device::ro.product.model=x;", {}},
        {"device::", {}},
        {"", {}},
        {"device::ro.product.name=a=b;", {}},
        {"device::ro.product.name=a=b;features=shell_v2;", {"shell_v2"}},
        {"device::features=shell_v2;ro.product.model=x:y", {"shell_v2"}},
        {"device::features=SHELL_V2;", {"SHELL_V2"}},
        {"device::features=shell_v2;features=;", {}},
        {"device::features=a=b;", {}},
        {"device::features=shell_v2;features=a=b;", {"shell_v2"}},
    };
    for (const auto &tc : cases) {
      auto info = parse_banner(tc.banner);
      check(info.features == tc.features);
      for (const auto &f : tc.features)
        check(has_feature(info, f.c_str()));
    }
    check(parse_banner("host::features=shell_v2;").type == "host");
    check(parse_banner("device::features=shell_v2;").type == "device");
    check(parse_banner("bootloader::").type == "bootloader");
    check(parse_banner("").type.empty());
    check(!has_feature(parse_banner("device::features=SHELL_V2;"), "shell_v2"));
    check(has_feature(parse_banner("device::features=SHELL_V2;"), "SHELL_V2"));
    check(!has_feature(parse_banner("device::features=shell_v2;"), "cmd"));
    check(!has_feature(parse_banner("device::features=shell_v2;"), nullptr));
  }
  // Banner caps: parse_banner truncates at kMaxBannerLen and caps features at
  // kMaxFeatures, so oversized/untrusted banners cannot exhaust small DRAM.
  {
    std::string long_banner = "device::features=shell_v2,";
    long_banner += std::string(kMaxBannerLen + 100, 'x');
    auto info = parse_banner(long_banner);
    check(info.type == "device" && info.features.size() <= kMaxFeatures);
    check(has_feature(info, kFeatureShellV2));
    std::string beyond = "device::" + std::string(kMaxBannerLen, 'a') +
                         "features=shell_v2;";
    check(!has_feature(parse_banner(beyond), kFeatureShellV2));
    std::string many = "device::features=";
    for (int i = 0; i < 200; ++i) {
      if (i)
        many += ',';
      many += "f" + std::to_string(i);
    }
    many += ';';
    auto many_info = parse_banner(many);
    check(many_info.features.size() == kMaxFeatures);
    check(many_info.features.front() == "f0" &&
          !has_feature(many_info, "f199"));
  }
  {
    // connect() applies the same cap before constructing the banner string.
    FakeTransport t(key, false);
    t.cnxn_banner = "device::features=shell_v2," +
                    std::string(kMaxBannerLen + 200, 'z') + ";";
    AdbConnection c(t, key);
    c.connect();
    // "device::features=shell_v2," is the 26-byte prefix before the padding.
    check(c.device_shell_v2());
    check(c.device_info().features.size() == 2);
    check(c.device_info().features[0] == "shell_v2");
    check(c.device_info().features[1].size() == kMaxBannerLen - 26);
    // A shell_v2 advertisement past kMaxBannerLen is not seen at all.
    FakeTransport t2(key, false);
    t2.cnxn_banner = "device::" + std::string(kMaxBannerLen, 'a') +
                     "features=shell_v2;";
    AdbConnection c2(t2, key);
    c2.connect();
    check(!c2.device_shell_v2() && c2.device_info().features.empty());
  }
  // A_CNXN banner with a NUL terminator and dirty bytes after the NUL: only
  // bytes before the first NUL are parsed.
  {
    FakeTransport t(key, false);
    // Without the NUL cut, "features=shell_v2\0" would keep a trailing NUL in
    // the token and the later "features=cmd" would override it.
    t.cnxn_banner = std::string("device::features=shell_v2", 25) +
                    std::string("\0;features=cmd;", 16);
    AdbConnection c(t, key);
    c.connect();
    check(c.device_shell_v2() &&
          c.device_info().features ==
              std::vector<std::string>{"shell_v2"});
    auto r = run_shell(c, "id");
    check(t.opened_service == "shell,v2,raw:id" && r.exit_known);
  }
  // device_banner is cleared on disconnect and on failed connect rollback;
  // reusing the same connection with a non-v2 device falls back to "shell:".
  {
    FakeTransport t(key, false);
    AdbConnection c(t, key);
    c.connect();
    check(c.device_shell_v2());
    c.disconnect();
    check(!c.is_ready() && !c.device_shell_v2() &&
          c.device_info().features.empty() && c.device_info().type.empty());
    t.cnxn_banner = "device::features=cmd;";
    t.plain_shell = true;
    c.connect();
    check(c.is_ready() && !c.device_shell_v2());
    auto r = run_shell(c, "id");
    check(t.opened_service == "shell:id" && !r.exit_known &&
          r.exit_code == -1);
  }
  {
    FakeTransport t(key, false);
    AdbConnection c(t, key);
    c.set_event_callback([](void *, HandshakeEvent ev) {
      if (ev == HandshakeEvent::Connected)
        throw std::runtime_error("callback failed");
    });
    bool failed = false;
    try {
      c.connect();
    } catch (const std::runtime_error &) {
      failed = true;
    }
    check(failed && !c.is_ready() && !c.device_shell_v2() &&
          c.device_info().features.empty() && !t.is_connected());
  }
  // v2 response without an id==3 exit frame or with a residual half-frame must
  // be rejected as truncated; plain "shell:" never parses frames.
  Bytes partial_exit_tail =
      encoded_frames({ShellFrame{1, {'o', 'k'}}, ShellFrame{3, {0}}});
  partial_exit_tail.insert(partial_exit_tail.end(), {1, 5, 0});
  for (const Bytes &reply :
       {encoded_frames({ShellFrame{1, {'o', 'k'}}}), partial_exit_tail}) {
    FakeTransport t(key, false);
    t.has_custom_reply = true;
    t.custom_shell_reply = reply;
    AdbConnection c(t, key);
    c.connect();
    check(c.device_shell_v2());
    std::string error;
    try {
      run_shell(c, "id");
    } catch (const std::runtime_error &e) {
      error = e.what();
    }
    check(error.find("truncated shell response") != std::string::npos);
    check(t.opened_service == "shell,v2,raw:id");
  }
  {
    FakeTransport t(key, false);
    t.cnxn_banner = "device::features=cmd;";
    t.plain_shell = true;
    t.has_custom_reply = true;
    t.custom_shell_reply = Bytes{'o', 'k', 1, 5, 0, 0, 0};
    AdbConnection c(t, key);
    c.connect();
    auto r = run_shell(c, "id");
    check(t.opened_service == "shell:id");
    check(r.stdout_text ==
          std::string("ok") + std::string("\x01\x05\x00\x00\x00", 5));
    check(r.stderr_text.empty() && !r.exit_known && r.exit_code == -1);
  }
  {
    FakeTransport t(key, false);
    t.cnxn_banner = "device::features=cmd;";
    t.plain_shell = true;
    t.has_custom_reply = true;
    AdbConnection c(t, key);
    c.connect();
    auto r = run_shell(c, "id");
    check(t.opened_service == "shell:id" && r.stdout_text.empty() &&
          r.stderr_text.empty() && !r.exit_known && r.exit_code == -1);
  }
  // Device without shell_v2: plain "shell:" fallback, raw bytes as stdout,
  // exit code unknown (never reported as 0).
  for (const char *banner : {"device::features=cmd;", "device::", "",
                             "device::features=;"}) {
    FakeTransport t(key, false);
    t.cnxn_banner = banner;
    t.plain_shell = true;
    AdbConnection c(t, key);
    c.connect();
    check(!c.device_shell_v2() && !c.device_has_feature("shell_v2"));
    auto r = run_shell(c, "id");
    check(t.opened_service == "shell:id");
    check(r.stdout_text == "o\r\nk\r\n" && r.stderr_text.empty());
    check(!r.exit_known && r.exit_code == -1);
    check(t.host_banner == "host::features=shell_v2;");
  }
  // Device advertising shell_v2 among other features keeps the v2 path.
  {
    FakeTransport t(key, false);
    t.cnxn_banner = "device::features=cmd,shell_v2,stat_v2;";
    AdbConnection c(t, key);
    c.connect();
    check(c.device_shell_v2() && c.device_has_feature("stat_v2"));
    auto r = run_shell(c, "getprop");
    check(t.opened_service == "shell,v2,raw:getprop");
    check(r.exit_known && r.exit_code == 7 && r.stderr_text == "e");
  }
  // Host advertises 64 KiB in A_CNXN arg1; banner text stays under the 4 KiB
  // MAX_PAYLOAD_V1 limit; effective maxdata resets to 4 KiB when disconnected.
  {
    FakeTransport t(key, false);
    AdbConnection c(t, key);
    check(c.effective_maxdata() == 4096);
    c.connect();
    check(t.host_maxdata == 65536 && t.host_maxdata == kMaxDataV2);
    check(t.host_banner == "host::features=shell_v2;" &&
          t.host_banner.size() + 1 <= 4096);
    check(c.device_shell_v2() && c.effective_maxdata() == 4096);
    c.disconnect();
    check(c.effective_maxdata() == 4096);
  }
  // Dual-track maxdata: shell_v2 raises to min(device arg1, 64 KiB); devices
  // without shell_v2 (or with unparseable features) stay at 4 KiB.
  {
    struct MaxDataCase {
      uint32_t device_arg1;
      const char *banner;
      uint32_t expected;
    };
    const MaxDataCase cases[] = {
        {4096, "device::features=shell_v2;", 4096},
        {65536, "device::features=shell_v2;", 65536},
        {65536, "device::features=cmd;", 4096},
        {65536, "device::", 4096},
        {65536, "", 4096},
        {1024 * 1024, "device::features=shell_v2;", 65536},
        {1024 * 1024, "device::features=cmd;", 4096},
        {1, "device::features=shell_v2;", 1},
    };
    for (const auto &tc : cases) {
      FakeTransport t(key, false);
      t.cnxn_maxdata = tc.device_arg1;
      t.cnxn_banner = tc.banner;
      AdbConnection c(t, key);
      c.connect();
      check(c.is_ready() && c.effective_maxdata() == tc.expected);
      check(t.host_maxdata == 65536);
      c.disconnect();
      check(c.effective_maxdata() == 4096);
    }
  }
  // write_stream with 64 KiB maxdata slices a >64 KiB payload into two A_WRTE
  // packets whose sizes and concatenated bytes match the input.
  {
    FakeTransport t(key, false, true);
    t.cnxn_maxdata = 65536;
    AdbConnection c(t, key);
    c.connect();
    check(c.effective_maxdata() == 65536);
    c.open_stream("sync:");
    Bytes payload(70000);
    for (size_t i = 0; i < payload.size(); ++i)
      payload[i] = uint8_t(i * 17 + 3);
    c.write_stream(payload);
    check(t.write_packets == 2 && t.uploads.size() == 2);
    check(t.uploads[0].size() == 65536 && t.uploads[1].size() == 4464);
    check(t.uploads[0].size() + t.uploads[1].size() == payload.size());
    for (const auto &p : t.uploads)
      check(p.size() <= c.effective_maxdata());
    Bytes rebuilt = t.uploads[0];
    rebuilt.insert(rebuilt.end(), t.uploads[1].begin(), t.uploads[1].end());
    check(rebuilt == payload);
    check(c.read_stream() == Bytes{'i'});
    c.close_stream();
    check(!c.stream_open());
  }
  // open_stream service+1 bound follows effective maxdata on both tracks.
  {
    FakeTransport t(key, false);
    t.cnxn_maxdata = 65536;
    AdbConnection c(t, key);
    c.connect();
    c.open_stream(std::string(65535, 's'));
    check(c.stream_open());
    c.close_stream();
    check(!c.stream_open());
    bool threw = false;
    try {
      c.open_stream(std::string(65536, 's'));
    } catch (const std::runtime_error &) {
      threw = true;
    }
    check(threw);
  }
  {
    FakeTransport t(key, false);
    AdbConnection c(t, key);
    c.connect();
    check(c.effective_maxdata() == 4096);
    c.open_stream(std::string(4095, 's'));
    check(c.stream_open());
    c.close_stream();
    bool threw = false;
    try {
      c.open_stream(std::string(4096, 's'));
    } catch (const std::runtime_error &) {
      threw = true;
    }
    check(threw);
  }
  // Device arg1 = 0 is rejected; huge values clamp instead of overflowing.
  {
    FakeTransport t(key, false);
    t.cnxn_maxdata = 0;
    AdbConnection c(t, key);
    bool threw = false;
    try {
      c.connect();
    } catch (const std::runtime_error &) {
      threw = true;
    }
    check(threw && !c.is_ready());
    check(c.effective_maxdata() == 4096);
  }
  {
    FakeTransport t(key, false);
    t.cnxn_maxdata = 0xffffffffu;
    AdbConnection c(t, key);
    c.connect();
    check(c.is_ready() && c.effective_maxdata() == kMaxDataV2);
    c.disconnect();
  }
  // A non-shell_v2 device asking for less than 4 KiB stays at its own value.
  {
    FakeTransport t(key, false);
    t.cnxn_maxdata = 2048;
    t.cnxn_banner = "device::features=cmd;";
    AdbConnection c(t, key);
    c.connect();
    check(c.effective_maxdata() == 2048);
    c.disconnect();
  }
  // Reconnect on the same object: a 64 KiB session followed by a non-v2
  // device must not retain the enlarged maxdata.
  {
    FakeTransport t(key, false);
    t.cnxn_maxdata = 65536;
    AdbConnection c(t, key);
    c.connect();
    check(c.effective_maxdata() == 65536);
    c.disconnect();
    t.cnxn_maxdata = 65536;
    t.cnxn_banner = "device::features=cmd;";
    c.connect();
    check(c.effective_maxdata() == 4096);
    c.disconnect();
  }
  // Non-shell_v2 device that advertises 64 KiB: our writes stay at 4 KiB.
  {
    FakeTransport t(key, false, true);
    t.cnxn_maxdata = 65536;
    t.cnxn_banner = "device::features=cmd;";
    AdbConnection c(t, key);
    c.connect();
    check(c.effective_maxdata() == 4096);
    c.open_stream("sync:");
    Bytes payload(9000, 'x');
    c.write_stream(payload);
    check(t.uploads.size() == 3);
    check(t.uploads[0].size() == 4096 && t.uploads[1].size() == 4096 &&
          t.uploads[2].size() == 808);
    check(c.read_stream() == Bytes{'i'});
    c.close_stream();
  }
  // Transport failure after 64 KiB negotiation clears ready and resets
  // maxdata back to 4 KiB (no stale enlarged value when !ready).
  {
    FakeTransport t(key, false, true);
    t.cnxn_maxdata = 65536;
    AdbConnection c(t, key);
    c.connect();
    check(c.is_ready() && c.effective_maxdata() == 65536);
    c.open_stream("sync:");
    check(c.read_stream() == Bytes{'i'});
    bool threw = false;
    try {
      c.read_stream();
    } catch (const std::runtime_error &) {
      threw = true;
    }
    check(threw && !c.is_ready() && c.effective_maxdata() == 4096);
  }
  // A peer packet larger than our advertised 64 KiB receive budget is
  // rejected at the header check.
  {
    FakeTransport t(key, false, true);
    t.cnxn_maxdata = 65536;
    AdbConnection c(t, key);
    c.connect();
    c.open_stream("sync:");
    check(c.read_stream() == Bytes{'i'});
    t.push_raw({A_WRTE, 1, 2, Bytes(65536 + 1, 'z')});
    bool threw = false;
    try {
      c.read_stream();
    } catch (const std::runtime_error &) {
      threw = true;
    }
    check(threw);
    c.disconnect();
    check(c.effective_maxdata() == 4096);
  }
}
