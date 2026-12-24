#include "app_state.h"
#include "adb_actions.h"
#include "tls_transport.h"
#include "adb_usb.h"
#include "adb_wifi.h"
#include "esp_log.h"
#include "key_store.h"
#include "lwip/sockets.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <stdexcept>
static const char *TAG = "mgr";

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
      if (it->state == DeviceState::connected) {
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
        if (it->state == DeviceState::connected) {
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
      if (usb_it->state == DeviceState::connected) {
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
    if (it->state == DeviceState::connected) {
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
  it->state = DeviceState::connecting;
  it->reason = "连接中";
  ++generation_;
  WorkItem item;
  item.type = WorkItem::Connect;
  item.id = id;
  {
    std::lock_guard<std::mutex> wg(work_lock);
    queue.push_back(std::move(item));
  }
  return true;
}
void DeviceManager::disconnect() {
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
  s.kind = action.kind;
  return s;
}
void DeviceManager::fail_device(int id, const std::string &reason) {
  std::lock_guard<std::mutex> g(lock);
  auto it = find_locked(devices, id);
  if (it == devices.end())
    return;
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
  } else if (ev == adb::HandshakeEvent::Connected) {
    it->state = DeviceState::connected;
    it->reason.clear();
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
  try {
    connection->connect(10000);
  } catch (const std::exception &e) {
    connecting_id = 0;
    tr->close();
    std::string reason = std::string("握手失败: ") + e.what();
    if (dev.tls) {
      auto detail = static_cast<TlsTransport *>(tr.get())->error();
      if (!detail.empty()) reason += " (TLS: " + detail + ")";
    }
    fail_device(id, reason);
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
                                        w.type == WorkItem::Action;
                               }),
                queue.end());
  }
  int id = session_id;
  session_id = 0;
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
  for (auto &d : devices) {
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
  {
    std::lock_guard<std::mutex> g(lock);
    if (shell.seq == seq) {
      shell.busy = false;
      shell.done = true;
      if (ok) {
        shell.out = std::move(res.stdout_text);
        shell.err = std::move(res.stderr_text);
        shell.exit_code = res.exit_code;
        shell.error.clear();
      } else {
        shell.error = err;
      }
    }
  }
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
          if (r.exit_code != 0 && first_nonzero_exit == 0)
            first_nonzero_exit = r.exit_code;
          if (!r.stderr_text.empty())
            stderr_all += r.stderr_text;
        }
        if (ok) {
          exit_code = first_nonzero_exit;
          std::string se = adb::trim(stderr_all);
          if (!se.empty())
            err = se;
          else if (exit_code != 0)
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
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_code != 0)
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
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_code != 0)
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
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_code != 0)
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
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_code != 0)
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
        std::string se = adb::trim(r.stderr_text);
        if (!se.empty())
          err = se;
        else if (exit_code != 0)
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
  failed = !ok || exit_code != 0 || !err.empty();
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
      action.truncated = result.truncated;
    }
  }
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
      continue;
    }
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}
