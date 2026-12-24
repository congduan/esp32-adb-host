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
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace adb {

enum class Spake2Role {
  Alice,
  Bob,
};

// SPAKE2 (draft-irtf-cfrg-spake2) over Ed25519, matching BoringSSL's
// SPAKE2_CTX / SPAKE2_generate_msg / SPAKE2_process_msg semantics.
class Spake2 {
public:
  static constexpr size_t kMsgSize = 32;
  static constexpr size_t kKeySize = 64;

  Spake2(Spake2Role role, const uint8_t *my_name, size_t my_name_len,
         const uint8_t *their_name, size_t their_name_len);

  // Generates our public message using the shared password. Can only be
  // called once.
  bool generate_msg(const uint8_t *password, size_t password_len,
                    uint8_t out[kMsgSize]);

  // Processes the peer's 32-byte message and writes the 64-byte shared key.
  bool process_msg(const uint8_t *their_msg, size_t their_msg_len,
                   uint8_t out_key[kKeySize],
                   size_t *out_key_len = nullptr);

  const uint8_t *my_msg() const { return my_msg_; }

private:
  enum class State { Init, MsgGenerated, KeyGenerated };

  Spake2Role role_;
  State state_ = State::Init;
  std::vector<uint8_t> my_name_;
  std::vector<uint8_t> their_name_;
  uint8_t private_key_[32] = {};
  uint8_t password_hash_[64] = {};
  uint8_t password_scalar_[32] = {};
  uint8_t my_msg_[kMsgSize] = {};
};

} // namespace adb
