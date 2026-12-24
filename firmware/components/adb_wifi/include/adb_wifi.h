#pragma once
#include "adb_transport.h"
#include <string>
void wifi_start();
class TcpTransport : public adb::ITransport {
  std::string host;
  uint16_t port;
  int fd = -1;
  int io(void *, size_t, int, bool);

public:
  TcpTransport(std::string h, uint16_t p) : host(h), port(p) {}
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
