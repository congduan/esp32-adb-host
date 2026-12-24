#include "key_store.h"

#include <stdexcept>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
namespace {
constexpr const char* NS = "adb_host";
constexpr const char* KEY = "key";
constexpr const char* TAG = "key";
}  // namespace
void KeyStore::task_entry(void* arg) {
  static_cast<KeyStore*>(arg)->run();
  vTaskDelete(nullptr);
}
void KeyStore::start() {
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true))
    return;
  xTaskCreate(task_entry, "keys", 12288, this, 1, &task_);
}
std::string KeyStore::cert_pem() const {
  std::lock_guard<std::mutex> g(lock);
  return ready_ ? cert_ : std::string();
}
bool KeyStore::identity(std::string& cert, std::string& pem) const {
  std::lock_guard<std::mutex> g(lock);
  if (!ready_)
    return false;
  cert = cert_;
  pem = pem_;
  return true;
}
bool KeyStore::ready() const {
  std::lock_guard<std::mutex> g(lock);
  return ready_;
}
std::string KeyStore::fingerprint() const {
  std::lock_guard<std::mutex> g(lock);
  return fingerprint_;
}
std::shared_ptr<adb::Crypto> KeyStore::crypto() const {
  std::lock_guard<std::mutex> g(lock);
  return key;
}
void KeyStore::regenerate() {
  {
    std::lock_guard<std::mutex> g(lock);
    key.reset();
    fingerprint_.clear();
    cert_.clear();
    pem_.clear();
    ready_ = false;
    regen_ = true;
  }
  if (task_)
    xTaskNotifyGive(task_);
}
void KeyStore::load_or_generate(bool force) {
  std::shared_ptr<adb::Crypto> loaded;
  std::string source = "generated";
  nvs_handle_t h = 0;
  esp_err_t rc = nvs_open(NS, NVS_READWRITE, &h);
  if (rc == ESP_OK) {
    size_t len = 0;
    if (!force && nvs_get_str(h, KEY, nullptr, &len) == ESP_OK && len > 0 && len < 8192) {
      std::string pem(len, '\0');
      if (nvs_get_str(h, KEY, pem.data(), &len) == ESP_OK) {
        pem.resize(len > 0 ? len - 1 : 0);
        try {
          auto c = std::make_shared<adb::Crypto>();
          c->import_pem(pem);
          loaded = std::move(c);
          source = "NVS";
        } catch (const std::exception& e) {
          ESP_LOGW(TAG, "stored key unusable (%s); regenerating", e.what());
        }
      }
    }
  } else {
    ESP_LOGW(TAG, "NVS open failed: %s", esp_err_to_name(rc));
  }
  if (!loaded) {
    try {
      auto c = std::make_shared<adb::Crypto>();
      c->generate_rsa2048();
      loaded = std::move(c);
      if (rc == ESP_OK) {
        auto pem = loaded->export_pem();
        esp_err_t wr = nvs_set_str(h, KEY, pem.c_str());
        if (wr == ESP_OK)
          wr = nvs_commit(h);
        if (wr != ESP_OK)
          ESP_LOGW(TAG, "NVS save failed: %s", esp_err_to_name(wr));
      }
    } catch (const std::exception& e) {
      ESP_LOGE(TAG, "RSA key generation failed: %s", e.what());
    }
  }
  if (rc == ESP_OK)
    nvs_close(h);
  if (!loaded)
    return;
  std::string fp, cert, pem;
  try {
    fp = loaded->public_key_fingerprint();
    cert = loaded->cert_pem();
    pem = loaded->export_pem();
  } catch (const std::exception& e) {
    ESP_LOGE(TAG, "identity preparation failed: %s", e.what());
    return;
  }
  {
    std::lock_guard<std::mutex> g(lock);
    if (regen_) return;
    key = std::move(loaded);
    fingerprint_ = fp;
    cert_ = cert;
    pem_ = pem;
    ready_ = true;
  }
  ESP_LOGI(TAG, "RSA-2048 key %s, fingerprint %s", source.c_str(), fp.c_str());
}
void KeyStore::run() {
  load_or_generate();
  for (;;) {
    if (regen_.exchange(false)) {
      {
        std::lock_guard<std::mutex> g(lock);
        key.reset();
        fingerprint_.clear();
        cert_.clear();
        pem_.clear();
        ready_ = false;
      }
      ESP_LOGI(TAG, "regenerating RSA-2048 key");
      load_or_generate(true);
      continue;
    }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
  }
}
