#pragma once
#include "adb_connection.h"
#include "adb_crypto.h"
#include "adb_transport.h"
#include "freertos/FreeRTOS.h"
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
class KeyStore;

enum class DeviceState {
  discovered,
  connecting,
  authenticating,
  connected,
  error,
  disconnected,
};

struct Device {
  int id = 0;
  std::string name;
  std::string service_instance;
  std::string transport; // "Wi-Fi", "Wi-Fi TLS" or "USB"
  std::string kind = "wifi"; // "wifi", "wifi_tls" or "usb"
  std::string endpoint;
  std::string ip;
  std::string model;
  std::string reason;
  uint16_t port = 5555;
  DeviceState state = DeviceState::discovered;
  bool lost = false;
  bool usb = false;
  bool tls = false;
  bool manual = false; // console-added Wi-Fi endpoint, not pruned by DHCP scan
};

struct ShellView {
  bool busy = false;
  bool done = false;
  uint32_t seq = 0;
  std::string cmd, out, err, error;
  int exit_code = -1;
};

struct ShellStatus {
  bool busy = false;
  bool done = false;
  bool failed = false;
  uint32_t seq = 0;
  int exit_code = -1;
};

struct KeyView {
  bool ready = false;
  std::string fingerprint;
};

class DeviceManager {
  struct WorkItem {
    enum Type { Connect, Disconnect, Shell } type;
    int id = 0;
    std::string cmd;
  };

  mutable std::mutex lock;
  std::mutex work_lock;
  std::mutex scan_lock;
  std::vector<Device> devices;
  std::vector<WorkItem> queue;
  int next_id = 1;
  uint64_t generation_ = 0;
  KeyStore *keys = nullptr;

  ShellView shell;
  int session_id = 0; // protected by lock
  int connecting_id = 0; // worker-only
  std::atomic<int> pending_disconnect_id{0};

  // Worker-only session objects.
  std::unique_ptr<adb::ITransport> transport;
  std::unique_ptr<adb::AdbConnection> conn;
  std::shared_ptr<adb::Crypto> crypto;
  TaskHandle_t worker_task = nullptr;

  static void worker_entry(void *);
  void worker_loop();
  void do_connect(int id);
  void do_disconnect();
  void do_shell(const std::string &cmd);
  void fail_device(int id, const std::string &reason);
  void handle_adb_event(adb::HandshakeEvent ev);
  static void adb_event_cb(void *ctx, adb::HandshakeEvent ev) {
    static_cast<DeviceManager *>(ctx)->handle_adb_event(ev);
  }
  void enqueue(WorkItem item);

public:
  DeviceManager();
  void start(KeyStore *keys);
  void scan();
  std::vector<Device> snapshot();
  uint64_t generation();
  KeyView key_info() const;
  bool add_wifi(const std::string &ip, uint16_t port);
  // Adds/updates a device discovered via mDNS _adb-tls-connect._tcp.
  bool add_wifi_tls(const std::string &instance, const std::string &ip,
                    uint16_t port);
  bool set_port(int id, uint16_t port);
  bool connect(int id);
  void disconnect();
  bool submit_shell(const std::string &cmd, uint32_t *seq_out = nullptr);
  bool wait_shell(uint32_t seq, ShellView &out, int timeout_ms);
  ShellView shell_view() const;
  ShellStatus shell_status() const;
  void regen_key();
  void usb_attached();
  void usb_detached();
};
