#include "app_state.h"
#include "adb_actions.h"
#include "sync_protocol.h"
#include "storage.h"
#include "tls_transport.h"
#include "adb_usb.h"
#include "adb_wifi.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "key_store.h"
#include "lwip/sockets.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>
#include <sys/stat.h>
static const char *TAG = "mgr";
static constexpr int kFileIoTimeoutMs = 5000;
static constexpr int kFileTotalTimeoutMs = 300000;
// Bounded scratch for one sync transfer. Buffers larger than 4 KiB are
// explicitly allocated from PSRAM at the ESP-IDF boundary so that adb_core
// stays free of ESP-IDF dependencies; if PSRAM is unavailable, sync_protocol
// falls back to a bounded std::vector (SPIRAM_MALLOC_ALWAYSINTERNAL=4096).
struct PsramScratch {
  uint8_t *ptr = nullptr;
  size_t capacity = 0;
  explicit PsramScratch(size_t n) {
    if (n > 4096) {
      ptr = static_cast<uint8_t *>(heap_caps_malloc(n, MALLOC_CAP_SPIRAM));
      if (ptr)
        capacity = n;
    }
  }
  ~PsramScratch() {
    if (ptr)
      heap_caps_free(ptr);
  }
  PsramScratch(const PsramScratch &) = delete;
  PsramScratch &operator=(const PsramScratch &) = delete;
  adb::SyncBuffer view() const { return {ptr, capacity}; }
};

namespace {
class FileSource : public adb::SyncSource {
  FILE *f = nullptr;
  uint64_t sz = 0;

public:
  FileSource(FILE *fp, uint64_t size) : f(fp), sz(size) {}
  ~FileSource() override {
    if (f)
      fclose(f);
  }
  int read(uint8_t *buf, size_t len) override {
    size_t n = fread(buf, 1, len, f);
    if (n == 0)
      return ferror(f) ? -1 : 0;
    return int(n);
  }
  uint64_t size() const override { return sz; }
};

class FileSink : public adb::SyncSink {
  std::string tmp_path;
  std::string final_path;
  FILE *f = nullptr;
  bool committed = false;

public:
  FileSink(std::string tmp, std::string final_path)
      : tmp_path(std::move(tmp)), final_path(std::move(final_path)) {}
  ~FileSink() override { abort(); }
  bool open() {
    f = fopen(tmp_path.c_str(), "wb");
    return f != nullptr;
  }
  bool write(const uint8_t *buf, size_t len) override {
    if (!f)
      return false;
    if (len && fwrite(buf, 1, len, f) != len)
      return false;
    return true;
  }
  bool commit() override {
    if (!f)
      return false;
    bool ok = fflush(f) == 0 && ferror(f) == 0;
    fclose(f);
    f = nullptr;
    if (!ok) {
      remove(tmp_path.c_str());
      return false;
    }
    if (rename(tmp_path.c_str(), final_path.c_str()) != 0) {
      remove(final_path.c_str());
      if (rename(tmp_path.c_str(), final_path.c_str()) != 0) {
        remove(tmp_path.c_str());
        return false;
      }
    }
    committed = true;
    return true;
  }
  void abort() override {
    if (f) {
      fclose(f);
      f = nullptr;
    }
    if (!committed && !tmp_path.empty())
      remove(tmp_path.c_str());
  }
};
} // namespace

static std::string trim_text(const std::string &s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace((unsigned char)s[a]))
    ++a;
  while (b > a && std::isspace((unsigned char)s[b - 1]))
    --b;
  std::string r = s.substr(a, b - a);
  if (r.size() > 64)
    r.resize(64);
  return r;
}
static std::vector<Device>::iterator find_locked(std::vector<Device> &v,
                                                 int id) {
  return std::find_if(v.begin(), v.end(),
                      [id](const Device &d) { return d.id == id; });
}
static bool is_active(const Device &d) {
  return d.state == DeviceState::connecting ||
         d.state == DeviceState::authenticating ||
         d.state == DeviceState::connected;
}
// Consecutive mDNS misses required before a wifi_tls device is treated as gone.
static constexpr int kTlsMissLimit = 3;
static std::string endpoint_of(const Device &d) {
  return d.ip + ":" + std::to_string(d.port);
}

