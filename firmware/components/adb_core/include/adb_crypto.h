// Ported from packages/modules/adb/client/auth.cpp (AOSP, Apache-2.0).
/*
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
#pragma once
#include <memory>
#include <string>

#include "adb_protocol.h"
namespace adb {
class Crypto {
  struct Impl;
  std::unique_ptr<Impl> p;

 public:
  Crypto();
  ~Crypto();
  Crypto(const Crypto&) = delete;
  Crypto& operator=(const Crypto&) = delete;
  void generate_rsa2048();
  void import_pem(const std::string&);
  std::string export_pem() const;
  std::string cert_pem() const;
  Bytes adb_sign_token(const Bytes&);
  std::string encode_adb_public_key() const;
  // First 16 lowercase hex digits of SHA-256 over the base64 ADB public key.
  std::string public_key_fingerprint() const;
};
}  // namespace adb
