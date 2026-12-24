#pragma once
void usb_start();

#include "adb_transport.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "usb/usb_host.h"
#include <vector>
// Caller owns the claimed device and runs its client event task until close().
// This blocking transport is single-threaded; do not call from USB callbacks.
class UsbAdbTransport : public adb::ITransport {
  usb_device_handle_t device;
  uint8_t in, out;
  uint16_t packet_size;
  usb_transfer_t *transfer = nullptr;
  SemaphoreHandle_t done = nullptr;
  bool connected = false, pending = false;
  std::vector<uint8_t> buffered;
  int io(uint8_t *, size_t, int, bool);

public:
  UsbAdbTransport(usb_device_handle_t d, uint8_t i, uint8_t o, uint16_t mps)
      : device(d), in(i), out(o), packet_size(mps) {}
  ~UsbAdbTransport() { close(); }
  bool open() override;
  void close() override;
  bool is_connected() const override { return connected; }
  int read(uint8_t *b, size_t n, int ms) override {
    return io(b, n, ms, false);
  }
  int write(const uint8_t *b, size_t n, int ms) override {
    return io(const_cast<uint8_t *>(b), n, ms, true);
  }
};
