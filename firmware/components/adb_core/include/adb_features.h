// Ported from packages/modules/adb/adb.cpp (AOSP, Apache-2.0).
/*
 * Copyright (C) 2007 The Android Open Source Project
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
#include <cstddef>
#include <string>
#include <vector>
namespace adb {
// Upper bounds for untrusted A_CNXN banners so small internal DRAM cannot be
// exhausted and feature parsing stays linear in bounded work.
constexpr size_t kMaxBannerLen = 4096;
constexpr size_t kMaxFeatures = 64;
// Feature name advertised by peers that implement the shell v2 protocol
// (stdout/stderr/exit frames).
constexpr const char *kFeatureShellV2 = "shell_v2";
// Features this host actually implements. Keep in sync with the service paths
// in adb_connection.cpp; do not advertise unimplemented features.
constexpr const char *const kHostFeatures[] = {kFeatureShellV2};
constexpr size_t kHostFeatureCount =
    sizeof(kHostFeatures) / sizeof(kHostFeatures[0]);

struct BannerInfo {
  std::string type;
  std::vector<std::string> features;
};

// Parses an ADB CNXN banner ("<type>::<key>=<value>;..."). Input is truncated
// to kMaxBannerLen; only the features key is retained, capped at kMaxFeatures,
// with tokens trimmed, empty tokens dropped and deduplicated.
BannerInfo parse_banner(const std::string &banner);
bool has_feature(const BannerInfo &info, const char *name);
// Builds the CNXN banner sent by this host from kHostFeatures.
std::string host_banner();
} // namespace adb
