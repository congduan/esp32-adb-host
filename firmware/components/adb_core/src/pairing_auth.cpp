// Ported from packages/modules/adb/pairing_auth/pairing_auth.cpp and
// packages/modules/adb/pairing_auth/aes_128_gcm.cpp (AOSP, Apache-2.0).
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
#include "pairing_auth.h"
#include "spake2.h"
#include <mbedtls/cipher.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <cstring>

namespace adb {
namespace {

constexpr size_t kAesKeyLength = 16;
constexpr size_t kGcmTagLength = 16;
constexpr size_t kGcmNonceLength = 12;

const uint8_t kClientName[] = "adb pair client";
const uint8_t kServerName[] = "adb pair server";

const uint8_t kHkdfInfo[] = "adb pairing_auth aes-128-gcm key";

// HKDF-SHA256 (RFC 5869) using mbedTLS HMAC so it works with every mbedTLS
// configuration (both host 2.x and IDF 3.x).
bool hkdf_sha256(const uint8_t *ikm, size_t ikm_len, const uint8_t *salt,
                 size_t salt_len, const uint8_t *info, size_t info_len,
                 uint8_t *out, size_t out_len) {
  const mbedtls_md_info_t *md =
      mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (!md)
    return false;
  uint8_t zero_salt[32] = {};
  if (!salt || salt_len == 0) {
    salt = zero_salt;
    salt_len = sizeof(zero_salt);
  }
  uint8_t prk[32];
  if (mbedtls_md_hmac(md, salt, salt_len, ikm, ikm_len, prk) != 0)
    return false;

  uint8_t t[32];
  size_t t_len = 0;
  size_t produced = 0;
  uint8_t counter = 1;
  while (produced < out_len) {
    uint8_t input[32 + 64 + 1];
    size_t input_len = 0;
    if (t_len) {
      memcpy(input, t, t_len);
      input_len += t_len;
    }
    if (info_len > 64)
      return false;
    if (info_len) {
      memcpy(input + input_len, info, info_len);
      input_len += info_len;
    }
    input[input_len++] = counter++;
    if (mbedtls_md_hmac(md, prk, sizeof(prk), input, input_len, t) != 0)
      return false;
    t_len = sizeof(t);
    size_t take = out_len - produced;
    if (take > sizeof(t))
      take = sizeof(t);
    memcpy(out + produced, t, take);
    produced += take;
  }
  return true;
}

void write_nonce(uint8_t nonce[kGcmNonceLength], uint64_t seq) {
  memset(nonce, 0, kGcmNonceLength);
  for (int i = 0; i < 8; ++i) {
    nonce[i] = uint8_t(seq & 0xff);
    seq >>= 8;
  }
}

} // namespace

struct PairingAuth::Impl {
  Role role;
  Spake2 spake2;
  Bytes our_msg;
  Bytes spake_key;
  bool cipher_attempted = false;
  bool cipher_ready = false;
  mbedtls_gcm_context gcm;
  uint64_t enc_sequence = 0;
  uint64_t dec_sequence = 0;

  Impl(Role r, const uint8_t *pswd, size_t pswd_len)
      : role(r),
        spake2(r == Role::Client ? Spake2Role::Alice : Spake2Role::Bob,
               r == Role::Client ? kClientName : kServerName,
               r == Role::Client ? sizeof(kClientName) : sizeof(kServerName),
               r == Role::Client ? kServerName : kClientName,
               r == Role::Client ? sizeof(kServerName) : sizeof(kClientName)) {
    mbedtls_gcm_init(&gcm);
    uint8_t msg[Spake2::kMsgSize];
    if (spake2.generate_msg(pswd, pswd_len, msg)) {
      our_msg.assign(msg, msg + sizeof(msg));
    }
  }

  ~Impl() { mbedtls_gcm_free(&gcm); }
};

PairingAuth::PairingAuth(Role role, const Bytes &password)
    : impl_(new Impl(role, password.data(), password.size())) {}

PairingAuth::~PairingAuth() = default;

const Bytes &PairingAuth::msg() const { return impl_->our_msg; }

bool PairingAuth::init_cipher(const Bytes &their_msg) {
  if (impl_->cipher_attempted)
    return false;
  impl_->cipher_attempted = true;
  if (their_msg.empty() || their_msg.size() > Spake2::kMsgSize)
    return false;

  uint8_t key_material[Spake2::kKeySize];
  size_t key_material_len = 0;
  if (!impl_->spake2.process_msg(their_msg.data(), their_msg.size(),
                                 key_material, &key_material_len))
    return false;
  if (key_material_len != Spake2::kKeySize)
    return false;
  impl_->spake_key.assign(key_material, key_material + key_material_len);

  uint8_t key[kAesKeyLength];
  if (!hkdf_sha256(key_material, key_material_len, nullptr, 0, kHkdfInfo,
                   sizeof(kHkdfInfo) - 1, key, sizeof(key)))
    return false;
  if (mbedtls_gcm_setkey(&impl_->gcm, MBEDTLS_CIPHER_ID_AES, key,
                         unsigned(kAesKeyLength * 8)) != 0)
    return false;

  impl_->cipher_ready = true;
  impl_->enc_sequence = 0;
  impl_->dec_sequence = 0;
  return true;
}

bool PairingAuth::encrypt(const uint8_t *in, size_t len, Bytes &out) {
  out.clear();
  if (!impl_->cipher_ready || !in || len == 0)
    return false;
  Bytes result(len + kGcmTagLength);
  uint8_t nonce[kGcmNonceLength];
  write_nonce(nonce, impl_->enc_sequence);
  int rc = mbedtls_gcm_crypt_and_tag(
      &impl_->gcm, MBEDTLS_GCM_ENCRYPT, len, nonce, sizeof(nonce), nullptr, 0,
      in, result.data(), kGcmTagLength, result.data() + len);
  if (rc != 0)
    return false;
  ++impl_->enc_sequence;
  out.swap(result);
  return true;
}

bool PairingAuth::decrypt(const uint8_t *in, size_t len, Bytes &out) {
  out.clear();
  if (!impl_->cipher_ready || !in || len <= kGcmTagLength)
    return false;
  size_t plain_len = len - kGcmTagLength;
  Bytes result(plain_len);
  uint8_t nonce[kGcmNonceLength];
  write_nonce(nonce, impl_->dec_sequence);
  int rc = mbedtls_gcm_auth_decrypt(
      &impl_->gcm, plain_len, nonce, sizeof(nonce), nullptr, 0,
      in + plain_len, kGcmTagLength, in, result.data());
  if (rc != 0)
    return false;
  ++impl_->dec_sequence;
  out.swap(result);
  return true;
}

Bytes PairingAuth::encrypt(const Bytes &data) {
  Bytes out;
  if (!encrypt(data.data(), data.size(), out))
    return Bytes();
  return out;
}

Bytes PairingAuth::decrypt(const Bytes &data) {
  Bytes out;
  if (!decrypt(data.data(), data.size(), out))
    return Bytes();
  return out;
}

size_t PairingAuth::safe_encrypted_size(size_t len) const {
  return len + kGcmTagLength;
}

size_t PairingAuth::safe_decrypted_size(size_t len) const {
  // AOSP's Aes128Gcm::DecryptedSize() returns the input size (the EVP_AEAD
  // output buffer bound); the actual plaintext is len - 16.
  return len;
}

bool PairingAuth::cipher_ready() const { return impl_->cipher_ready; }

const Bytes &PairingAuth::spake_key() const { return impl_->spake_key; }

} // namespace adb
