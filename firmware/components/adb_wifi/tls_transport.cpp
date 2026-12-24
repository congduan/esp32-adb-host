// Reference: packages/modules/adb/tls/tls_connection.cpp (Apache-2.0).
/*
 * Copyright (C) 2019 The Android Open Source Project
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
#include "tls_transport.h"

#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/error.h>
#include <mbedtls/ssl.h>

#include <algorithm>
#include <chrono>
struct TlsTransport::Impl {
  TcpTransport tcp;
  std::string cert_pem, key_pem, error;
  int handshake_ms;
  bool ready = false;
  bool defer_tls = false;
  const std::atomic<bool> *cancel = nullptr;
  mbedtls_ssl_context ssl;
  mbedtls_ssl_config conf;
  mbedtls_x509_crt cert;
  mbedtls_pk_context key;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context rng;
  using Clock = std::chrono::steady_clock;
  Clock::time_point deadline;
  Impl(std::string h, uint16_t port, std::string c, std::string k, int cm, int hm)
      : tcp(h, port, cm), cert_pem(c), key_pem(k), handshake_ms(hm) {
    mbedtls_ssl_init(&ssl);
    mbedtls_ssl_config_init(&conf);
    mbedtls_x509_crt_init(&cert);
    mbedtls_pk_init(&key);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&rng);
  }
  ~Impl() {
    mbedtls_ctr_drbg_free(&rng);
    mbedtls_entropy_free(&entropy);
  }
  int remaining() const {
    return std::max(
        0, int(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now())
                   .count()));
  }
  void start(int ms) { deadline = Clock::now() + std::chrono::milliseconds(std::max(0, ms)); }
  bool cancelled() const { return cancel && cancel->load(); }
  static int send(void* ctx, const unsigned char* b, size_t n) {
    auto& p = *static_cast<Impl*>(ctx);
    if (p.cancelled()) return MBEDTLS_ERR_SSL_TIMEOUT;
    int r = p.tcp.write(b, n, p.remaining());
    if (p.cancelled()) return MBEDTLS_ERR_SSL_TIMEOUT;
    return r > 0 ? r : r == 0 ? MBEDTLS_ERR_SSL_WANT_WRITE : MBEDTLS_ERR_SSL_INTERNAL_ERROR;
  }
  static int recv(void* ctx, unsigned char* b, size_t n) {
    auto& p = *static_cast<Impl*>(ctx);
    if (p.cancelled()) return MBEDTLS_ERR_SSL_TIMEOUT;
    int r = p.tcp.read(b, n, p.remaining());
    if (p.cancelled()) return MBEDTLS_ERR_SSL_TIMEOUT;
    return r > 0 ? r : r == 0 ? MBEDTLS_ERR_SSL_WANT_READ : MBEDTLS_ERR_SSL_CONN_EOF;
  }
  bool check(int r) {
    if (!r)
      return true;
    char b[180];
    mbedtls_strerror(r, b, sizeof b);
    error = b;
    return false;
  }
  template <class F>
  int run(F f) {
    int r;
    for (;;) {
      if (cancelled()) {
        error = "cancelled";
        return MBEDTLS_ERR_SSL_TIMEOUT;
      }
      r = f();
      if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE)
        return r;
      if (remaining() <= 0)
        return r;
    }
  }
};
TlsTransport::TlsTransport(std::string h, uint16_t port, std::string c, std::string k, int cm,
                           int hm, bool defer_tls)
    : p(new Impl(h, port, c, k, cm, hm)) { p->defer_tls = defer_tls; }
TlsTransport::~TlsTransport() {
  close();
}
bool TlsTransport::open() {
  if (is_connected())
    return true;
  close();
  p->error.clear();
  if (p->cancelled()) {
    p->error = "cancelled";
    return false;
  }
  mbedtls_ctr_drbg_free(&p->rng);
  mbedtls_ctr_drbg_init(&p->rng);
  if (!p->tcp.open()) {
    p->error = p->cancelled() ? "cancelled" : "TCP connect failed/timeout";
    return false;
  }
  if (p->cancelled()) {
    p->error = "cancelled";
    close();
    return false;
  }
  return p->defer_tls || upgrade_tls(p->handshake_ms);
}
void TlsTransport::set_cancel_flag(const std::atomic<bool>* flag) {
  p->cancel = flag;
  p->tcp.set_cancel_flag(flag);
}
bool TlsTransport::upgrade_tls(int timeout_ms) {
  if (p->ready) return true;
  if (!p->tcp.is_connected()) {
    p->error = "TLS upgrade requires connected TCP";
    return false;
  }
  p->start(timeout_ms);
  bool ok =
      p->check(mbedtls_ctr_drbg_seed(&p->rng, mbedtls_entropy_func, &p->entropy, nullptr, 0)) &&
      p->check(mbedtls_x509_crt_parse(&p->cert, (const unsigned char*)p->cert_pem.c_str(),
                                      p->cert_pem.size() + 1)) &&
      p->check(mbedtls_pk_parse_key(&p->key, (const unsigned char*)p->key_pem.c_str(),
                                    p->key_pem.size() + 1, nullptr, 0, mbedtls_ctr_drbg_random,
                                    &p->rng)) &&
      p->check(mbedtls_ssl_config_defaults(&p->conf, MBEDTLS_SSL_IS_CLIENT,
                                           MBEDTLS_SSL_TRANSPORT_STREAM,
                                           MBEDTLS_SSL_PRESET_DEFAULT));
  if (ok) {
    mbedtls_ssl_conf_min_tls_version(&p->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_max_tls_version(&p->conf, MBEDTLS_SSL_VERSION_TLS1_3);
    mbedtls_ssl_conf_authmode(&p->conf, MBEDTLS_SSL_VERIFY_NONE);
    mbedtls_ssl_conf_rng(&p->conf, mbedtls_ctr_drbg_random, &p->rng);
    ok = p->check(mbedtls_ssl_conf_own_cert(&p->conf, &p->cert, &p->key)) &&
         p->check(mbedtls_ssl_setup(&p->ssl, &p->conf));
  }
  if (ok) {
    mbedtls_ssl_set_bio(&p->ssl, p.get(), Impl::send, Impl::recv, nullptr);
    int r = p->run([&] { return mbedtls_ssl_handshake(&p->ssl); });
    ok = p->check(r);
    if ((r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) && !p->remaining())
      p->error = "TLS handshake timeout";
    if (p->cancelled()) {
      p->error = "cancelled";
      ok = false;
    }
  }
  if (!ok) {
    close();
    return false;
  }
  p->ready = true;
  return true;
}
void TlsTransport::close() {
  if (p->ready) {
    p->start(100);
    mbedtls_ssl_close_notify(&p->ssl);
  }
  p->ready = false;
  p->tcp.close();
  mbedtls_ssl_free(&p->ssl);
  mbedtls_ssl_init(&p->ssl);
  mbedtls_ssl_config_free(&p->conf);
  mbedtls_ssl_config_init(&p->conf);
  mbedtls_x509_crt_free(&p->cert);
  mbedtls_x509_crt_init(&p->cert);
  mbedtls_pk_free(&p->key);
  mbedtls_pk_init(&p->key);
}
bool TlsTransport::is_connected() const {
  return (p->ready || p->defer_tls) && p->tcp.is_connected();
}
std::string TlsTransport::error() const {
  return p->error;
}
bool TlsTransport::export_keying_material(uint8_t out[64]) {
  return p->ready && p->check(mbedtls_ssl_export_keying_material(&p->ssl, out, 64, "adb-label", 10,
                                                                 nullptr, 0, 0));
}
int TlsTransport::read(uint8_t* b, size_t n, int ms) {
  if (!n) return 0;
  if (!p->ready && p->defer_tls) return p->tcp.read(b, n, ms);
  if (!is_connected())
    return -1;
  p->start(ms);
  int r = p->run([&] { return mbedtls_ssl_read(&p->ssl, b, n); });
  if (p->cancelled()) {
    p->error = "cancelled";
    close();
    return -1;
  }
  if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE)
    return 0;
  if (r <= 0) {
    if (r == 0) p->error = "TLS peer closed";
    else p->check(r);
    close();
    return -1;
  }
  return r;
}
int TlsTransport::write(const uint8_t* b, size_t n, int ms) {
  if (!n) return 0;
  if (!p->ready && p->defer_tls) return p->tcp.write(b, n, ms);
  if (!is_connected())
    return -1;
  p->start(ms);
  int r = p->run([&] { return mbedtls_ssl_write(&p->ssl, b, n); });
  if (p->cancelled()) {
    p->error = "cancelled";
    close();
    return -1;
  }
  if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) {
    close();
    return 0;
  }
  if (r <= 0) {
    if (r == 0) p->error = "TLS peer closed";
    else p->check(r);
    close();
    return -1;
  }
  return r;
}
