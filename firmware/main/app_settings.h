#pragma once
#include <mutex>
#include <string>
#include <vector>

#include "adb_user_settings.h"

// Application-level settings persisted in an NVS namespace separate from the
// ADB host key store. Setters validate before writing and return value copies
// so callers (UI task) never hold references into the internal cache.
class AppSettings {
  mutable std::mutex lock;
  std::string ssid_ = adb::kDefaultApSsid;
  std::string password_ = adb::kDefaultApPassword;
  std::vector<std::string> commands_ = default_commands();

  static std::vector<std::string> default_commands();
  bool write_str(const char *key, const std::string &value);

 public:
  // Reads NVS; AP credentials fall back to valid Kconfig values, then to
  // built-in defaults, on missing/invalid values.
  void load();
  std::string ap_ssid() const;
  std::string ap_password() const;
  // Always returns adb::kQuickCommandSlots entries; unset slots are empty.
  std::vector<std::string> quick_commands() const;
  bool set_ap_ssid(const std::string &ssid);
  bool set_ap_password(const std::string &password);
  // Rejects empty/invalid commands and commands duplicating another slot
  // (after trim); returns false without touching NVS on rejection or error.
  bool set_quick_command(size_t index, const std::string &command);
  bool reset_quick_commands();
};

extern AppSettings app_settings;
