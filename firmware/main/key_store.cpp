#include "key_store.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include <stdexcept>
namespace {
constexpr const char *NS = "adb_host";
constexpr const char *KEY = "key";
constexpr const char *TAG = "key";
} // namespace
void KeyStore::task_entry(void *arg) {
  static_cast<KeyStore *>(arg)->run();
  vTaskDelete(nullptr);
}
void KeyStore::start() {
  bool expected = false;
  if (!started_.compare_exchange_strong(expected, true))
    return;
  xTaskCreate(task_entry, "keys", 12288, this, 1, &task_);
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
    ready_ = false;
  }
  regen_ = true;
  if (task_)
    xTaskNotifyGive(task_);
}
void KeyStore::load_or_generate() {
  std::shared_ptr<adb::Crypto> loaded;
  std::string source = "generated";
  nvs_handle_t h = 0;
  esp_err_t rc = nvs_open(NS, NVS_READWRITE, &h);
  if (rc == ESP_OK) {
    size_t len = 0;
    if (nvs_get_str(h, KEY, nullptr, &len) == ESP_OK && len > 0 &&
        len < 8192) {
      std::string pem(len, '\0');
      if (nvs_get_str(h, KEY, pem.data(), &len) == ESP_OK) {
        pem.resize(len > 0 ? len - 1 : 0);
        try {
          auto c = std::make_shared<adb::Crypto>();
          c->import_pem(pem);
          loaded = std::move(c);
          source = "NVS";
        } catch (const std::exception &e) {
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
    } catch (const std::exception &e) {
      ESP_LOGE(TAG, "RSA key generation failed: %s", e.what());
    }
  }
  if (rc == ESP_OK)
    nvs_close(h);
  if (!loaded)
    return;
  std::string fp;
  try {
    fp = loaded->public_key_fingerprint();
  } catch (const std::exception &e) {
    ESP_LOGE(TAG, "fingerprint failed: %s", e.what());
    return;
  }
  {
    std::lock_guard<std::mutex> g(lock);
    key = std::move(loaded);
    fingerprint_ = fp;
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
        ready_ = false;
      }
      ESP_LOGI(TAG, "regenerating RSA-2048 key");
      load_or_generate();
      continue;
    }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
  }
}
