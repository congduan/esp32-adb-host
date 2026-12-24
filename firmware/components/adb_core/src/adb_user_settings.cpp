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
#include "adb_user_settings.h"
#include "adb_actions.h"
#include <unordered_set>
namespace adb {

namespace {
bool printable_ascii(const std::string &s) {
  for (unsigned char c : s) {
    if (c < 0x20 || c > 0x7E)
      return false;
  }
  return true;
}
}  // namespace

bool is_valid_ap_ssid(const std::string &ssid) {
  if (ssid.empty() || ssid.size() > kApSsidMaxLen)
    return false;
  // Leading/trailing whitespace (including an all-space SSID) is rejected.
  if (trim(ssid) != ssid || trim(ssid).empty())
    return false;
  return printable_ascii(ssid);
}

bool is_valid_ap_password(const std::string &password) {
  if (password.size() < kApPasswordMinLen ||
      password.size() > kApPasswordMaxLen)
    return false;
  if (trim(password).empty())
    return false;
  return printable_ascii(password);
}

bool is_valid_quick_command(const std::string &command) {
  if (command.empty() || command.size() > kQuickCommandMaxLen)
    return false;
  // Commands go to the phone's adb shell; local shell metacharacters are not
  // interpreted here, but control bytes and non-ASCII are still disallowed.
  // Leading '-' is valid (e.g. "getprop ..." arguments may start with '-').
  if (trim(command).empty())
    return false;
  return printable_ascii(command);
}

std::string format_quick_commands(const std::vector<std::string> &commands) {
  std::string out;
  size_t count = 0;
  for (const auto &cmd : commands) {
    if (!is_valid_quick_command(cmd))
      continue;
    if (count++)
      out.push_back('\n');
    out += cmd;
    if (count >= kQuickCommandSlots)
      break;
  }
  return out;
}

std::vector<std::string> parse_quick_commands(const std::string &encoded,
                                              size_t max_count) {
  std::vector<std::string> out;
  std::unordered_set<std::string> seen;
  size_t start = 0;
  while (start <= encoded.size() && out.size() < max_count) {
    size_t nl = encoded.find('\n', start);
    std::string line = encoded.substr(
        start, nl == std::string::npos ? std::string::npos : nl - start);
    line = trim(line);
    if (is_valid_quick_command(line) && seen.insert(line).second)
      out.push_back(std::move(line));
    if (nl == std::string::npos)
      break;
    start = nl + 1;
  }
  return out;
}

}  // namespace adb
