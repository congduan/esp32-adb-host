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
  size_t start = 0;
  while (start <= value.size() && out.size() < kMaxFeatures) {
    size_t pos = value.find(',', start);
    std::string token = trim(value.substr(
        start, pos == std::string::npos ? std::string::npos : pos - start));
    if (!token.empty() &&
        std::find(out.begin(), out.end(), token) == out.end())
      out.push_back(std::move(token));
    if (pos == std::string::npos)
      break;
    start = pos + 1;
  }
  return out;
}
} // namespace
BannerInfo parse_banner(const std::string &banner) {
  BannerInfo info;
  // Scan at most kMaxBannerLen bytes and slice segments directly: this avoids
  // unbounded temporary vectors of short strings from internal DRAM.
  const std::string s = banner.size() > kMaxBannerLen
                            ? banner.substr(0, kMaxBannerLen)
                            : banner;
  const size_t c1 = s.find(':');
  info.type = s.substr(0, c1);
  const size_t c2 = s.find(':', c1 == std::string::npos ? c1 : c1 + 1);
  if (c2 == std::string::npos)
    return info;
  const size_t c3 = s.find(':', c2 + 1);
  const size_t props_end = c3 == std::string::npos ? s.size() : c3;
  // The property list is the third colon-delimited field; each valid
  // "features=" property replaces (not merges) the feature set, later wins.
  size_t pos = c2 + 1;
  while (pos < props_end) {
    size_t semi = s.find(';', pos);
    if (semi == std::string::npos || semi > props_end)
      semi = props_end;
    const size_t eq = s.find('=', pos);
    if (eq < semi && s.find('=', eq + 1) >= semi &&
        eq - pos == 8 && s.compare(pos, 8, "features") == 0)
      info.features = parse_features(s.substr(eq + 1, semi - eq - 1));
    pos = semi + 1;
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
