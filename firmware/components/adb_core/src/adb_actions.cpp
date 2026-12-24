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
#include "adb_actions.h"
#include <cctype>
#include <sstream>
#include <unordered_set>
namespace adb {

std::string trim(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a])))
    ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1])))
    --b;
  return s.substr(a, b - a);
}

int parse_exit(const std::string &s) {
  std::string t = trim(s);
  if (t.empty())
    return -1;
  long value = 0;
  for (char c : t) {
    if (c < '0' || c > '9')
      return -1;
    value = value * 10 + (c - '0');
    if (value > 1000000)
      return -1;
  }
  return static_cast<int>(value);
}

bool is_valid_package_name(const std::string &name) {
  if (name.empty() || name.size() > kMaxPackageNameLen)
    return false;
  if (!std::isalpha(static_cast<unsigned char>(name[0])))
    return false;
  bool saw_dot = false;
  bool segment_has_char = true;
  for (size_t i = 1; i < name.size(); ++i) {
    char c = name[i];
    if (c == '.') {
      if (!segment_has_char)
        return false;
      saw_dot = true;
      segment_has_char = false;
    } else if (std::isalnum(static_cast<unsigned char>(c)) || c == '_') {
      segment_has_char = true;
    } else {
      return false;
    }
  }
  return saw_dot && segment_has_char;
}

bool is_valid_settings_namespace(const std::string &ns) {
  return ns == "system" || ns == "secure" || ns == "global";
}

bool is_valid_settings_key(const std::string &key) {
  if (key.empty() || key.size() > kMaxSettingsKeyLen)
    return false;
  for (char c : key) {
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.'))
      return false;
  }
  return true;
}

bool is_valid_settings_value(const std::string &value) {
  if (value.empty() || value.size() > kMaxSettingsValueLen)
    return false;
  for (char c : value) {
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' ||
          c == ':' || c == '-'))
      return false;
  }
  return true;
}

bool is_valid_prop_key(const std::string &key) {
  if (key.empty() || key.size() > kMaxPropKeyLen)
    return false;
  for (char c : key) {
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' ||
          c == '[' || c == ']' || c == '-'))
      return false;
  }
  return true;
}

bool build_force_stop(const std::string &package, std::string &out) {
  out.clear();
  if (!is_valid_package_name(package))
    return false;
  out = "am force-stop " + package;
  return true;
}

bool build_settings_get(const std::string &ns, const std::string &key,
                        std::string &out) {
  out.clear();
  if (!is_valid_settings_namespace(ns) || !is_valid_settings_key(key))
    return false;
  out = "settings get " + ns + " " + key;
  return true;
}

bool build_settings_put(const std::string &ns, const std::string &key,
                        const std::string &value, std::string &out) {
  out.clear();
  if (!is_valid_settings_namespace(ns) || !is_valid_settings_key(key) ||
      !is_valid_settings_value(value))
    return false;
  out = "settings put " + ns + " " + key + " " + value;
  return true;
}

bool build_settings_delete(const std::string &ns, const std::string &key,
                           std::string &out) {
  out.clear();
  if (!is_valid_settings_namespace(ns) || !is_valid_settings_key(key))
    return false;
  out = "settings delete " + ns + " " + key;
  return true;
}

bool build_getprop(const std::string &key, std::string &out) {
  out.clear();
  if (!is_valid_prop_key(key))
    return false;
  out = "getprop " + key;
  return true;
}

PackageList parse_packages(const std::string &text, size_t limit) {
  PackageList result;
  std::unordered_set<std::string> seen;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty())
      continue;
    const std::string prefix = "package:";
    if (line.compare(0, prefix.size(), prefix) == 0)
      line = trim(line.substr(prefix.size()));
    if (!is_valid_package_name(line))
      continue;
    if (!seen.insert(line).second)
      continue;
    if (result.packages.size() >= limit) {
      result.truncated = true;
      break;
    }
    result.packages.push_back(line);
  }
  return result;
}

std::vector<std::pair<std::string, std::string>>
parse_key_values(const std::string &text) {
  std::vector<std::pair<std::string, std::string>> result;
  std::istringstream in(text);
  std::string line;
  while (std::getline(in, line)) {
    line = trim(line);
    if (line.empty())
      continue;
    size_t sep = std::string::npos;
    for (size_t i = 0; i < line.size(); ++i) {
      if (line[i] == '=' ||
          std::isspace(static_cast<unsigned char>(line[i]))) {
        sep = i;
        break;
      }
    }
    if (sep == std::string::npos)
      continue;
    std::string key = trim(line.substr(0, sep));
    if (key.empty())
      continue;
    size_t j = sep;
    if (line[j] == '=') {
      ++j;
    } else {
      while (j < line.size() &&
             std::isspace(static_cast<unsigned char>(line[j])))
        ++j;
      if (j < line.size() && line[j] == '=')
        ++j;
    }
    while (j < line.size() && std::isspace(static_cast<unsigned char>(line[j])))
      ++j;
    result.emplace_back(key, trim(line.substr(j)));
  }
  return result;
}

} // namespace adb
