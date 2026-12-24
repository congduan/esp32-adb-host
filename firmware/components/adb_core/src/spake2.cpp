// Port of boringssl crypto/curve25519/spake25519.cc.
/*
 * Copyright 2016 The BoringSSL Authors
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     https://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#include "spake2.h"
#include "ed25519_group.h"
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/entropy.h>
#include <mbedtls/sha512.h>
#include <cstring>

namespace adb {
namespace {

// Compressed M and N points from BoringSSL spake25519.cc.
const uint8_t kSpakeM[32] = {0x5a, 0xda, 0x7e, 0x4b, 0xf6, 0xdd, 0xd9, 0xad,
                             0xb6, 0x62, 0x6d, 0x32, 0x13, 0x1c, 0x6b, 0x5c,
                             0x51, 0xa1, 0xe3, 0x47, 0xa3, 0x47, 0x8f, 0x53,
                             0xcf, 0xcf, 0x44, 0x1b, 0x88, 0xee, 0xd1, 0x2e};
const uint8_t kSpakeN[32] = {0x10, 0xe3, 0xdf, 0x0a, 0xe3, 0x7d, 0x8e, 0x7a,
                             0x99, 0xb5, 0xfe, 0x74, 0xb4, 0x46, 0x72, 0x10,
                             0x3d, 0xbd, 0xdc, 0xbd, 0x06, 0xaf, 0x68, 0x0d,
                             0x71, 0x32, 0x9a, 0x11, 0x69, 0x3b, 0xc7, 0x78};

// kOrder is the order of the prime-order subgroup of curve25519, little-endian.
const uint8_t kOrder[32] = {0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58,
                            0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                            0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10};

// left_shift_3 sets `n` to `n`*8, where `n` is represented in little-endian
// order.
void left_shift_3(uint8_t n[32]) {
  uint8_t carry = 0;
  for (size_t i = 0; i < 32; i++) {
    const uint8_t next_carry = n[i] >> 5;
    n[i] = (n[i] << 3) | carry;
    carry = next_carry;
  }
}

void add_scalar(uint8_t dest[32], const uint8_t src[32]) {
  uint16_t carry = 0;
  for (size_t i = 0; i < 32; i++) {
    uint16_t sum = uint16_t(dest[i]) + src[i] + carry;
    dest[i] = uint8_t(sum);
    carry = sum >> 8;
  }
}

void sha512(const uint8_t *data, size_t len, uint8_t out[64]) {
  mbedtls_sha512_context ctx;
  mbedtls_sha512_init(&ctx);
  mbedtls_sha512_starts(&ctx, 0);
  mbedtls_sha512_update(&ctx, data, len);
  mbedtls_sha512_finish(&ctx, out);
  mbedtls_sha512_free(&ctx);
}

bool random_bytes(uint8_t *out, size_t len) {
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);
  const uint8_t personalization[] = "esp32-adb-host spake2";
  int rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy,
                                 personalization, sizeof(personalization) - 1);
  if (rc == 0)
    rc = mbedtls_ctr_drbg_random(&drbg, out, len);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&entropy);
  return rc == 0;
}

void update_with_length_prefix(mbedtls_sha512_context *sha, const uint8_t *data,
                               size_t len) {
  uint8_t len_le[8];
  size_t l = len;
  for (unsigned i = 0; i < 8; i++) {
    len_le[i] = uint8_t(l & 0xff);
    l >>= 8;
  }
  mbedtls_sha512_update(sha, len_le, sizeof(len_le));
  if (len)
    mbedtls_sha512_update(sha, data, len);
}

} // namespace

Spake2::Spake2(Spake2Role role, const uint8_t *my_name, size_t my_name_len,
               const uint8_t *their_name, size_t their_name_len)
    : role_(role), my_name_(my_name, my_name + my_name_len),
      their_name_(their_name, their_name + their_name_len) {}

bool Spake2::generate_msg(const uint8_t *password, size_t password_len,
                          uint8_t out[kMsgSize]) {
  if (state_ != State::Init || !out)
    return false;

  uint8_t private_tmp[64];
  if (!random_bytes(private_tmp, sizeof(private_tmp)))
    return false;
  ed25519::scalar_reduce(private_tmp);
  // Multiply by the cofactor (eight) so that it will be cleared when
  // operating on the peer's point later in the protocol.
  left_shift_3(private_tmp);
  memcpy(private_key_, private_tmp, sizeof(private_key_));

  ed25519::Point P;
  ed25519::scalarmult_base(P, private_key_);

  // mask = h(password) * <N or M>.
  uint8_t password_tmp[64];
  sha512(password, password_len, password_tmp);
  memcpy(password_hash_, password_tmp, sizeof(password_hash_));
  ed25519::scalar_reduce(password_tmp);

  // Unilateral fix for the historical omitted left_shift_3 after scalar
  // reduction: add multiples of the prime order so the low three bits of the
  // password scalar are cleared.
  uint8_t password_scalar[32];
  memcpy(password_scalar, password_tmp, sizeof(password_scalar));

  uint8_t order[32];
  memcpy(order, kOrder, sizeof(order));
  if (password_scalar[0] & 1)
    add_scalar(password_scalar, order);
  add_scalar(order, order); // 2l
  if (password_scalar[0] & 2)
    add_scalar(password_scalar, order);
  add_scalar(order, order); // 4l
  if (password_scalar[0] & 4)
    add_scalar(password_scalar, order);

  memcpy(password_scalar_, password_scalar, sizeof(password_scalar_));

  ed25519::Point mask_point;
  const uint8_t *mask_encoded = (role_ == Spake2Role::Alice) ? kSpakeM : kSpakeN;
  if (!ed25519::point_unpack(mask_point, mask_encoded))
    return false;
  ed25519::Point mask;
  ed25519::scalarmult(mask, mask_point, password_scalar_);

  // P* = P + mask.
  ed25519::Point pstar;
  ed25519::point_add(pstar, P, mask);
  ed25519::point_pack(my_msg_, pstar);

  memcpy(out, my_msg_, sizeof(my_msg_));
  state_ = State::MsgGenerated;
  return true;
}

bool Spake2::process_msg(const uint8_t *their_msg, size_t their_msg_len,
                         uint8_t out_key[kKeySize], size_t *out_key_len) {
  if (state_ != State::MsgGenerated || their_msg_len != kMsgSize ||
      !their_msg || !out_key)
    return false;

  ed25519::Point Qstar;
  if (!ed25519::point_unpack(Qstar, their_msg)) {
    // Point received from peer was not on the curve.
    return false;
  }

  // Unmask peer's value.
  ed25519::Point peers_mask_point;
  const uint8_t *peers_mask_encoded =
      (role_ == Spake2Role::Alice) ? kSpakeN : kSpakeM;
  if (!ed25519::point_unpack(peers_mask_point, peers_mask_encoded))
    return false;
  ed25519::Point peers_mask;
  ed25519::scalarmult(peers_mask, peers_mask_point, password_scalar_);

  ed25519::Point neg_mask, Q;
  ed25519::point_neg(neg_mask, peers_mask);
  ed25519::point_add(Q, Qstar, neg_mask);

  ed25519::Point dh_shared;
  ed25519::scalarmult(dh_shared, Q, private_key_);
  uint8_t dh_shared_encoded[32];
  ed25519::point_pack(dh_shared_encoded, dh_shared);

  mbedtls_sha512_context sha;
  mbedtls_sha512_init(&sha);
  mbedtls_sha512_starts(&sha, 0);
  if (role_ == Spake2Role::Alice) {
    update_with_length_prefix(&sha, my_name_.data(), my_name_.size());
    update_with_length_prefix(&sha, their_name_.data(), their_name_.size());
    update_with_length_prefix(&sha, my_msg_, sizeof(my_msg_));
    update_with_length_prefix(&sha, their_msg, kMsgSize);
  } else {
    update_with_length_prefix(&sha, their_name_.data(), their_name_.size());
    update_with_length_prefix(&sha, my_name_.data(), my_name_.size());
    update_with_length_prefix(&sha, their_msg, kMsgSize);
    update_with_length_prefix(&sha, my_msg_, sizeof(my_msg_));
  }
  update_with_length_prefix(&sha, dh_shared_encoded, sizeof(dh_shared_encoded));
  update_with_length_prefix(&sha, password_hash_, sizeof(password_hash_));

  uint8_t key[64];
  mbedtls_sha512_finish(&sha, key);
  mbedtls_sha512_free(&sha);

  memcpy(out_key, key, kKeySize);
  if (out_key_len)
    *out_key_len = kKeySize;
  state_ = State::KeyGenerated;
  return true;
}

} // namespace adb
