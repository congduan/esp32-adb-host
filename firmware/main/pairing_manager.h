#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "adb_wifi.h"
#include "freertos/FreeRTOS.h"

class DeviceManager;
class KeyStore;

enum class PairingState {
  Idle,
  WaitingScan,
  FoundService,
  Pairing,
  Paired,
  Error,
};

struct PairingSnapshot {
  PairingState state = PairingState::Idle;
  bool paired = false;
  std::string device_guid;
  bool code_mode = false;
  std::string session;   // S (QR mode)
  std::string password;  // P (QR) or 6-digit code
  std::string payload;   // WIFI:T:ADB;S:...;P:...;;
  std::string peer_ip;
  uint16_t peer_port = 0;
  std::string instance;
  std::string error;
  uint64_t generation = 0;
};

struct MdnsScanSnapshot {
  std::vector<MdnsService> pairing;
  std::vector<MdnsService> connect;
};

// Generates the QR pairing session / 6-digit code, polls mDNS for
// _adb-tls-pairing._tcp and _adb-tls-connect._tcp, and feeds discovered
// connect services into DeviceManager. TLS + SPAKE2 runs on a dedicated worker.
class PairingManager {
 public:
  void start(DeviceManager* mgr, KeyStore* keys);
  void start_qr();
  void start_code(const std::string& digits);
  PairingSnapshot snapshot() const;
  MdnsScanSnapshot mdns_snapshot() const;

 private:
  static void task_entry(void*);
  static void worker_entry(void*);
  void worker_loop();
  KeyStore* keys_ = nullptr;
  std::string guid_;
  uint64_t session_id_ = 0;
  TaskHandle_t worker_ = nullptr;
  void task_loop();

  mutable std::mutex lock_;
  DeviceManager* mgr_ = nullptr;
  PairingState state_ = PairingState::Idle;
  bool code_mode_ = false;
  std::string session_;
  std::string password_;
  std::string payload_;
  std::string peer_ip_;
  std::string instance_;
  std::string error_;
  uint16_t peer_port_ = 0;
  uint64_t generation_ = 0;
  std::vector<MdnsService> pairing_results_;
  std::vector<MdnsService> connect_results_;
  std::shared_ptr<std::atomic<bool>> cancel_flag_;
  TaskHandle_t task_ = nullptr;
};
