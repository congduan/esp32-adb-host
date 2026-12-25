#include "pairing_manager.h"

#include <cctype>
#include <cstdio>
#include <stdexcept>

#include "app_state.h"
#include "esp_log.h"
#include "esp_random.h"
#include "key_store.h"
#include "pairing_connection.h"
#include "tls_transport.h"

static const char* TAG = "pairing";

static std::string random_alnum(size_t len) {
  static const char charset[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789";
  if (len > 32)
    len = 32;
  std::string out(len, 'A');
  uint8_t buf[32] = {};
  esp_fill_random(buf, len);
  for (size_t i = 0; i < len; ++i) out[i] = charset[buf[i] % (sizeof(charset) - 1)];
  return out;
}

void PairingManager::start(DeviceManager* mgr, KeyStore* keys) {
  keys_ = keys;
  if (!worker_ && xTaskCreate(worker_entry, "pair_tls", 16384, this, 1, &worker_) != pdPASS)
    ESP_LOGE(TAG, "pairing worker allocation failed");
  mgr_ = mgr;
  if (!task_)
    xTaskCreate(task_entry, "pairing", 6144, this, 2, &task_);
}

void PairingManager::start_qr() {
  std::string s = "studio-" + random_alnum(10);
  std::string p = random_alnum(16);
  std::string payload = "WIFI:T:ADB;S:" + s + ";P:" + p + ";;";
  std::lock_guard<std::mutex> g(lock_);
  if (cancel_flag_)
    cancel_flag_->store(true);
  ++session_id_;
  guid_.clear();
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
  // Never log payload_: it contains the plaintext 16-byte QR pairing password.
  ESP_LOGI(TAG, "QR pairing started (session=%s)", s.c_str());
}

void PairingManager::start_code(const std::string& digits) {
  bool valid = digits.size() == 6;
  for (char c : digits)
    if (!std::isdigit(static_cast<unsigned char>(c)))
      valid = false;
  std::lock_guard<std::mutex> g(lock_);
  if (cancel_flag_)
    cancel_flag_->store(true);
  ++session_id_;
  guid_.clear();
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
  s.paired = state_ == PairingState::Paired;
  s.device_guid = guid_;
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

void PairingManager::task_entry(void* arg) {
  static_cast<PairingManager*>(arg)->task_loop();
  vTaskDelete(nullptr);
}

void PairingManager::task_loop() {
  uint64_t auto_session = 0;
  for (;;) {
    auto pairing = wifi_mdns_query("_adb-tls-pairing", "_tcp", 400, 8);
    auto connect = wifi_mdns_query("_adb-tls-connect", "_tcp", 400, 8);
    {
      std::lock_guard<std::mutex> g(lock_);
      pairing_results_ = pairing;
      connect_results_ = connect;
      if (state_ == PairingState::WaitingScan) {
        for (const auto& svc : pairing) {
          bool match = code_mode_ ? svc.instance.rfind("adb-", 0) == 0 : svc.instance == session_;
          if (!match)
            continue;
          bool changed = state_ != PairingState::FoundService || peer_ip_ != svc.ip ||
                         peer_port_ != svc.port || instance_ != svc.instance;
          state_ = worker_ ? PairingState::FoundService : PairingState::Error;
          peer_ip_ = svc.ip;
          peer_port_ = svc.port;
          instance_ = svc.instance;
          error_ = worker_ ? "" : "配对任务内存不足";
          if (changed) {
            ++generation_;
            ESP_LOGI(TAG, "pairing service %s at %s:%u", instance_.c_str(), peer_ip_.c_str(),
                     unsigned(peer_port_));
          }
          break;
        }
      }
    }
    if (mgr_) {
      if (wifi_mdns_ready()) {
        std::vector<std::string> present;
        present.reserve(connect.size());
        for (const auto& svc : connect) {
          mgr_->add_wifi_tls(svc.instance, svc.ip, svc.port);
          present.push_back(svc.instance);
        }
        mgr_->prune_wifi_tls(present);
      }
      std::string guid;
      uint64_t id;
      {
        std::lock_guard<std::mutex> g(lock_);
        guid = guid_;
        id = session_id_;
      }
      if (!guid.empty() && auto_session != id) {
        for (const auto& d : mgr_->snapshot()) {
          if (d.tls && d.service_instance.find(guid) != std::string::npos) {
            auto_session = id;
            mgr_->connect(d.id);
            break;
          }
        }
      }
    }
    vTaskDelay(pdMS_TO_TICKS(200));
  }
}

void PairingManager::worker_entry(void* arg) {
  static_cast<PairingManager*>(arg)->worker_loop();
  vTaskDelete(nullptr);
}
void PairingManager::worker_loop() {
  for (;;) {
    PairingSnapshot job;
    uint64_t id = 0;
    {
      std::lock_guard<std::mutex> g(lock_);
      if (state_ == PairingState::FoundService) {
        job.peer_ip = peer_ip_;
        job.peer_port = peer_port_;
        job.password = password_;
        id = session_id_;
        state_ = PairingState::Pairing;
        ++generation_;
      }
    }
    if (job.peer_ip.empty()) {
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    std::string guid, error;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    {
      std::lock_guard<std::mutex> g(lock_);
      if (session_id_ != id)
        continue;
      cancel_flag_ = cancel;
    }
    try {
      std::string cert, pem;
      if (!keys_) throw std::runtime_error("密钥服务不可用");
      for (int i = 0; i < 20; ++i) {
        {
          std::lock_guard<std::mutex> g(lock_);
          if (session_id_ != id) throw std::runtime_error("配对会话已取消");
        }
        if (keys_->identity(cert, pem)) break;
        vTaskDelay(pdMS_TO_TICKS(1000));
      }
      if (pem.empty())
        throw std::runtime_error("密钥未就绪");
      // Clone the immutable identity so signing RNG/key state is worker-local.
      adb::Crypto local;
      local.import_pem(pem);
      TlsTransport tls(job.peer_ip, job.peer_port, cert, pem);
      tls.set_cancel_flag(cancel.get());
      if (!tls.open())
        throw std::runtime_error("TLS: " + tls.error());
      uint8_t exported[64];
      if (!tls.export_keying_material(exported))
        throw std::runtime_error("TLS exporter failed");
      adb::PairingConnection pairing(adb::PairingConnection::Role::Client, job.password, exported,
                                     sizeof exported, 0, local.encode_adb_public_key());
      auto result = pairing.run(tls);
      if (!result.ok)
        throw std::runtime_error(result.error);
      if (result.peer_type != 1)
        throw std::runtime_error("Expected device GUID");
      guid = result.peer_data.substr(0, result.peer_data.find('\0'));
      if (guid.empty())
        throw std::runtime_error("Empty device GUID");
    } catch (const std::exception& e) {
      error = e.what();
    }
    {
      std::lock_guard<std::mutex> g(lock_);
      if (cancel_flag_ == cancel)
        cancel_flag_.reset();
      if (session_id_ != id)
        continue;
      guid_ = guid;
      error_ = error;
      state_ = error.empty() ? PairingState::Paired : PairingState::Error;
      ++generation_;
    }
  }
}
