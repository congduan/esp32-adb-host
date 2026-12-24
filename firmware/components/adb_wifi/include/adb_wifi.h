#pragma once
#include "adb_transport.h"
#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
struct WifiClient {
  uint8_t mac[6] = {};
  std::string ip;
};
struct MdnsService {
  std::string instance;
  std::string hostname;
  std::string ip;
  uint16_t port = 0;
};
void wifi_start();
// Sets the credentials used by wifi_start(); falls back to CONFIG_ADB_AP_*
// when not called or when given invalid values.
void wifi_set_boot_ap_config(const std::string &ssid,
                             const std::string &password);
// Applies new SoftAP credentials at runtime without stopping WiFi (so mDNS
// stays up). Validates first; on failure the running AP configuration is
// unchanged and false is returned.
bool wifi_apply_ap_config(const std::string &ssid,
                          const std::string &password);
// Queries a PTR service (e.g. "_adb-tls-pairing", "_tcp") via mDNS.
std::vector<MdnsService> wifi_mdns_query(const std::string &service,
                                         const std::string &proto,
                                         uint32_t timeout_ms = 500,
                                         size_t max_results = 8);
bool wifi_mdns_ready();
// Returns clients currently associated to the SoftAP with a DHCP lease.
std::vector<WifiClient> wifi_scan_clients();
class TcpTransport : public adb::ITransport {
  std::string host;
  uint16_t port;
  int connect_timeout_ms;
  int fd = -1;
  const std::atomic<bool> *cancel = nullptr;
  int io(void *, size_t, int, bool);

public:
  TcpTransport(std::string h, uint16_t p, int timeout_ms = 5000)
      : host(std::move(h)), port(p), connect_timeout_ms(timeout_ms) {}
  ~TcpTransport() { close(); }
  void set_cancel_flag(const std::atomic<bool> *flag) { cancel = flag; }
  bool open() override;
  void close() override;
  int read(uint8_t *b, size_t n, int ms) override {
    return io(b, n, ms, false);
  }
  int write(const uint8_t *b, size_t n, int ms) override {
    return io(const_cast<uint8_t *>(b), n, ms, true);
  }
  bool is_connected() const override { return fd >= 0; }
};
