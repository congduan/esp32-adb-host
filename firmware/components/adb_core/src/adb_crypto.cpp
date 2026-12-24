// Ported from packages/modules/adb/client/auth.cpp (AOSP, Apache-2.0).
// Public-key export also follows crypto/rsa_2048_key.cpp.
/*
 * Copyright (C) 2019 The Android Open Source Project
 * Copyright (C) 2012 The Android Open Source Project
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
#include "adb_crypto.h"

#include <mbedtls/base64.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <mbedtls/rsa.h>
#include <mbedtls/version.h>
#include <mbedtls/x509_crt.h>

#include <cstdio>
#include <stdexcept>
namespace adb {
static void ok(int rc) {
  if (rc)
    throw std::runtime_error("mbedTLS error: " + std::to_string(rc));
}
struct Crypto::Impl {
  mbedtls_pk_context key;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context rng;
  Impl() {
    mbedtls_pk_init(&key);
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&rng);
  }
  ~Impl() {
    mbedtls_pk_free(&key);
    mbedtls_ctr_drbg_free(&rng);
    mbedtls_entropy_free(&entropy);
  }
};
Crypto::Crypto() : p(new Impl) {
  const unsigned char tag[] = "esp32-adb-host";
  ok(mbedtls_ctr_drbg_seed(&p->rng, mbedtls_entropy_func, &p->entropy, tag, sizeof(tag) - 1));
}
Crypto::~Crypto() = default;
void Crypto::generate_rsa2048() {
  mbedtls_pk_free(&p->key);
  mbedtls_pk_init(&p->key);
  ok(mbedtls_pk_setup(&p->key, mbedtls_pk_info_from_type(MBEDTLS_PK_RSA)));
  ok(mbedtls_rsa_gen_key(mbedtls_pk_rsa(p->key), mbedtls_ctr_drbg_random, &p->rng, 2048, 65537));
}
void Crypto::import_pem(const std::string& s) {
  mbedtls_pk_free(&p->key);
  mbedtls_pk_init(&p->key);
#if MBEDTLS_VERSION_MAJOR >= 3
  ok(mbedtls_pk_parse_key(&p->key, (const unsigned char*)s.c_str(), s.size() + 1, nullptr, 0,
                          mbedtls_ctr_drbg_random, &p->rng));
#else
  ok(mbedtls_pk_parse_key(&p->key, (const unsigned char*)s.c_str(), s.size() + 1, nullptr, 0));
#endif
  if (!mbedtls_pk_can_do(&p->key, MBEDTLS_PK_RSA) || mbedtls_pk_get_bitlen(&p->key) != 2048)
    throw std::invalid_argument("RSA-2048 required");
  ok(mbedtls_rsa_check_privkey(mbedtls_pk_rsa(p->key)));
}
std::string Crypto::export_pem() const {
  std::vector<unsigned char> b(4096);
  ok(mbedtls_pk_write_key_pem(&p->key, b.data(), b.size()));
  return (char*)b.data();
}
Bytes Crypto::adb_sign_token(const Bytes& t) {
  if (t.size() != 20 || mbedtls_pk_get_bitlen(&p->key) != 2048)
    throw std::invalid_argument("RSA-2048 / token20 required");
  Bytes sig(256);
  auto* r = mbedtls_pk_rsa(p->key);
#if MBEDTLS_VERSION_MAJOR >= 3
  ok(mbedtls_rsa_pkcs1_sign(r, mbedtls_ctr_drbg_random, &p->rng, MBEDTLS_MD_SHA1, 20, t.data(),
                            sig.data()));
#else
  ok(mbedtls_rsa_pkcs1_sign(r, mbedtls_ctr_drbg_random, &p->rng, MBEDTLS_RSA_PRIVATE,
                            MBEDTLS_MD_SHA1, 20, t.data(), sig.data()));
#endif
  return sig;
}
struct Mpi {
  mbedtls_mpi v;
  Mpi() { mbedtls_mpi_init(&v); }
  ~Mpi() { mbedtls_mpi_free(&v); }
};
std::string Crypto::encode_adb_public_key() const {
  if (mbedtls_pk_get_bitlen(&p->key) != 2048)
    throw std::invalid_argument("RSA-2048 required");
  Mpi n, e, rr;
  ok(mbedtls_rsa_export(mbedtls_pk_rsa(p->key), &n.v, nullptr, nullptr, nullptr, &e.v));
  Bytes b(524);
  put32(b.data(), 64);
  ok(mbedtls_mpi_write_binary_le(&n.v, b.data() + 8, 256));
  uint32_t low = get32(b.data() + 8), inv = 1;
  for (int i = 0; i < 5; ++i) inv *= 2 - low * inv;
  put32(b.data() + 4, 0 - inv);
  ok(mbedtls_mpi_lset(&rr.v, 1));
  ok(mbedtls_mpi_shift_l(&rr.v, 4096));
  ok(mbedtls_mpi_mod_mpi(&rr.v, &rr.v, &n.v));
  ok(mbedtls_mpi_write_binary_le(&rr.v, b.data() + 264, 256));
  ok(mbedtls_mpi_write_binary_le(&e.v, b.data() + 520, 4));
  unsigned char out[704];
  size_t len = 0;
  ok(mbedtls_base64_encode(out, sizeof out, &len, b.data(), b.size()));
  return std::string((char*)out, len) + " esp32-adb-host";
}
std::string Crypto::public_key_fingerprint() const {
  auto pub = encode_adb_public_key();
  auto split = pub.find(' ');
  auto key = pub.substr(0, split == std::string::npos ? pub.size() : split);
  const mbedtls_md_info_t* info = mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!info)
    throw std::runtime_error("SHA-256 unavailable");
  unsigned char digest[32];
  ok(mbedtls_md(info, (const unsigned char*)key.data(), key.size(), digest));
  char hex[17];
  for (int i = 0; i < 8; ++i) std::snprintf(hex + i * 2, 3, "%02x", digest[i]);
  return std::string(hex, 16);
}
// Reference: packages/modules/adb/crypto/x509_generator.cpp.
std::string Crypto::cert_pem() const {
  struct Writer {
    mbedtls_x509write_cert crt;
    mbedtls_mpi serial;
    Writer() {
      mbedtls_x509write_crt_init(&crt);
      mbedtls_mpi_init(&serial);
    }
    ~Writer() {
      mbedtls_x509write_crt_free(&crt);
      mbedtls_mpi_free(&serial);
    }
  } w;
  mbedtls_x509write_crt_set_version(&w.crt, MBEDTLS_X509_CRT_VERSION_3);
#if MBEDTLS_VERSION_MAJOR >= 3
  unsigned char serial = 1;
  ok(mbedtls_x509write_crt_set_serial_raw(&w.crt, &serial, 1));
#else
  ok(mbedtls_mpi_lset(&w.serial, 1));
  ok(mbedtls_x509write_crt_set_serial(&w.crt, &w.serial));
#endif
  mbedtls_x509write_crt_set_md_alg(&w.crt, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&w.crt, &p->key);
  mbedtls_x509write_crt_set_issuer_key(&w.crt, &p->key);
  ok(mbedtls_x509write_crt_set_subject_name(&w.crt, "C=US,O=Android,CN=Adb"));
  ok(mbedtls_x509write_crt_set_issuer_name(&w.crt, "C=US,O=Android,CN=Adb"));
  ok(mbedtls_x509write_crt_set_validity(&w.crt, "20260101000000", "20360101000000"));
  ok(mbedtls_x509write_crt_set_basic_constraints(&w.crt, 1, -1));
  ok(mbedtls_x509write_crt_set_key_usage(&w.crt, MBEDTLS_X509_KU_KEY_CERT_SIGN |
                                                     MBEDTLS_X509_KU_CRL_SIGN |
                                                     MBEDTLS_X509_KU_DIGITAL_SIGNATURE));
  ok(mbedtls_x509write_crt_set_subject_key_identifier(&w.crt));
  std::vector<unsigned char> pem(4096);
  ok(mbedtls_x509write_crt_pem(&w.crt, pem.data(), pem.size(), mbedtls_ctr_drbg_random, &p->rng));
  return reinterpret_cast<char*>(pem.data());
}
}  // namespace adb
