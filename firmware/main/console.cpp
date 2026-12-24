#include "console.h"
#include "pairing_manager.h"
#include "storage.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <cstdio>
#include <sstream>
static const char *state_name(DeviceState s) {
  switch (s) {
  case DeviceState::discovered:
    return "discovered";
  case DeviceState::connecting:
    return "connecting";
  case DeviceState::authenticating:
    return "authenticating";
  case DeviceState::connected:
    return "connected";
  case DeviceState::error:
    return "error";
  case DeviceState::disconnected:
    return "disconnected";
  }
  return "?";
}
static bool any_active(DeviceManager &m) {
  for (auto &d : m.snapshot())
    if (d.state == DeviceState::connecting ||
        d.state == DeviceState::authenticating ||
        d.state == DeviceState::connected)
      return true;
  return false;
}
struct ConsoleCtx {
  DeviceManager *m;
  PairingManager *p;
};
static const char *pair_state_name(PairingState s) {
  switch (s) {
  case PairingState::Idle:
    return "idle";
  case PairingState::WaitingScan:
    return "waiting_scan";
  case PairingState::FoundService:
    return "found_service";
  case PairingState::Pairing: return "pairing";
  case PairingState::Paired: return "paired";
  case PairingState::Error:
    return "error";
  }
  return "?";
}
static void task(void *arg) {
  auto &ctx = *static_cast<ConsoleCtx *>(arg);
  auto &m = *ctx.m;
  auto &pairing = *ctx.p;
  std::string line;
  for (;;) {
    int c = getchar();
    if (c == EOF) {
      clearerr(stdin);
      vTaskDelay(pdMS_TO_TICKS(20));
      continue;
    }
    if (c == '\r')
      c = '\n';
    if (c != '\n') {
      if (line.size() < 512)
        line += char(c);
      continue;
    }
    if (line.empty())
      continue;
    std::istringstream in(line);
    std::string cmd;
    in >> cmd;
    if (cmd == "help") {
      puts("help | devices | scan | wifi <ip> [port] | connect <n> | "
           "shell <cmd> | action info|packages|get|put|del|stop ... | "
           "pull <remote_name> | push <local_name> [remote_name] | files | "
           "disconnect | pair | paircode <6位> | mdns | pairstatus | "
           "key info | key regen");
    } else if (cmd == "devices" || cmd == "list") {
      auto devices = m.snapshot();
      if (devices.empty())
        puts("no devices");
      int i = 1;
      for (auto &d : devices)
        printf("%d [%s] %s %s state=%s%s%s%s\n", i++, d.transport.c_str(),
               d.name.c_str(), d.endpoint.c_str(), state_name(d.state),
               d.lost ? " lost" : "", d.reason.empty() ? "" : " reason=",
               d.reason.c_str());
    } else if (cmd == "scan") {
      m.scan();
      printf("scan complete: %u device(s)\n",
             unsigned(m.snapshot().size()));
    } else if (cmd == "wifi") {
      std::string ip;
      int port = 5555;
      in >> ip;
      if (!(in >> port))
        port = 5555;
      if (ip.empty() || port < 1 || port > 65535)
        puts("usage: wifi <ip> [port]");
      else if (m.add_wifi(ip, uint16_t(port)))
        printf("wifi device %s:%d ready\n", ip.c_str(), port);
      else
        puts("wifi add rejected (invalid/active)");
    } else if (cmd == "connect") {
      int n = 0;
      if (!(in >> n)) {
        puts("usage: connect <n>");
      } else {
        auto devices = m.snapshot();
        if (n < 1 || size_t(n) > devices.size())
          puts("invalid index");
        else if (m.connect(devices[n - 1].id))
          printf("connecting %s %s ...\n", devices[n - 1].name.c_str(),
                 devices[n - 1].endpoint.c_str());
        else
          puts("connect rejected (busy/lost/active)");
      }
    } else if (cmd == "shell") {
      std::string rest;
      std::getline(in, rest);
      size_t a = rest.find_first_not_of(' ');
      rest = a == std::string::npos ? "" : rest.substr(a);
      if (rest.empty()) {
        puts("usage: shell <cmd>");
      } else {
        uint32_t seq = 0;
        if (!m.submit_shell(rest, &seq)) {
          puts("shell rejected (not connected or busy)");
        } else {
          ShellView v;
          if (!m.wait_shell(seq, v, 20000))
            puts("shell timeout");
          if (!v.error.empty()) {
            printf("error: %s\n", v.error.c_str());
          } else {
            if (!v.out.empty())
              fputs(v.out.c_str(), stdout);
            if (!v.err.empty())
              printf("stderr: %s\n", v.err.c_str());
            if (v.exit_known)
              printf("exit=%d\n", v.exit_code);
            else
              puts("exit unknown (device does not support shell_v2)");
          }
        }
      }
    } else if (cmd == "action") {
      std::string sub;
      in >> sub;
      ActionRequest req;
      bool usage = false;
      if (sub == "info") {
        req.kind = ActionKind::DeviceInfo;
      } else if (sub == "packages") {
        req.kind = ActionKind::Packages;
      } else if (sub == "get") {
        req.kind = ActionKind::SettingsGet;
        if (!(in >> req.ns >> req.key))
          usage = true;
      } else if (sub == "put") {
        req.kind = ActionKind::SettingsPut;
        if (!(in >> req.ns >> req.key >> req.value))
          usage = true;
      } else if (sub == "del") {
        req.kind = ActionKind::SettingsDelete;
        if (!(in >> req.ns >> req.key))
          usage = true;
      } else if (sub == "stop") {
        req.kind = ActionKind::ForceStop;
        if (!(in >> req.package))
          usage = true;
      } else {
        usage = true;
      }
      if (!usage) {
        std::string extra;
        if (in >> extra)
          usage = true;
      }
      if (usage) {
        puts("usage: action info | packages | get <ns> <key> | "
             "put <ns> <key> <value> | del <ns> <key> | stop <pkg>");
      } else {
        uint32_t seq = 0;
        if (!m.submit_action(req, &seq)) {
          puts("action rejected (invalid args, not connected or busy)");
        } else {
          ActionView v;
          // DeviceInfo has an internal 15s overall deadline; 20s covers it.
          if (!m.wait_action(seq, v, 20000))
            puts("action timeout");
          if (v.kind == ActionKind::DeviceInfo) {
            for (auto &p : v.pairs)
              printf("%s=%s\n", p.first.c_str(), p.second.c_str());
          } else if (v.kind == ActionKind::Packages) {
            for (auto &pkg : v.items)
              printf("%s\n", pkg.c_str());
            printf("count=%u truncated=%d\n", unsigned(v.items.size()),
                   v.truncated ? 1 : 0);
          } else if (!v.text.empty()) {
            printf("value=%s\n", v.text.c_str());
          }
          if (!v.error.empty())
            printf("error: %s\n", v.error.c_str());
          else if (v.exit_known)
            printf("exit=%d\n", v.exit_code);
          else
            puts("exit unknown (device does not support shell_v2)");
        }
      }
    } else if (cmd == "pull") {
      std::string name, extra;
      in >> name;
      if (name.empty() || (in >> extra)) {
        puts("usage: pull <remote_name>");
      } else {
        FileRequest req;
        req.kind = FileKind::Pull;
        req.remote_name = name;
        req.local_name = name;
        uint32_t seq = 0;
        if (!m.submit_file(req, &seq)) {
          puts("pull rejected (invalid name, not connected, no card or busy)");
        } else {
          FileView v;
          if (!m.wait_file(seq, v, 310000))
            puts("pull timeout");
          if (!v.error.empty())
            printf("error: %s\n", v.error.c_str());
          else
            printf("%s bytes=%llu total=%llu\n", v.message.c_str(),
                   (unsigned long long)v.bytes,
                   (unsigned long long)v.bytes_total);
        }
      }
    } else if (cmd == "push") {
      std::string local, remote, extra;
      in >> local;
      if (local.empty()) {
        puts("usage: push <local_name> [remote_name]");
      } else if (in >> remote) {
        if (in >> extra) {
          puts("usage: push <local_name> [remote_name]");
          local.clear();
        }
      }
      if (!local.empty()) {
        FileRequest req;
        req.kind = FileKind::Push;
        req.local_name = local;
        req.remote_name = remote.empty() ? local : remote;
        uint32_t seq = 0;
        if (!m.submit_file(req, &seq)) {
          puts("push rejected (invalid name, not connected, no card or busy)");
        } else {
          FileView v;
          if (!m.wait_file(seq, v, 310000))
            puts("push timeout");
          if (!v.error.empty())
            printf("error: %s\n", v.error.c_str());
          else
            printf("%s bytes=%llu total=%llu\n", v.message.c_str(),
                   (unsigned long long)v.bytes,
                   (unsigned long long)v.bytes_total);
        }
      }
    } else if (cmd == "files") {
      if (!storage_mounted()) {
        printf("TF card not mounted: %s %s\n", storage_status_text(),
               storage_error());
      } else {
        auto files = storage_list("/sdcard");
        printf("TF card files: %u (free %llu bytes)\n", unsigned(files.size()),
               (unsigned long long)storage_free_bytes());
        for (auto &f : files)
          printf("  %s %u\n", f.name.c_str(), unsigned(f.size));
      }
    } else if (cmd == "disconnect") {
      m.disconnect();
      for (int i = 0; i < 50 && any_active(m); ++i)
        vTaskDelay(pdMS_TO_TICKS(20));
      puts(any_active(m) ? "disconnect requested" : "disconnected");
    } else if (cmd == "pair") {
      pairing.start_qr();
      auto s = pairing.snapshot();
      printf("QR pairing started\npayload=%s\nS=%s\nP=%s\n",
             s.payload.c_str(), s.session.c_str(), s.password.c_str());
    } else if (cmd == "paircode") {
      std::string code;
      in >> code;
      if (code.empty()) {
        puts("usage: paircode <6位数字>");
      } else {
        pairing.start_code(code);
        auto s = pairing.snapshot();
        if (s.state == PairingState::Error)
          printf("paircode rejected: %s\n", s.error.c_str());
        else
          printf("code pairing started, waiting for adb-* pairing service\n");
      }
    } else if (cmd == "mdns") {
      auto ms = pairing.mdns_snapshot();
      printf("pairing services (_adb-tls-pairing._tcp): %u\n",
             unsigned(ms.pairing.size()));
      for (auto &svc : ms.pairing)
        printf("  %s -> %s:%u host=%s\n", svc.instance.c_str(), svc.ip.c_str(),
               unsigned(svc.port), svc.hostname.c_str());
      printf("connect services (_adb-tls-connect._tcp): %u\n",
             unsigned(ms.connect.size()));
      for (auto &svc : ms.connect)
        printf("  %s -> %s:%u host=%s\n", svc.instance.c_str(), svc.ip.c_str(),
               unsigned(svc.port), svc.hostname.c_str());
    } else if (cmd == "pairstatus") {
      auto s = pairing.snapshot();
      printf("paired=%d guid=%s\n", s.paired, s.device_guid.c_str());
      printf("state=%s mode=%s\n", pair_state_name(s.state),
             s.code_mode ? "code" : "qr");
      if (!s.session.empty())
        printf("S=%s\n", s.session.c_str());
      if (!s.password.empty())
        printf("P=%s\n", s.password.c_str());
      if (!s.payload.empty())
        printf("payload=%s\n", s.payload.c_str());
      if (!s.peer_ip.empty())
        printf("peer=%s:%u instance=%s\n", s.peer_ip.c_str(),
               unsigned(s.peer_port), s.instance.c_str());
      if (!s.error.empty())
        printf("error=%s\n", s.error.c_str());
    } else if (cmd == "key") {
      std::string sub;
      in >> sub;
      if (sub == "info") {
        auto k = m.key_info();
        if (k.ready)
          printf("key ready fingerprint=%s\n", k.fingerprint.c_str());
        else
          puts("key generating...");
      } else if (sub == "regen") {
        m.regen_key();
        puts("key regeneration started (background)");
      } else {
        puts("usage: key info | key regen");
      }
    } else {
      puts("unknown command; type help");
    }
    fflush(stdout);
    line.clear();
  }
}
void console_start(DeviceManager &m, PairingManager &p) {
  static ConsoleCtx ctx{&m, &p};
  xTaskCreate(task, "console", 8192, &ctx, 2, nullptr);
}