DeviceManager::DeviceManager() {}
void DeviceManager::worker_entry(void *arg) {
  static_cast<DeviceManager *>(arg)->worker_loop();
  vTaskDelete(nullptr);
}
void DeviceManager::start(KeyStore *k) {
  keys = k;
  scan();
  if (!worker_task)
    xTaskCreate(worker_entry, "adb-mgr", 16384, this, 2, &worker_task);
}
void DeviceManager::enqueue(WorkItem item) {
  std::lock_guard<std::mutex> g(work_lock);
  queue.push_back(std::move(item));
}
std::vector<Device> DeviceManager::snapshot() {
  std::lock_guard<std::mutex> g(lock);
  return devices;
}
uint64_t DeviceManager::generation() {
  std::lock_guard<std::mutex> g(lock);
  return generation_;
}
KeyView DeviceManager::key_info() const {
  KeyView v;
  if (!keys)
    return v;
  v.fingerprint = keys->fingerprint();
  v.ready = keys->ready();
  return v;
}
AuthPrompt DeviceManager::auth_prompt() const {
  std::lock_guard<std::mutex> g(lock);
  AuthPrompt p = auth_prompt_;
  if (p.pending) {
    auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                  auth_deadline_ - std::chrono::steady_clock::now())
                  .count();
    p.seconds_left = ms > 0 ? int((ms + 999) / 1000) : 0;
  }
  return p;
}
bool DeviceManager::connect_cancel_cb(void *ctx) {
  auto *m = static_cast<DeviceManager *>(ctx);
  return m->connect_cancel.load() || m->pending_disconnect_id.load() != 0 ||
         m->lost_connect_id.load() != 0;
}
void DeviceManager::regen_key() {
  if (keys)
    keys->regenerate();
}
bool DeviceManager::add_wifi(const std::string &ip, uint16_t port) {
  if (!port)
    return false;
  in_addr addr = {};
  if (inet_pton(AF_INET, ip.c_str(), &addr) != 1)
    return false;
  std::lock_guard<std::mutex> g(lock);
  auto it = std::find_if(devices.begin(), devices.end(), [&](const Device &d) {
    return !d.usb && !d.tls && d.ip == ip;
  });
  if (it != devices.end()) {
    if (is_active(*it))
      return false;
    it->manual = true;
    it->port = port;
    it->endpoint = endpoint_of(*it);
    if (it->lost) {
      it->lost = false;
      if (it->state == DeviceState::disconnected ||
          it->state == DeviceState::error ||
          it->state == DeviceState::discovered) {
        it->state = DeviceState::discovered;
        it->reason.clear();
      }
    }
    ++generation_;
    return true;
  }
  Device d;
  d.id = next_id++;
  d.name = "Wi-Fi " + ip;
  d.transport = "Wi-Fi";
  d.ip = ip;
  d.port = port;
  d.endpoint = endpoint_of(d);
  d.manual = true;
  devices.push_back(std::move(d));
  ++generation_;
  return true;
}
bool DeviceManager::add_wifi_tls(const std::string &instance,
                                 const std::string &ip, uint16_t port) {
  if (instance.empty() || !port)
    return false;
  in_addr addr = {};
  if (inet_pton(AF_INET, ip.c_str(), &addr) != 1)
    return false;
  std::lock_guard<std::mutex> g(lock);
  auto it = std::find_if(devices.begin(), devices.end(), [&](const Device &d) {
    return d.kind == "wifi_tls" && d.service_instance == instance;
  });
  if (it != devices.end()) {
    bool active = is_active(*it);
    bool changed = false;
    if (it->stale_misses) {
      it->stale_misses = 0;
      changed = true;
    }
    if (it->lost) {
      it->lost = false;
      changed = true;
      if (!active && (it->state == DeviceState::disconnected ||
                      it->state == DeviceState::error ||
                      it->state == DeviceState::discovered)) {
        it->state = DeviceState::discovered;
        it->reason.clear();
      }
    }
    if (!active && (it->ip != ip || it->port != port)) {
      it->ip = ip;
      it->port = port;
      it->endpoint = endpoint_of(*it);
      changed = true;
    }
    if (changed)
      ++generation_;
    return true;
  }
  Device d;
  d.id = next_id++;
  d.name = instance;
  d.service_instance = instance;
  d.transport = "Wi-Fi TLS";
  d.kind = "wifi_tls";
  d.tls = true;
  d.ip = ip;
  d.port = port;
  d.endpoint = endpoint_of(d);
  d.manual = true;
  devices.push_back(std::move(d));
  ++generation_;
  return true;
}
void DeviceManager::prune_wifi_tls(const std::vector<std::string> &present) {
  if (!wifi_mdns_ready())
    return;
  std::lock_guard<std::mutex> g(lock);
  bool changed = false;
  for (auto it = devices.begin(); it != devices.end();) {
    if (it->kind != "wifi_tls") {
      ++it;
      continue;
    }
    bool seen = std::find(present.begin(), present.end(),
                          it->service_instance) != present.end();
    if (seen) {
      bool was_lost = it->lost;
      if (it->stale_misses) {
        it->stale_misses = 0;
        changed = true;
      }
      if (it->lost) {
        it->lost = false;
        changed = true;
      }
      if (was_lost && !is_active(*it) &&
          (it->state == DeviceState::disconnected ||
           it->state == DeviceState::error ||
           it->state == DeviceState::discovered)) {
        it->state = DeviceState::discovered;
        it->reason.clear();
      }
      ++it;
      continue;
    }
    if (is_active(*it)) {
      ++it->stale_misses;
      if (it->stale_misses < kTlsMissLimit) {
        ++it;
        continue;
      }
      if (!it->lost) {
        it->lost = true;
        changed = true;
      }
      if (it->state == DeviceState::connecting ||
          it->state == DeviceState::authenticating) {
        lost_connect_id.store(it->id);
      } else if (it->state == DeviceState::connected) {
        it->state = DeviceState::disconnected;
        it->reason = "无线调试服务已消失 (lost)";
        if (session_id == it->id)
          pending_disconnect_id = it->id;
        changed = true;
      }
      ++it;
      continue;
    }
    if (++it->stale_misses >= kTlsMissLimit) {
      it = devices.erase(it);
      changed = true;
    } else {
      ++it;
    }
  }
  if (changed)
    ++generation_;
}
bool DeviceManager::set_port(int id, uint16_t port) {
  if (!port)
    return false;
  std::lock_guard<std::mutex> g(lock);
  auto it = find_locked(devices, id);
  if (it == devices.end() || it->usb || is_active(*it))
    return false;
  it->port = port;
  it->endpoint = endpoint_of(*it);
  ++generation_;
  return true;
}
void DeviceManager::scan() {
  std::lock_guard<std::mutex> sg(scan_lock);
  auto clients = wifi_scan_clients();
  bool usb_now = usb_is_attached();
  std::lock_guard<std::mutex> g(lock);
  bool changed = false;
  auto has_client = [&](const std::string &ip) {
    return std::any_of(clients.begin(), clients.end(),
                       [&](const WifiClient &c) { return c.ip == ip; });
  };
  for (const auto &c : clients) {
    auto it = std::find_if(devices.begin(), devices.end(), [&](const Device &d) {
      return !d.usb && !d.tls && d.ip == c.ip;
    });
    if (it != devices.end()) {
      if (it->lost) {
        it->lost = false;
        if (it->state == DeviceState::disconnected ||
            it->state == DeviceState::error ||
            it->state == DeviceState::discovered) {
          it->state = DeviceState::discovered;
          it->reason.clear();
        }
        changed = true;
      }
      auto ep = endpoint_of(*it);
      if (it->endpoint != ep) {
        it->endpoint = ep;
        changed = true;
      }
    } else {
      Device d;
      d.id = next_id++;
      d.name = "Wi-Fi " + c.ip;
      d.transport = "Wi-Fi";
      d.ip = c.ip;
      d.port = 5555;
      d.endpoint = endpoint_of(d);
      devices.push_back(std::move(d));
      changed = true;
    }
  }
  for (auto it = devices.begin(); it != devices.end();) {
    if (!it->usb && !it->manual && !has_client(it->ip)) {
      if (is_active(*it)) {
        if (!it->lost) {
          it->lost = true;
          changed = true;
        }
        if (it->state == DeviceState::connecting ||
            it->state == DeviceState::authenticating) {
          lost_connect_id.store(it->id);
        } else if (it->state == DeviceState::connected) {
          it->state = DeviceState::disconnected;
          it->reason = "设备已离开热点 (lost)";
          if (session_id == it->id)
            pending_disconnect_id = it->id;
          changed = true;
        }
      } else if (it->lost) {
        // Keep entries that were connected when they disappeared, marked lost.
      } else {
        it = devices.erase(it);
        changed = true;
        continue;
      }
    }
    ++it;
  }
  auto usb_it = std::find_if(devices.begin(), devices.end(),
                             [](const Device &d) { return d.usb; });
  if (usb_now) {
    if (usb_it == devices.end()) {
      Device d;
      d.id = next_id++;
      d.name = "USB 设备";
      d.transport = "USB";
      d.endpoint = "USB OTG";
      d.usb = true;
      devices.push_back(std::move(d));
      changed = true;
    } else if (usb_it->lost) {
      usb_it->lost = false;
      if (usb_it->state == DeviceState::disconnected ||
          usb_it->state == DeviceState::error ||
          usb_it->state == DeviceState::discovered) {
        usb_it->state = DeviceState::discovered;
        usb_it->reason.clear();
      }
      changed = true;
    }
  } else if (usb_it != devices.end()) {
    if (is_active(*usb_it)) {
      if (!usb_it->lost) {
        usb_it->lost = true;
        changed = true;
      }
      if (usb_it->state == DeviceState::connecting ||
          usb_it->state == DeviceState::authenticating) {
        lost_connect_id.store(usb_it->id);
      } else if (usb_it->state == DeviceState::connected) {
        usb_it->state = DeviceState::disconnected;
        usb_it->reason = "USB 设备已拔出 (lost)";
        if (session_id == usb_it->id)
          pending_disconnect_id = usb_it->id;
        changed = true;
      }
    } else if (!usb_it->lost) {
      devices.erase(usb_it);
      changed = true;
    }
  }
  std::vector<int> before;
  before.reserve(devices.size());
  for (auto &d : devices)
    before.push_back(d.id);
  std::sort(devices.begin(), devices.end(), [](const Device &a, const Device &b) {
    if (a.usb != b.usb)
      return !a.usb;
    if (!a.usb && a.ip != b.ip)
      return a.ip < b.ip;
    return a.id < b.id;
  });
  for (size_t i = 0; i < devices.size(); ++i)
    if (devices[i].id != before[i])
      changed = true;
  if (changed)
    ++generation_;
}
void DeviceManager::usb_attached() {
  std::lock_guard<std::mutex> g(lock);
  auto it = std::find_if(devices.begin(), devices.end(),
                         [](const Device &d) { return d.usb; });
  if (it == devices.end()) {
    Device d;
    d.id = next_id++;
    d.name = "USB 设备";
    d.transport = "USB";
    d.endpoint = "USB OTG";
    d.usb = true;
    devices.push_back(std::move(d));
    ++generation_;
  } else if (it->lost) {
    it->lost = false;
    if (it->state == DeviceState::disconnected ||
        it->state == DeviceState::error ||
        it->state == DeviceState::discovered) {
      it->state = DeviceState::discovered;
      it->reason.clear();
    }
    ++generation_;
  }
}
void DeviceManager::usb_detached() {
  std::lock_guard<std::mutex> g(lock);
  auto it = std::find_if(devices.begin(), devices.end(),
                         [](const Device &d) { return d.usb; });
  if (it == devices.end())
    return;
  if (is_active(*it)) {
    it->lost = true;
    if (it->state == DeviceState::connecting ||
        it->state == DeviceState::authenticating) {
      lost_connect_id.store(it->id);
      it->reason = "USB 设备已拔出 (lost)";
    } else if (it->state == DeviceState::connected) {
      it->state = DeviceState::disconnected;
      it->reason = "USB 设备已拔出 (lost)";
      if (session_id == it->id)
        pending_disconnect_id = it->id;
    } else {
      it->reason = "USB 设备已拔出 (lost)";
    }
    ++generation_;
  } else if (!it->lost) {
    devices.erase(it);
    ++generation_;
  }
}
bool DeviceManager::connect(int id) {
  std::lock_guard<std::mutex> g(lock);
  auto it = find_locked(devices, id);
  if (it == devices.end() || it->lost)
    return false;
  if (is_active(*it))
    return false;
  for (const auto &d : devices)
    if (is_active(d))
      return false;
  auth_prompt_.pending = false;
  cancelled_connect_id = 0;
  cancelled_connect_reason.clear();
  connect_cancel.store(false);
  lost_connect_id.store(0);
  it->state = DeviceState::connecting;
  it->reason = "连接中";
  ++generation_;
  WorkItem item;
  item.type = WorkItem::Connect;
  item.id = id;
  {
    std::lock_guard<std::mutex> wg(work_lock);
    if (session_id == 0) {
      queue.erase(std::remove_if(queue.begin(), queue.end(),
                                 [](const WorkItem &w) {
                                   return w.type == WorkItem::Disconnect;
                                 }),
                  queue.end());
    }
    queue.push_back(std::move(item));
  }
  return true;
}
void DeviceManager::disconnect() {
  file_cancel.store(true);
  connect_cancel.store(true);
  {
    std::lock_guard<std::mutex> g(lock);
    auth_prompt_.pending = false;
  }
  WorkItem item;
  item.type = WorkItem::Disconnect;
  enqueue(std::move(item));
}
bool DeviceManager::submit_shell(const std::string &cmd, uint32_t *seq_out) {
  if (cmd.empty())
    return false;
  std::lock_guard<std::mutex> g(lock);
  if (shell.busy || !session_id)
    return false;
  auto it = find_locked(devices, session_id);
  if (it == devices.end() || it->state != DeviceState::connected)
    return false;
  shell.busy = true;
  shell.done = false;
  shell.cmd = cmd;
  shell.out.clear();
  shell.err.clear();
  shell.error.clear();
  shell.exit_code = -1;
  shell.exit_known = false;
  ++shell.seq;
  if (seq_out)
    *seq_out = shell.seq;
  WorkItem item;
  item.type = WorkItem::Shell;
  item.seq = shell.seq;
  item.cmd = cmd;
  {
    std::lock_guard<std::mutex> wg(work_lock);
    queue.push_back(std::move(item));
  }
  return true;
}
bool DeviceManager::wait_shell(uint32_t seq, ShellView &out, int timeout_ms) {
  auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  for (;;) {
    {
      std::lock_guard<std::mutex> g(lock);
      if (shell.seq != seq) {
        out = ShellView{};
        out.seq = seq;
        out.error = "结果已被新操作覆盖";
        return false;
      }
      if (shell.done) {
        out = shell;
        return true;
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      std::lock_guard<std::mutex> g(lock);
      if (shell.seq != seq) {
        out = ShellView{};
        out.seq = seq;
        out.error = "结果已被新操作覆盖";
        return false;
      }
      out = shell;
      if (!out.done)
        out.error = "等待 Shell 结果超时";
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
ShellView DeviceManager::shell_view() const {
  std::lock_guard<std::mutex> g(lock);
  return shell;
}
ShellStatus DeviceManager::shell_status() const {
  std::lock_guard<std::mutex> g(lock);
  ShellStatus s;
  s.busy = shell.busy;
  s.done = shell.done;
  s.failed = !shell.error.empty();
  s.seq = shell.seq;
  s.exit_code = shell.exit_code;
  s.exit_known = shell.exit_known;
  return s;
}
static std::string action_title(ActionKind kind) {
  switch (kind) {
  case ActionKind::DeviceInfo:
    return "设备信息";
  case ActionKind::Packages:
    return "应用包";
  case ActionKind::SettingsGet:
    return "读取设置";
  case ActionKind::SettingsPut:
    return "修改设置";
  case ActionKind::SettingsDelete:
    return "删除设置";
  case ActionKind::ForceStop:
    return "强制停止";
  }
  return "操作";
}
bool DeviceManager::submit_action(const ActionRequest &req, uint32_t *seq_out) {
  std::string check;
  switch (req.kind) {
  case ActionKind::DeviceInfo:
  case ActionKind::Packages:
    break;
  case ActionKind::SettingsGet:
    if (!adb::build_settings_get(req.ns, req.key, check))
      return false;
    break;
  case ActionKind::SettingsPut:
    if (!adb::build_settings_put(req.ns, req.key, req.value, check))
      return false;
    break;
  case ActionKind::SettingsDelete:
    if (!adb::build_settings_delete(req.ns, req.key, check))
      return false;
    break;
  case ActionKind::ForceStop:
    if (!adb::build_force_stop(req.package, check))
      return false;
    break;
  default:
    return false;
  }
  std::lock_guard<std::mutex> g(lock);
  if (action.busy || !session_id)
    return false;
  auto it = find_locked(devices, session_id);
  if (it == devices.end() || it->state != DeviceState::connected)
    return false;
  uint32_t next_seq = action.seq + 1;
  action = ActionView{};
  action.busy = true;
  action.done = false;
  action.failed = false;
  action.seq = next_seq;
  action.kind = req.kind;
  action.title = action_title(req.kind);
  if (seq_out)
    *seq_out = action.seq;
  WorkItem item;
  item.type = WorkItem::Action;
  item.seq = action.seq;
  item.action = req;
  {
    std::lock_guard<std::mutex> wg(work_lock);
    queue.push_back(std::move(item));
  }
  return true;
}
bool DeviceManager::wait_action(uint32_t seq, ActionView &out, int timeout_ms) {
  auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  for (;;) {
    {
      std::lock_guard<std::mutex> g(lock);
      if (action.seq != seq) {
        out = ActionView{};
        out.seq = seq;
        out.done = true;
        out.failed = true;
        out.error = "结果已被新操作覆盖";
        return false;
      }
      if (action.done) {
        out = action;
        return true;
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      std::lock_guard<std::mutex> g(lock);
      if (action.seq != seq) {
        out = ActionView{};
        out.seq = seq;
        out.done = true;
        out.failed = true;
        out.error = "结果已被新操作覆盖";
        return false;
      }
      out = action;
      if (!out.done)
        out.error = "等待操作结果超时";
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
ActionView DeviceManager::action_view() const {
  std::lock_guard<std::mutex> g(lock);
  return action;
}
ActionStatus DeviceManager::action_status() const {
  std::lock_guard<std::mutex> g(lock);
  ActionStatus s;
  s.busy = action.busy;
  s.done = action.done;
  s.failed = action.failed;
  s.seq = action.seq;
  s.exit_code = action.exit_code;
  s.exit_known = action.exit_known;
  s.kind = action.kind;
  return s;
}
bool DeviceManager::submit_file(const FileRequest &req, uint32_t *seq_out) {
  std::string local = req.local_name, remote = req.remote_name;
  if (req.kind == FileKind::Pull) {
    if (remote.empty())
      remote = local;
    if (local.empty())
      local = remote;
  } else {
    if (local.empty())
      return false;
    if (remote.empty())
      remote = local;
  }
  std::string lclean, rclean;
  if (!adb::sanitize_sync_name(local, lclean) ||
      !adb::sanitize_sync_name(remote, rclean))
    return false;
  if (!storage_mounted())
    return false;
  std::lock_guard<std::mutex> g(lock);
  if (file.busy || !session_id)
    return false;
  auto it = find_locked(devices, session_id);
  if (it == devices.end() || it->state != DeviceState::connected)
    return false;
  uint32_t next_seq = file.seq + 1;
  file = FileView{};
  file.busy = true;
  file.seq = next_seq;
  file.kind = req.kind;
  file.local_name = lclean;
  file.remote_name = rclean;
  file_cancel.store(false);
  if (seq_out)
    *seq_out = file.seq;
  WorkItem item;
  item.type = WorkItem::File;
  item.seq = file.seq;
  item.file.kind = req.kind;
  item.file.local_name = lclean;
  item.file.remote_name = rclean;
  {
    std::lock_guard<std::mutex> wg(work_lock);
    queue.push_back(std::move(item));
  }
  return true;
}
bool DeviceManager::wait_file(uint32_t seq, FileView &out, int timeout_ms) {
  auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  for (;;) {
    {
      std::lock_guard<std::mutex> g(lock);
      if (file.seq != seq) {
        out = FileView{};
        out.seq = seq;
        out.done = true;
        out.failed = true;
        out.error = "结果已被新操作覆盖";
        return false;
      }
      if (file.done) {
        out = file;
        return true;
      }
    }
    if (std::chrono::steady_clock::now() >= deadline) {
      std::lock_guard<std::mutex> g(lock);
      if (file.seq != seq) {
        out = FileView{};
        out.seq = seq;
        out.done = true;
        out.failed = true;
        out.error = "结果已被新操作覆盖";
        return false;
      }
      out = file;
      if (!out.done)
        out.error = "等待文件传输超时";
      return false;
    }
    vTaskDelay(pdMS_TO_TICKS(20));
  }
}
FileView DeviceManager::file_view() const {
  std::lock_guard<std::mutex> g(lock);
  return file;
}
FileStatus DeviceManager::file_status() const {
  std::lock_guard<std::mutex> g(lock);
  FileStatus s;
  s.busy = file.busy;
  s.done = file.done;
  s.failed = file.failed;
  s.seq = file.seq;
  s.kind = file.kind;
  s.bytes = file.bytes;
  s.bytes_total = file.bytes_total;
  return s;
}
void DeviceManager::cancel_file() {
  std::lock_guard<std::mutex> g(lock);
  if (file.busy)
    file_cancel.store(true);
}
void DeviceManager::fail_device(int id, const std::string &reason) {
  std::lock_guard<std::mutex> g(lock);
  if (auth_prompt_.pending && auth_prompt_.device_id == id)
    auth_prompt_.pending = false;
  auto it = find_locked(devices, id);
  if (it == devices.end())
    return;
  ESP_LOGW(TAG, "device %d connect failed: %s", id, reason.c_str());
  if (it->lost) {
    it->state = DeviceState::disconnected;
    it->reason = reason;
  } else {
    it->state = DeviceState::error;
    it->reason = reason;
  }
  ++generation_;
}
void DeviceManager::handle_adb_event(adb::HandshakeEvent ev) {
  std::lock_guard<std::mutex> g(lock);
  if (connect_cancel.load() || pending_disconnect_id.load() != 0 ||
      lost_connect_id.load() != 0)
    return;
  auto it = find_locked(devices, connecting_id);
  if (it == devices.end() || it->lost)
    return;
  if (ev == adb::HandshakeEvent::Token ||
      ev == adb::HandshakeEvent::SignatureSent) {
    if (it->state == DeviceState::connecting) {
      it->state = DeviceState::authenticating;
      it->reason = "认证中";
      ++generation_;
    }
  } else if (ev == adb::HandshakeEvent::PublicKeySent) {
    it->state = DeviceState::authenticating;
    it->reason = "请在手机上允许 USB 调试";
    ++generation_;
  } else if (ev == adb::HandshakeEvent::AwaitingAuthorization) {
    it->state = DeviceState::authenticating;
    it->reason = "请在手机上允许 USB 调试";
    auth_prompt_.pending = true;
    auth_prompt_.device_id = connecting_id;
    ++auth_prompt_.seq;
    auth_deadline_ = std::chrono::steady_clock::now() +
                     std::chrono::milliseconds(adb::kAuthWaitMs);
    ++generation_;
  } else if (ev == adb::HandshakeEvent::Connected) {
    it->state = DeviceState::connected;
    it->reason.clear();
    if (auth_prompt_.pending && auth_prompt_.device_id == connecting_id)
      auth_prompt_.pending = false;
    ++generation_;
  }
}
void DeviceManager::do_connect(int id) {
  Device dev;
  {
    std::lock_guard<std::mutex> g(lock);
    auto it = find_locked(devices, id);
    if (it == devices.end())
      return;
    dev = *it;
    if (!dev.lost && it->state != DeviceState::connecting) {
      it->state = DeviceState::connecting;
      it->reason = "连接中";
      ++generation_;
    }
  }
  if (dev.lost) {
    fail_device(id, "设备已丢失");
    return;
  }

  if (!keys) {
    fail_device(id, "密钥模块不可用");
    return;
  }
  std::shared_ptr<adb::Crypto> c;
  auto key_deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (!(c = keys->crypto())) {
    bool lost = false;
    {
      std::lock_guard<std::mutex> g(lock);
      auto it = find_locked(devices, id);
      lost = it == devices.end() || it->lost;
    }
    if (lost) {
      fail_device(id, "设备已丢失");
      return;
    }
    if (std::chrono::steady_clock::now() >= key_deadline) {
      fail_device(id, "密钥未就绪");
      return;
    }
    vTaskDelay(pdMS_TO_TICKS(100));
  }
  std::unique_ptr<adb::ITransport> tr;
  if (dev.usb) {
    tr = usb_create_transport();
    if (!tr) {
      fail_device(id, "USB 设备不可用");
      return;
    }
  } else if (dev.tls) {
    try {
      std::string cert, pem;
      if (!keys->identity(cert, pem)) throw std::runtime_error("密钥未就绪");
      c = std::make_shared<adb::Crypto>();
      c->import_pem(pem);
      tr = std::make_unique<TlsTransport>(dev.ip, dev.port, cert, pem, 5000, 10000, true);
    } catch (const std::exception &e) { fail_device(id, e.what()); return; }
  } else {
    tr = std::make_unique<TcpTransport>(dev.ip, dev.port, 5000);
  }
  if (!tr->open()) {
    tr->close();
    fail_device(id, dev.tls ? "TLS TCP 连接失败: " + static_cast<TlsTransport *>(tr.get())->error() : dev.usb ? "USB 打开失败" : "TCP 连接失败/超时");
    return;
  }
  auto connection = std::make_unique<adb::AdbConnection>(*tr, *c);
  connecting_id = id;
  connection->set_event_callback(&DeviceManager::adb_event_cb, this);
  connection->set_cancel_check(&DeviceManager::connect_cancel_cb, this);
  auto finish_cancelled = [&]() {
    connecting_id = 0;
    if (connection)
      connection->disconnect();
    if (tr)
      tr->close();
    const std::string reason = "已取消等待授权";
    {
      std::lock_guard<std::mutex> g(lock);
      if (auth_prompt_.pending && auth_prompt_.device_id == id)
        auth_prompt_.pending = false;
      auto it = find_locked(devices, id);
      if (it != devices.end()) {
        it->state = DeviceState::disconnected;
        it->reason = reason;
        ++generation_;
      }
      cancelled_connect_id = id;
      cancelled_connect_reason = reason;
      lost_connect_id.store(0);
    }
  };
  try {
    connection->connect(10000, adb::kAuthWaitMs);
  } catch (const std::exception &e) {
    std::string err = e.what();
    bool cancelled = connect_cancel.load() ||
                     err.find("cancelled") != std::string::npos ||
                     err.find("取消") != std::string::npos;
    if (cancelled) {
      finish_cancelled();
      return;
    }
    connecting_id = 0;
    tr->close();
    std::string reason = std::string("握手失败: ") + err;
    if (dev.tls) {
      auto detail = static_cast<TlsTransport *>(tr.get())->error();
      if (!detail.empty()) reason += " (TLS: " + detail + ")";
    }
    fail_device(id, reason);
    return;
  }
  if (connect_cancel.load() || lost_connect_id.load() == id) {
    finish_cancelled();
    return;
  }
  connecting_id = 0;
  bool ok = false;
  {
    std::lock_guard<std::mutex> g(lock);
    auto it = find_locked(devices, id);
    if (it != devices.end() && !it->lost) {
      ok = true;
    } else if (it != devices.end() && it->lost) {
      it->state = DeviceState::disconnected;
      it->reason = "设备已离开热点 (lost)";
      ++generation_;
    }
  }
  if (!ok) {
    tr->close();
    return;
  }
  transport = std::move(tr);
  conn = std::move(connection);
  crypto = c;
  {
    std::lock_guard<std::mutex> g(lock);
    session_id = id;
    if (auth_prompt_.pending && auth_prompt_.device_id == id)
      auth_prompt_.pending = false;
    auto it = find_locked(devices, id);
    if (it != devices.end()) {
      it->state = DeviceState::connected;
      it->reason.clear();
      ++generation_;
    }
  }
  try {
    auto r = adb::run_shell(*conn, "getprop ro.product.model", 5000);
    std::string model = trim_text(r.stdout_text);
    if (!model.empty()) {
      std::lock_guard<std::mutex> g(lock);
      auto it = find_locked(devices, id);
      if (it != devices.end()) {
        it->model = model;
        it->name = model;
        ++generation_;
      }
    }
  } catch (const std::exception &e) {
    ESP_LOGW(TAG, "model query failed: %s", e.what());
    if (!transport || !transport->is_connected()) {
      if (transport)
        transport->close();
      conn.reset();
      transport.reset();
      crypto.reset();
      std::lock_guard<std::mutex> g(lock);
      if (session_id == id)
        session_id = 0;
      auto it = find_locked(devices, id);
      if (it != devices.end() && !it->lost) {
        it->state = DeviceState::error;
        it->reason = "连接断开";
        ++generation_;
      }
    }
  }
}
void DeviceManager::do_disconnect() {
  if (conn) {
    try {
      if (conn->stream_open())
        conn->close_stream(200);
    } catch (...) {
    }
  }
  if (transport)
    transport->close();
  conn.reset();
  transport.reset();
  crypto.reset();
  std::lock_guard<std::mutex> g(lock);
  {
    std::lock_guard<std::mutex> wg(work_lock);
    queue.erase(std::remove_if(queue.begin(), queue.end(),
                               [](const WorkItem &w) {
                                 return w.type == WorkItem::Shell ||
                                        w.type == WorkItem::Action ||
                                        w.type == WorkItem::File;
                               }),
                queue.end());
  }
  int id = session_id;
  session_id = 0;
  int keep_id = cancelled_connect_id;
  std::string keep_reason = cancelled_connect_reason;
  cancelled_connect_id = 0;
  cancelled_connect_reason.clear();
  connect_cancel.store(false);
  lost_connect_id.store(0);
  auth_prompt_.pending = false;
  if (shell.busy) {
    shell.busy = false;
    shell.done = true;
    shell.error = "已断开";
  }
  if (action.busy) {
    action.busy = false;
    action.done = true;
    action.failed = true;
    action.error = "已断开";
  }
  std::vector<std::pair<std::string, std::string>>().swap(action.pairs);
  std::vector<std::string>().swap(action.items);
  std::string().swap(action.text);
  if (file.busy) {
    file.busy = false;
    file.done = true;
    file.failed = true;
    file.error = "已断开";
  } else {
    file.done = false;
    file.failed = false;
    file.cancelled = false;
    file.bytes = 0;
    file.bytes_total = 0;
    std::string().swap(file.error);
  }
  std::string().swap(file.local_name);
  std::string().swap(file.remote_name);
  std::string().swap(file.message);
  file_cancel.store(false);
  for (auto &d : devices) {
    if (d.id == keep_id && !d.lost) {
      d.state = DeviceState::disconnected;
      d.reason = keep_reason;
      ++generation_;
      continue;
    }
    if (d.lost) {
      if (d.id == id) {
        d.state = DeviceState::discovered;
        ++generation_;
      }
      continue;
    }
    if (d.state == DeviceState::connecting ||
        d.state == DeviceState::authenticating ||
        d.state == DeviceState::connected || d.state == DeviceState::error ||
        d.state == DeviceState::disconnected) {
      d.state = DeviceState::discovered;
      d.reason.clear();
      ++generation_;
    }
  }
}
void DeviceManager::do_shell(const std::string &cmd, uint32_t seq) {
  adb::ShellResult res;
  std::string err;
  bool ok = true;
  if (!conn || !transport || !transport->is_connected()) {
    ok = false;
    err = "未连接";
  } else {
    try {
      res = adb::run_shell(*conn, cmd, 15000);
    } catch (const std::exception &e) {
      ok = false;
      err = e.what();
    }
  }
  bool alive = transport && transport->is_connected();
  bool log_shell_failure = false;
  {
    std::lock_guard<std::mutex> g(lock);
    if (shell.seq == seq) {
      shell.busy = false;
      shell.done = true;
      if (ok) {
        shell.out = std::move(res.stdout_text);
        shell.err = std::move(res.stderr_text);
        shell.exit_code = res.exit_code;
        shell.exit_known = res.exit_known;
        shell.error.clear();
      } else {
        shell.error = err;
        log_shell_failure = true;
      }
    }
  }
  if (log_shell_failure)
    ESP_LOGW(TAG, "shell failed (seq=%u): %s", seq, err.c_str());
  if (!ok && !alive) {
    if (transport)
      transport->close();
    conn.reset();
    transport.reset();
    crypto.reset();
    std::lock_guard<std::mutex> g(lock);
    int id = session_id;
    session_id = 0;
    if (id) {
      auto it = find_locked(devices, id);
      if (it != devices.end() && !it->lost) {
        it->state = DeviceState::error;
        it->reason = "连接断开: " + err;
        ++generation_;
      }
    }
  }
}
void DeviceManager::do_action(const ActionRequest &req, uint32_t seq) {
  ActionView result;
  {
    std::lock_guard<std::mutex> g(lock);
    if (action.seq != seq) {
      result.seq = seq;
      result.title = action_title(req.kind);
      result.kind = req.kind;
    } else {
      result.seq = action.seq;
      result.title = action.title;
      result.kind = action.kind;
    }
  }
  bool ok = true;
  bool failed = false;
  int exit_code = -1;
  bool exit_known = false;
  std::string err;
  if (!conn || !transport || !transport->is_connected()) {
    ok = false;
    failed = true;
    err = "未连接";
  } else {
    try {
      switch (req.kind) {
      case ActionKind::DeviceInfo: {
        std::string stderr_all;
        int first_nonzero_exit = 0;
        bool all_known = true;
        auto deadline = std::chrono::steady_clock::now() +
                        std::chrono::milliseconds(15000);
        for (size_t i = 0; i < adb::kDeviceInfoKeyCount; ++i) {
          if (pending_disconnect_id.load() != 0) {
            ok = false;
            err = "已断开";
            break;
          }
          auto now = std::chrono::steady_clock::now();
          if (now >= deadline) {
            ok = false;
            err = "操作超时";
            break;
          }
          int remaining = int(
              std::chrono::duration_cast<std::chrono::milliseconds>(
                  deadline - now)
                  .count());
          if (remaining <= 0) {
            ok = false;
            err = "操作超时";
            break;
          }
          std::string cmd;
          if (!adb::build_getprop(adb::kDeviceInfoKeys[i], cmd)) {
            ok = false;
            err = "参数无效";
            break;
          }
          auto r = adb::run_shell(*conn, cmd, remaining);
          result.pairs.emplace_back(adb::kDeviceInfoKeys[i],
                                    adb::trim(r.stdout_text));
          if (r.exit_known) {
            if (r.exit_code != 0 && first_nonzero_exit == 0)
              first_nonzero_exit = r.exit_code;
          } else {
            all_known = false;
          }
          if (!r.stderr_text.empty())
            stderr_all += r.stderr_text;
        }
        if (ok) {
          exit_known = all_known;
          exit_code = exit_known ? first_nonzero_exit : -1;
          std::string se = adb::trim(stderr_all);
          if (!se.empty())
            err = se;
          else if (exit_known && exit_code != 0)
            err = "exit " + std::to_string(exit_code);
        }
        break;
      }
      case ActionKind::Packages: {
        auto r = adb::run_shell(*conn, "pm list packages", 15000);
        auto parsed = adb::parse_packages(r.stdout_text);
        result.items = std::move(parsed.packages);
        result.truncated = parsed.truncated;
        exit_code = r.exit_code;
        exit_known = r.exit_known;
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_known && exit_code != 0)
          err = "exit " + std::to_string(exit_code);
        break;
      }
      case ActionKind::SettingsGet: {
        std::string cmd;
        if (!adb::build_settings_get(req.ns, req.key, cmd)) {
          ok = false;
          err = "参数无效";
          break;
        }
        auto r = adb::run_shell(*conn, cmd, 10000);
        result.text = adb::trim(r.stdout_text);
        exit_code = r.exit_code;
        exit_known = r.exit_known;
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_known && exit_code != 0)
          err = "exit " + std::to_string(exit_code);
        break;
      }
      case ActionKind::SettingsPut: {
        std::string cmd;
        if (!adb::build_settings_put(req.ns, req.key, req.value, cmd)) {
          ok = false;
          err = "参数无效";
          break;
        }
        auto r = adb::run_shell(*conn, cmd, 10000);
        result.text = adb::trim(r.stdout_text);
        exit_code = r.exit_code;
        exit_known = r.exit_known;
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_known && exit_code != 0)
          err = "exit " + std::to_string(exit_code);
        break;
      }
      case ActionKind::SettingsDelete: {
        std::string cmd;
        if (!adb::build_settings_delete(req.ns, req.key, cmd)) {
          ok = false;
          err = "参数无效";
          break;
        }
        auto r = adb::run_shell(*conn, cmd, 10000);
        result.text = adb::trim(r.stdout_text);
        exit_code = r.exit_code;
        exit_known = r.exit_known;
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_known && exit_code != 0)
          err = "exit " + std::to_string(exit_code);
        break;
      }
      case ActionKind::ForceStop: {
        std::string cmd;
        if (!adb::build_force_stop(req.package, cmd)) {
          ok = false;
          err = "参数无效";
          break;
        }
        auto r = adb::run_shell(*conn, cmd, 10000);
        result.text = adb::trim(r.stdout_text);
        exit_code = r.exit_code;
        exit_known = r.exit_known;
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_known && exit_code != 0)
          err = "exit " + std::to_string(exit_code);
        break;
      }
      default:
        ok = false;
        err = "未知操作";
        break;
      }
    } catch (const std::exception &e) {
      ok = false;
      err = e.what();
    }
  }
  failed = !ok || (exit_known && exit_code != 0) || !err.empty();
  bool alive = transport && transport->is_connected();
  {
    std::lock_guard<std::mutex> g(lock);
    if (action.seq == seq) {
      action.busy = false;
      action.done = true;
      action.failed = failed;
      action.pairs = std::move(result.pairs);
      action.items = std::move(result.items);
      action.text = std::move(result.text);
      action.error = err;
      action.exit_code = exit_code;
      action.exit_known = exit_known;
      action.truncated = result.truncated;
    }
  }
  if (!ok)
    ESP_LOGW(TAG, "action failed (seq=%u): %s", seq, err.c_str());
  if (!ok && !alive) {
    if (transport)
      transport->close();
    conn.reset();
    transport.reset();
    crypto.reset();
    std::lock_guard<std::mutex> g(lock);
    int id = session_id;
    session_id = 0;
    if (id) {
      auto it = find_locked(devices, id);
      if (it != devices.end() && !it->lost) {
        it->state = DeviceState::error;
        it->reason = "连接断开: " + err;
        ++generation_;
      }
    }
  }
}
void DeviceManager::do_file(const FileRequest &req, uint32_t seq) {
  bool ok = false;
  bool cancelled = false;
  std::string err, msg;
  uint64_t bytes = 0, total = 0;
  auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(kFileTotalTimeoutMs);
  bool timed_out = false;
  auto cancel_cb = [&]() {
    if (file_cancel.load())
      return true;
    if (pending_disconnect_id.load() != 0)
      return true;
    if (std::chrono::steady_clock::now() >= deadline) {
      timed_out = true;
      return true;
    }
    return false;
  };
  auto progress_cb = [&](uint64_t b, uint64_t t) {
    bytes = b;
    if (t)
      total = t;
    std::lock_guard<std::mutex> g(lock);
    if (file.seq == seq) {
      file.bytes = b;
      if (t)
        file.bytes_total = t;
    }
  };
  auto cancel_reason = [&]() -> std::string {
    if (timed_out)
      return "传输超时";
    if (file_cancel.load())
      return "已取消";
    if (pending_disconnect_id.load() != 0)
      return "已断开";
    return "已取消";
  };
  if (!conn || !transport || !transport->is_connected()) {
    err = "未连接";
  } else if (!storage_mounted()) {
    err = "未检测到 TF 卡";
  } else {
    std::string local_path, remote_path;
    if (!adb::build_local_path(req.local_name, local_path) ||
        !adb::build_remote_path(req.remote_name, remote_path)) {
      err = "文件名无效";
    } else if (cancel_cb()) {
      cancelled = true;
      err = cancel_reason();
    } else {
      adb::AdbSyncChannel ch(*conn, kFileIoTimeoutMs);
      if (!ch.open()) {
        err = "无法打开 sync 流";
      } else {
        // Cap the chunk by the negotiated A_WRTE maxdata and SYNC_DATA_MAX
        // (64 KiB), and provide PSRAM scratch for the enlarged buffer.
        auto sync_opts =
            adb::SyncTransferOptions::for_maxdata(conn->effective_maxdata());
        PsramScratch scratch(sync_opts.chunk_size);
        sync_opts.scratch = scratch.view();
        // Never let a failed PSRAM allocation fall back to a 64 KiB vector on
        // the internal heap (only ~131 KiB DIRAM left): drop to the 4 KiB
        // track and log instead.
        if (sync_opts.chunk_size > adb::kMaxDataV1 && !scratch.ptr) {
          ESP_LOGW(TAG, "PSRAM scratch alloc failed (%u B), falling back to 4 KiB chunks",
                   unsigned(sync_opts.chunk_size));
          sync_opts.chunk_size = adb::kMaxDataV1;
        }
        try {
          if (req.kind == FileKind::Pull) {
            adb::SyncStat st;
            auto sr = adb::sync_stat(ch, remote_path, st, cancel_cb);
            if (!sr.ok) {
              cancelled = sr.cancelled;
              err = sr.cancelled ? cancel_reason() : sr.error;
            } else if (!st.exists()) {
              err = "远端文件不存在";
            } else {
              total = st.size;
              {
                std::lock_guard<std::mutex> g(lock);
                if (file.seq == seq)
                  file.bytes_total = total;
              }
              std::string tmp = local_path + ".part";
              FileSink sink(tmp, local_path);
              if (!sink.open()) {
                err = "无法创建本地文件";
              } else {
                auto res =
                    adb::sync_pull(ch, remote_path, sink, total, progress_cb,
                                   cancel_cb, sync_opts);
                if (res.ok) {
                  ok = true;
                  bytes = res.bytes;
                  msg = "已保存到 " + local_path;
                } else {
                  cancelled = res.cancelled;
                  err = res.cancelled ? cancel_reason() : res.error;
                }
              }
            }
          } else {
            struct stat st;
            if (stat(local_path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) {
              err = "本地文件不存在";
            } else {
              total = uint64_t(st.st_size);
              {
                std::lock_guard<std::mutex> g(lock);
                if (file.seq == seq)
                  file.bytes_total = total;
              }
              FILE *f = fopen(local_path.c_str(), "rb");
              if (!f) {
                err = "无法打开本地文件";
              } else {
                FileSource src(f, total);
                auto res = adb::sync_push(ch, remote_path, src,
                                          adb::kSyncModeReg | 0644,
                                          uint32_t(st.st_mtime), progress_cb,
                                          cancel_cb, sync_opts);
                if (res.ok) {
                  ok = true;
                  bytes = res.bytes;
                  msg = "已推送到 " + remote_path;
                } else {
                  cancelled = res.cancelled;
                  err = res.cancelled ? cancel_reason() : res.error;
                }
              }
            }
          }
        } catch (const std::exception &e) {
          err = e.what();
        }
        ch.close();
      }
    }
  }
  bool alive = transport && transport->is_connected();
  {
    std::lock_guard<std::mutex> g(lock);
    if (file.seq == seq) {
      file.busy = false;
      file.done = true;
      file.failed = !ok;
      file.cancelled = cancelled;
      file.bytes = bytes;
      file.bytes_total = total;
      file.error = err;
      file.message = msg;
    }
  }
  // Cancellation is a user action, not a failure; log only genuine failures.
  if (!ok && !cancelled)
    ESP_LOGW(TAG, "file transfer failed (seq=%u): %s", seq, err.c_str());
  if (!ok && !alive) {
    if (transport)
      transport->close();
    conn.reset();
    transport.reset();
    crypto.reset();
    std::lock_guard<std::mutex> g(lock);
    int id = session_id;
    session_id = 0;
    if (id) {
      auto it = find_locked(devices, id);
      if (it != devices.end() && !it->lost) {
        it->state = DeviceState::error;
        it->reason = "连接断开: " + err;
        ++generation_;
      }
    }
  }
}
void DeviceManager::worker_loop() {
  auto last_scan = std::chrono::steady_clock::now() - std::chrono::seconds(5);
  for (;;) {
    auto now = std::chrono::steady_clock::now();
    if (now - last_scan >= std::chrono::milliseconds(2000)) {
      scan();
      last_scan = std::chrono::steady_clock::now();
    }
    int pid = pending_disconnect_id.exchange(0);
    if (pid) {
      int sid = 0;
      {
        std::lock_guard<std::mutex> g(lock);
        sid = session_id;
      }
      if (pid == sid)
        do_disconnect();
    }
    WorkItem item;
    bool has = false;
    {
      std::lock_guard<std::mutex> wg(work_lock);
      if (!queue.empty()) {
        item = std::move(queue.front());
        queue.erase(queue.begin());
        has = true;
      }
    }
    if (has) {
      if (item.type == WorkItem::Connect)
        do_connect(item.id);
      else if (item.type == WorkItem::Disconnect)
        do_disconnect();
      else if (item.type == WorkItem::Shell)
        do_shell(item.cmd, item.seq);
      else if (item.type == WorkItem::Action)
        do_action(item.action, item.seq);
      else if (item.type == WorkItem::File)
        do_file(item.file, item.seq);
      continue;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
