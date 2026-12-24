// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
#pragma once
#include <cstddef>
#include <string>
#include <utility>
#include <vector>
namespace adb {

constexpr size_t kMaxPackageNameLen = 255;
constexpr size_t kMaxSettingsKeyLen = 64;
constexpr size_t kMaxSettingsValueLen = 64;
constexpr size_t kMaxPropKeyLen = 64;
constexpr size_t kMaxPackages = 512;

constexpr const char *kDeviceInfoKeys[] = {
    "ro.product.model",
    "ro.product.manufacturer",
    "ro.build.version.release",
    "ro.build.version.sdk",
    "ro.serialno",
};
constexpr size_t kDeviceInfoKeyCount =
    sizeof(kDeviceInfoKeys) / sizeof(kDeviceInfoKeys[0]);

std::string trim(const std::string &s);
// Returns -1 when the text is not a non-negative decimal integer.
int parse_exit(const std::string &s);

bool is_valid_package_name(const std::string &name);
bool is_valid_settings_namespace(const std::string &ns);
bool is_valid_settings_key(const std::string &key);
bool is_valid_settings_value(const std::string &value);
bool is_valid_prop_key(const std::string &key);

bool build_force_stop(const std::string &package, std::string &out);
bool build_settings_get(const std::string &ns, const std::string &key,
                        std::string &out);
bool build_settings_put(const std::string &ns, const std::string &key,
                        const std::string &value, std::string &out);
bool build_settings_delete(const std::string &ns, const std::string &key,
                           std::string &out);
bool build_getprop(const std::string &key, std::string &out);

struct PackageList {
  std::vector<std::string> packages;
  bool truncated = false;
};

PackageList parse_packages(const std::string &text,
                           size_t limit = kMaxPackages);
std::vector<std::pair<std::string, std::string>>
parse_key_values(const std::string &text);

} // namespace adb
