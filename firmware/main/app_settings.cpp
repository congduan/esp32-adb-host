#include "app_settings.h"
#include "adb_actions.h"
#include <algorithm>

#include "esp_log.h"
#include "sdkconfig.h"
#include "nvs.h"

namespace {
constexpr const char *NS = "appcfg";
constexpr const char *K_SSID = "ap_ssid";
constexpr const char *K_PASS = "ap_pass";
constexpr const char *K_CMDS = "quick_cmds";
constexpr const char *TAG = "appcfg";
// NVS strings are capped at 4000 bytes; settings never exceed 324 bytes.
constexpr size_t kMaxNvsValueLen = 1024;

bool read_str(nvs_handle_t h, const char *key, std::string &out) {
  size_t len = 0;
  if (nvs_get_str(h, key, nullptr, &len) != ESP_OK || len == 0 ||
      len > kMaxNvsValueLen)
    return false;
  std::string buf(len, '\0');
  if (nvs_get_str(h, key, buf.data(), &len) != ESP_OK)
    return false;
  buf.resize(len > 0 ? len - 1 : 0);
  out = std::move(buf);
  return true;
}

std::string default_ap_ssid() {
#ifdef CONFIG_ADB_AP_SSID
  if (adb::is_valid_ap_ssid(CONFIG_ADB_AP_SSID))
    return CONFIG_ADB_AP_SSID;
  ESP_LOGW(TAG, "invalid CONFIG_ADB_AP_SSID; using built-in default");
#endif
  return adb::kDefaultApSsid;
}

std::string default_ap_password() {
#ifdef CONFIG_ADB_AP_PASSWORD
  if (adb::is_valid_ap_password(CONFIG_ADB_AP_PASSWORD))
    return CONFIG_ADB_AP_PASSWORD;
  ESP_LOGW(TAG, "invalid CONFIG_ADB_AP_PASSWORD; using built-in default");
#endif
  return adb::kDefaultApPassword;
}
}  // namespace

AppSettings app_settings;

std::vector<std::string> AppSettings::default_commands() {
  std::vector<std::string> v;
  for (size_t i = 0; i < adb::kQuickCommandSlots; ++i)
    v.push_back(adb::kDefaultQuickCommands[i]);
  return v;
}

void AppSettings::load() {
  std::lock_guard<std::mutex> g(lock);
  ssid_ = default_ap_ssid();
  password_ = default_ap_password();
  commands_ = default_commands();
  nvs_handle_t h = 0;
  esp_err_t rc = nvs_open(NS, NVS_READONLY, &h);
  if (rc != ESP_OK) {
    ESP_LOGW(TAG, "NVS open (%s) failed: %s; using defaults", NS,
             esp_err_to_name(rc));
    return;
  }
  std::string v;
  if (read_str(h, K_SSID, v)) {
    if (adb::is_valid_ap_ssid(v))
      ssid_ = v;
    else
      ESP_LOGW(TAG, "invalid stored SSID; using default");
  }
  if (read_str(h, K_PASS, v)) {
    if (adb::is_valid_ap_password(v))
      password_ = v;
    else
      ESP_LOGW(TAG, "invalid stored password; using default");
  }
  if (read_str(h, K_CMDS, v)) {
    auto parsed = adb::parse_quick_commands(v);
    if (parsed.empty()) {
      ESP_LOGW(TAG, "no usable stored quick commands; using defaults");
    } else {
      std::vector<std::string> padded(adb::kQuickCommandSlots);
      for (size_t i = 0; i < parsed.size() && i < adb::kQuickCommandSlots; ++i)
        padded[i] = parsed[i];
      commands_ = std::move(padded);
    }
  }
  nvs_close(h);
  ESP_LOGI(TAG, "loaded AP SSID %s, %zu quick commands", ssid_.c_str(),
           std::count_if(commands_.begin(), commands_.end(),
                         [](const std::string &s) { return !s.empty(); }));
}

std::string AppSettings::ap_ssid() const {
  std::lock_guard<std::mutex> g(lock);
  return ssid_;
}
std::string AppSettings::ap_password() const {
  std::lock_guard<std::mutex> g(lock);
  return password_;
}
std::vector<std::string> AppSettings::quick_commands() const {
  std::lock_guard<std::mutex> g(lock);
  return commands_;
}

bool AppSettings::write_str(const char *key, const std::string &value) {
  nvs_handle_t h = 0;
  esp_err_t rc = nvs_open(NS, NVS_READWRITE, &h);
  if (rc != ESP_OK) {
    ESP_LOGE(TAG, "NVS open for write failed: %s", esp_err_to_name(rc));
    return false;
  }
  rc = nvs_set_str(h, key, value.c_str());
  if (rc == ESP_OK)
    rc = nvs_commit(h);
  if (rc != ESP_OK)
    ESP_LOGE(TAG, "NVS write %s failed: %s", key, esp_err_to_name(rc));
  nvs_close(h);
  return rc == ESP_OK;
}

bool AppSettings::set_ap_ssid(const std::string &ssid) {
  if (!adb::is_valid_ap_ssid(ssid))
    return false;
  std::lock_guard<std::mutex> g(lock);
  if (!write_str(K_SSID, ssid))
    return false;
  ssid_ = ssid;
  return true;
}
bool AppSettings::set_ap_password(const std::string &password) {
  if (!adb::is_valid_ap_password(password))
    return false;
  std::lock_guard<std::mutex> g(lock);
  if (!write_str(K_PASS, password))
    return false;
  password_ = password;
  return true;
}
bool AppSettings::set_quick_command(size_t index,
                                    const std::string &command) {
  if (index >= adb::kQuickCommandSlots ||
      !adb::is_valid_quick_command(command))
    return false;
  std::lock_guard<std::mutex> g(lock);
  std::string clean = adb::trim(command);
  if (adb::is_duplicate_quick_command(commands_, index, clean))
    return false;
  std::vector<std::string> next = commands_;
  next[index] = clean;
  std::string encoded = adb::format_quick_commands(next);
  if (!write_str(K_CMDS, encoded))
    return false;
  auto parsed = adb::parse_quick_commands(encoded);
  commands_.assign(adb::kQuickCommandSlots, "");
  for (size_t i = 0; i < parsed.size() && i < adb::kQuickCommandSlots; ++i)
    commands_[i] = parsed[i];
  return true;
}
bool AppSettings::reset_quick_commands() {
  std::string encoded = adb::format_quick_commands(default_commands());
  std::lock_guard<std::mutex> g(lock);
  if (!write_str(K_CMDS, encoded))
    return false;
  commands_ = default_commands();
  return true;
}
