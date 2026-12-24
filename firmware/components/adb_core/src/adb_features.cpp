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
#include "adb_features.h"
#include <algorithm>
#include <cctype>
namespace adb {
namespace {
std::vector<std::string> split(const std::string &s, char delim) {
  std::vector<std::string> out;
  size_t start = 0;
  for (;;) {
    size_t pos = s.find(delim, start);
    if (pos == std::string::npos) {
      out.push_back(s.substr(start));
      return out;
    }
    out.push_back(s.substr(start, pos - start));
    start = pos + 1;
  }
}
std::string trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
    ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
    --b;
  return s.substr(a, b - a);
}
std::vector<std::string> parse_features(const std::string &value) {
  std::vector<std::string> out;
  for (const auto &raw : split(value, ',')) {
    std::string token = trim(raw);
    if (token.empty())
      continue;
    if (std::find(out.begin(), out.end(), token) == out.end())
      out.push_back(std::move(token));
  }
  return out;
}
} // namespace
BannerInfo parse_banner(const std::string &banner) {
  BannerInfo info;
  auto pieces = split(banner, ':');
  if (pieces.empty())
    return info;
  info.type = pieces[0];
  // AOSP parses the property list from pieces[2] and replaces (not merges) the
  // feature set on each valid "features=" property; later properties win.
  if (pieces.size() <= 2)
    return info;
  for (const auto &prop : split(pieces[2], ';')) {
    if (prop.empty())
      continue;
    auto kv = split(prop, '=');
    if (kv.size() != 2)
      continue;
    if (kv[0] == "features")
      info.features = parse_features(kv[1]);
  }
  return info;
}
bool has_feature(const BannerInfo &info, const char *name) {
  if (!name)
    return false;
  return std::find(info.features.begin(), info.features.end(), name) !=
         info.features.end();
}
std::string host_banner() {
  std::string features;
  for (size_t i = 0; i < kHostFeatureCount; ++i) {
    if (i)
      features += ',';
    features += kHostFeatures[i];
  }
  return "host::features=" + features + ";";
}
} // namespace adb
