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
#include <utility>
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
  int stale_misses = 0; // consecutive mDNS polls where a TLS service was absent
};

enum class ActionKind {
  DeviceInfo,
  Packages,
  SettingsGet,
  SettingsPut,
  SettingsDelete,
  ForceStop,
};

struct ActionRequest {
  ActionKind kind = ActionKind::DeviceInfo;
  std::string package;
  std::string ns;
  std::string key;
  std::string value;
};

struct ActionView {
  bool busy = false;
  bool done = false;
  bool failed = false;
  uint32_t seq = 0;
  std::string title;
  ActionKind kind = ActionKind::DeviceInfo;
  std::vector<std::pair<std::string, std::string>> pairs;
  std::vector<std::string> items;
  std::string text;
  std::string error;
  int exit_code = -1;
  bool exit_known = false;
  bool truncated = false;
};

struct ActionStatus {
  bool busy = false;
  bool done = false;
  bool failed = false;
  uint32_t seq = 0;
  int exit_code = -1;
  bool exit_known = false;
  ActionKind kind = ActionKind::DeviceInfo;
};

enum class FileKind { Pull, Push };

struct FileRequest {
  FileKind kind = FileKind::Pull;
  std::string local_name;  // TF card filename (under /sdcard/)
  std::string remote_name; // phone filename (under /sdcard/esp32-adb/)
};

struct FileView {
  bool busy = false;
  bool done = false;
  bool failed = false;
  bool cancelled = false;
  uint32_t seq = 0;
  FileKind kind = FileKind::Pull;
  std::string local_name;
  std::string remote_name;
  uint64_t bytes = 0;
  uint64_t bytes_total = 0;
  std::string message;
  std::string error;
};

// Lightweight status polled by the UI every 30 ms; contains no strings.
struct FileStatus {
  bool busy = false;
  bool done = false;
  bool failed = false;
  uint32_t seq = 0;
  FileKind kind = FileKind::Pull;
  uint64_t bytes = 0;
  uint64_t bytes_total = 0;
};

struct ShellView {
  bool busy = false;
  bool done = false;
  uint32_t seq = 0;
  std::string cmd, out, err, error;
  int exit_code = -1;
  bool exit_known = false;
};

struct ShellStatus {
  bool busy = false;
  bool done = false;
  bool failed = false;
  uint32_t seq = 0;
  int exit_code = -1;
  bool exit_known = false;
};

struct KeyView {
  bool ready = false;
  std::string fingerprint;
};

// Lightweight authorization-wait status polled by the UI every 30 ms; contains
// no strings or vectors.
struct AuthPrompt {
  bool pending = false;
  uint32_t seq = 0;
  int device_id = 0;
  int seconds_left = 0;
};

class DeviceManager {
  struct WorkItem {
    enum Type { Connect, Disconnect, Shell, Action, File } type;
    int id = 0;
    uint32_t seq = 0;
    std::string cmd;
    ActionRequest action;
    FileRequest file;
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
  ActionView action;
  FileView file;
  std::atomic<bool> file_cancel{false};
  std::atomic<bool> connect_cancel{false};
  int session_id = 0; // protected by lock
  int connecting_id = 0; // worker-only
  std::atomic<int> pending_disconnect_id{0};
  std::atomic<int> lost_connect_id{0};
  AuthPrompt auth_prompt_;
  std::chrono::steady_clock::time_point auth_deadline_{};
  int cancelled_connect_id = 0; // protected by lock
  std::string cancelled_connect_reason; // protected by lock

  // Worker-only session objects.
  std::unique_ptr<adb::ITransport> transport;
  std::unique_ptr<adb::AdbConnection> conn;
  std::shared_ptr<adb::Crypto> crypto;
  TaskHandle_t worker_task = nullptr;

  static void worker_entry(void *);
  void worker_loop();
  void do_connect(int id);
  void do_disconnect();
  void do_shell(const std::string &cmd, uint32_t seq);
  void do_action(const ActionRequest &req, uint32_t seq);
  void do_file(const FileRequest &req, uint32_t seq);
  void fail_device(int id, const std::string &reason);
  void handle_adb_event(adb::HandshakeEvent ev);
  static void adb_event_cb(void *ctx, adb::HandshakeEvent ev) {
    static_cast<DeviceManager *>(ctx)->handle_adb_event(ev);
  }
  static bool connect_cancel_cb(void *ctx);
  void enqueue(WorkItem item);

public:
  DeviceManager();
  void start(KeyStore *keys);
  void scan();
  std::vector<Device> snapshot();
  uint64_t generation();
  KeyView key_info() const;
  AuthPrompt auth_prompt() const;
  bool add_wifi(const std::string &ip, uint16_t port);
  // Adds/updates a device discovered via mDNS _adb-tls-connect._tcp.
  bool add_wifi_tls(const std::string &instance, const std::string &ip,
                    uint16_t port);
  // Marks or removes wifi_tls devices whose mDNS service is no longer present.
  void prune_wifi_tls(const std::vector<std::string> &present);
  bool set_port(int id, uint16_t port);
  bool connect(int id);
  void disconnect();
  bool submit_shell(const std::string &cmd, uint32_t *seq_out = nullptr);
  bool wait_shell(uint32_t seq, ShellView &out, int timeout_ms);
  ShellView shell_view() const;
  ShellStatus shell_status() const;
  bool submit_action(const ActionRequest &req, uint32_t *seq_out = nullptr);
  bool wait_action(uint32_t seq, ActionView &out, int timeout_ms);
  ActionView action_view() const;
  ActionStatus action_status() const;
  bool submit_file(const FileRequest &req, uint32_t *seq_out = nullptr);
  bool wait_file(uint32_t seq, FileView &out, int timeout_ms);
  FileView file_view() const;
  FileStatus file_status() const;
  void cancel_file();
  void regen_key();
  void usb_attached();
  void usb_detached();
};
