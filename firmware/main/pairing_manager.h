#pragma once
#include "adb_wifi.h"
#include "freertos/FreeRTOS.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

class DeviceManager;

enum class PairingState {
  Idle,
  WaitingScan,
  FoundService,
  Error,
};

struct PairingSnapshot {
  PairingState state = PairingState::Idle;
  bool code_mode = false;
  std::string session;  // S (QR mode)
  std::string password; // P (QR) or 6-digit code
  std::string payload;  // WIFI:T:ADB;S:...;P:...;;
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
// connect services into DeviceManager. Actual TLS + SPAKE2 pairing is M3b.
class PairingManager {
public:
  void start(DeviceManager *mgr);
  void start_qr();
  void start_code(const std::string &digits);
  PairingSnapshot snapshot() const;
  MdnsScanSnapshot mdns_snapshot() const;

private:
  static void task_entry(void *);
  void task_loop();

  mutable std::mutex lock_;
  DeviceManager *mgr_ = nullptr;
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
  TaskHandle_t task_ = nullptr;
};
