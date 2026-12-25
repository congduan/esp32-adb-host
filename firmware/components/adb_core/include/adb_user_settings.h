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
#include <vector>
namespace adb {

// Validation limits match the SoftAP (esp_wifi_types.h) and NVS value bounds.
constexpr size_t kApSsidMaxLen = 32;
constexpr size_t kApPasswordMinLen = 8;
constexpr size_t kApPasswordMaxLen = 63;
constexpr size_t kQuickCommandSlots = 5;
constexpr size_t kQuickCommandMaxLen = 64;

// Development defaults, kept in sync with firmware/main/Kconfig.projbuild.
// Real credentials are user-editable at runtime and persisted in NVS.
constexpr const char *kDefaultApSsid = "esp32-adb";
constexpr const char *kDefaultApPassword = "12345678";
constexpr const char *kDefaultQuickCommands[] = {
    "getprop ro.product.model",
    "getprop ro.build.version.release",
    "pm list packages",
    "settings get secure authentication_state",
    "id",
};

bool is_valid_ap_ssid(const std::string &ssid);
bool is_valid_ap_password(const std::string &password);
bool is_valid_quick_command(const std::string &command);

// Newline-separated canonical encoding for NVS: trims each entry, drops
// empty/invalid/duplicate entries, then caps at kQuickCommandSlots. Output is
// canonical so parse(format(v)) is consistent with format and
// format(parse(s)) is idempotent; the encoded size stays well below the
// 4000-byte NVS limit.
std::string format_quick_commands(const std::vector<std::string> &commands);
// Splits on newlines, trims, drops empty/invalid/duplicate lines and truncates
// to max_count.
std::vector<std::string> parse_quick_commands(
    const std::string &encoded, size_t max_count = kQuickCommandSlots);
// Returns true when command (trimmed) equals any other slot's trimmed command,
// ignoring the slot at `index` and empty/invalid entries.
bool is_duplicate_quick_command(const std::vector<std::string> &commands,
                                size_t index, const std::string &command);

}  // namespace adb
