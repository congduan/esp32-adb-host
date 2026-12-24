#pragma once
#include <atomic>
#include <memory>
#include <mutex>
#include <string>

#include "adb_crypto.h"
#include "freertos/FreeRTOS.h"
// Owns the ADB RSA-2048 key. NVS access stays in the app layer; adb_core has
// no ESP-IDF dependency. Load/generate runs on a background task so LVGL is
// never blocked by key generation.
class KeyStore {
  mutable std::mutex lock;
  std::shared_ptr<adb::Crypto> key;
  std::string fingerprint_, cert_, pem_;
  bool ready_ = false;
  TaskHandle_t task_ = nullptr;
  std::atomic<bool> regen_{false};
  std::atomic<bool> started_{false};

  static void task_entry(void*);
  void run();
  void load_or_generate(bool force = false);

 public:
  void start();
  bool ready() const;
  std::string cert_pem() const;
  bool identity(std::string& cert, std::string& pem) const;
  std::string fingerprint() const;
  std::shared_ptr<adb::Crypto> crypto() const;
  void regenerate();
};
