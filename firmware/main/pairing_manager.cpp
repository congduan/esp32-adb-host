#include "pairing_manager.h"
#include "app_state.h"
#include "esp_log.h"
#include "esp_random.h"
#include <cctype>
#include <cstdio>

static const char *TAG = "pairing";

static std::string random_alnum(size_t len) {
  static const char charset[] =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
  if (len > 32)
    len = 32;
  std::string out(len, 'A');
  uint8_t buf[32] = {};
  esp_fill_random(buf, len);
  for (size_t i = 0; i < len; ++i)
    out[i] = charset[buf[i] % (sizeof(charset) - 1)];
  return out;
}

void PairingManager::start(DeviceManager *mgr) {
  mgr_ = mgr;
  if (!task_)
    xTaskCreate(task_entry, "pairing", 6144, this, 2, &task_);
}

void PairingManager::start_qr() {
  std::string s = "studio-" + random_alnum(10);
  std::string p = random_alnum(16);
  std::string payload = "WIFI:T:ADB;S:" + s + ";P:" + p + ";;";
  std::lock_guard<std::mutex> g(lock_);
  code_mode_ = false;
  session_ = s;
  password_ = p;
  payload_ = payload;
  peer_ip_.clear();
  peer_port_ = 0;
  instance_.clear();
  error_.clear();
  state_ = PairingState::WaitingScan;
  ++generation_;
  ESP_LOGI(TAG, "QR pairing: %s", payload.c_str());
}

void PairingManager::start_code(const std::string &digits) {
  bool valid = digits.size() == 6;
  for (char c : digits)
    if (!std::isdigit(static_cast<unsigned char>(c)))
      valid = false;
  std::lock_guard<std::mutex> g(lock_);
  peer_ip_.clear();
  peer_port_ = 0;
  instance_.clear();
  if (!valid) {
    state_ = PairingState::Error;
    error_ = "配对码需为 6 位数字";
    ++generation_;
    return;
  }
  code_mode_ = true;
  session_.clear();
  password_ = digits;
  payload_.clear();
  error_.clear();
  state_ = PairingState::WaitingScan;
  ++generation_;
  ESP_LOGI(TAG, "code pairing started (6 digits)");
}

PairingSnapshot PairingManager::snapshot() const {
  std::lock_guard<std::mutex> g(lock_);
  PairingSnapshot s;
  s.state = state_;
  s.code_mode = code_mode_;
  s.session = session_;
  s.password = password_;
  s.payload = payload_;
  s.peer_ip = peer_ip_;
  s.peer_port = peer_port_;
  s.instance = instance_;
  s.error = error_;
  s.generation = generation_;
  return s;
}

MdnsScanSnapshot PairingManager::mdns_snapshot() const {
  std::lock_guard<std::mutex> g(lock_);
  MdnsScanSnapshot s;
  s.pairing = pairing_results_;
  s.connect = connect_results_;
  return s;
}

void PairingManager::task_entry(void *arg) {
  static_cast<PairingManager *>(arg)->task_loop();
  vTaskDelete(nullptr);
}

void PairingManager::task_loop() {
  for (;;) {
    auto pairing = wifi_mdns_query("_adb-tls-pairing", "_tcp", 400, 8);
    auto connect = wifi_mdns_query("_adb-tls-connect", "_tcp", 400, 8);
    {
      std::lock_guard<std::mutex> g(lock_);
      pairing_results_ = pairing;
      connect_results_ = connect;
      if (state_ == PairingState::WaitingScan ||
          state_ == PairingState::FoundService) {
        for (const auto &svc : pairing) {
          bool match = code_mode_
                           ? svc.instance.rfind("adb-", 0) == 0
                           : svc.instance == session_;
          if (!match)
            continue;
          bool changed = state_ != PairingState::FoundService ||
                         peer_ip_ != svc.ip || peer_port_ != svc.port ||
                         instance_ != svc.instance;
          state_ = PairingState::FoundService;
          peer_ip_ = svc.ip;
          peer_port_ = svc.port;
          instance_ = svc.instance;
          error_.clear();
          if (changed) {
            ++generation_;
            ESP_LOGI(TAG, "pairing service %s at %s:%u", instance_.c_str(),
                     peer_ip_.c_str(), unsigned(peer_port_));
          }
          break;
        }
      }
    }
    if (mgr_) {
      for (const auto &svc : connect)
        mgr_->add_wifi_tls(svc.instance, svc.ip, svc.port);
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}
