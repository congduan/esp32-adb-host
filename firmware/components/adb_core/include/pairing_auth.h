// Ported from packages/modules/adb/pairing_auth/pairing_auth.cpp (AOSP, Apache-2.0).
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
#pragma once
#include "adb_protocol.h"
#include <cstddef>
#include <cstdint>
#include <memory>

namespace adb {

// SPAKE2 + AES-128-GCM wrapper for the ADB pairing protocol.
class PairingAuth {
public:
  enum class Role {
    Client,
    Server,
  };

  // Password must be non-empty.
  PairingAuth(Role role, const Bytes &password);
  ~PairingAuth();
  PairingAuth(const PairingAuth &) = delete;
  PairingAuth &operator=(const PairingAuth &) = delete;

  // Returns our 32-byte SPAKE2 message.
  const Bytes &msg() const;

  // Processes the peer's message and initializes the cipher. Can only be
  // attempted once.
  bool init_cipher(const Bytes &their_msg);

  // Encrypts data. Returns an empty vector on failure.
  Bytes encrypt(const Bytes &data);
  // Decrypts data. Returns an empty vector on failure.
  Bytes decrypt(const Bytes &data);

  bool encrypt(const uint8_t *in, size_t len, Bytes &out);
  bool decrypt(const uint8_t *in, size_t len, Bytes &out);

  // Buffer size needed to encrypt/decrypt. SafeDecryptedSize follows AOSP's
  // EVP_AEAD sizing (buffer size == input size); the decrypted output is
  // input length minus the 16-byte tag.
  size_t safe_encrypted_size(size_t len) const;
  size_t safe_decrypted_size(size_t len) const;

  bool cipher_ready() const;
  // Raw 64-byte SPAKE2 key material (available after init_cipher succeeds).
  const Bytes &spake_key() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace adb
