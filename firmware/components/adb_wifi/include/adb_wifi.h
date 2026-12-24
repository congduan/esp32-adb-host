#pragma once
#include "adb_transport.h"
#include <cstdint>
#include <string>
#include <vector>
struct WifiClient {
  uint8_t mac[6] = {};
  std::string ip;
};
void wifi_start();
// Returns clients currently associated to the SoftAP with a DHCP lease.
std::vector<WifiClient> wifi_scan_clients();
class TcpTransport : public adb::ITransport {
  std::string host;
  uint16_t port;
  int connect_timeout_ms;
  int fd = -1;
  int io(void *, size_t, int, bool);

public:
  TcpTransport(std::string h, uint16_t p, int timeout_ms = 5000)
      : host(std::move(h)), port(p), connect_timeout_ms(timeout_ms) {}
  ~TcpTransport() { close(); }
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
