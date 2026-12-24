#pragma once
#include <atomic>
#include <memory>

#include "adb_wifi.h"
class TlsTransport : public adb::ITransport {
  struct Impl;
  std::unique_ptr<Impl> p;

 public:
  TlsTransport(std::string host, uint16_t port, std::string cert, std::string key,
               int connect_ms = 5000, int handshake_ms = 10000, bool defer_tls = false);
  ~TlsTransport();
  bool open() override;
  bool upgrade_tls(int timeout_ms) override;
  void close() override;
  int read(uint8_t*, size_t, int) override;
  int write(const uint8_t*, size_t, int) override;
  bool is_connected() const override;
  void set_cancel_flag(const std::atomic<bool> *flag);
  bool export_keying_material(uint8_t out[64]);
  std::string error() const;
};
