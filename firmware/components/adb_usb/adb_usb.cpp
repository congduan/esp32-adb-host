#include "adb_usb.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <vector>
static const char *TAG = "usb";
static usb_host_client_handle_t client = nullptr;
static UsbChangeCallback change_cb = nullptr;
static void *change_ctx = nullptr;

struct UsbContext {
  usb_host_client_handle_t client = nullptr;
  usb_device_handle_t dev = nullptr;
  uint8_t in = 0, out = 0;
  uint16_t mps = 64;
  int iface = -1, alt = 0;
  bool claimed = false;
  std::atomic<bool> gone{false};
  std::atomic<bool> in_use{false};
  std::atomic<bool> closed{false};
};
static std::mutex usb_lock;
static std::shared_ptr<UsbContext> active;

static void notify(bool attached) {
  UsbChangeCallback cb;
  void *ctx;
  {
    std::lock_guard<std::mutex> g(usb_lock);
    cb = change_cb;
    ctx = change_ctx;
  }
  if (cb)
    cb(ctx, attached);
}
static void release_context(const std::shared_ptr<UsbContext> &ctx) {
  if (!ctx)
    return;
  bool expected = false;
  if (!ctx->closed.compare_exchange_strong(expected, true))
    return;
  usb_device_handle_t dev = nullptr;
  usb_host_client_handle_t cl = nullptr;
  bool claimed = false;
  int iface = 0;
  {
    std::lock_guard<std::mutex> g(usb_lock);
    dev = ctx->dev;
    cl = ctx->client;
    claimed = ctx->claimed;
    iface = ctx->iface;
    ctx->dev = nullptr;
    ctx->claimed = false;
    if (active == ctx)
      active.reset();
  }
  if (dev && cl) {
    if (claimed)
      usb_host_interface_release(cl, dev, iface);
    usb_host_device_close(cl, dev);
  }
}
class UsbAdbTransport : public adb::ITransport {
  std::shared_ptr<UsbContext> ctx;
  usb_transfer_t *transfer = nullptr;
  SemaphoreHandle_t done = nullptr;
  bool connected = false, pending = false, released_use = false;
  std::vector<uint8_t> buffered;
  int io(uint8_t *, size_t, int, bool);

public:
  explicit UsbAdbTransport(std::shared_ptr<UsbContext> c)
      : ctx(std::move(c)) {}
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
static void event(const usb_host_client_event_msg_t *m, void *) {
  if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
    std::shared_ptr<UsbContext> ctx;
    bool should_release = false;
    {
      std::lock_guard<std::mutex> g(usb_lock);
      if (active && active->dev == m->dev_gone.dev_hdl) {
        ctx = active;
        ctx->gone = true;
        should_release = !ctx->in_use;
      }
    }
    ESP_LOGI(TAG, "device removed");
    notify(false);
    if (should_release)
      release_context(ctx);
    return;
  }
  if (m->event != USB_HOST_CLIENT_EVENT_NEW_DEV)
    return;
  {
    std::lock_guard<std::mutex> g(usb_lock);
    if (active)
      return;
  }
  usb_device_handle_t dev = nullptr;
  if (usb_host_device_open(client, m->new_dev.address, &dev) != ESP_OK)
    return;
  const usb_config_desc_t *cfg = nullptr;
  if (usb_host_get_active_config_descriptor(dev, &cfg) != ESP_OK || !cfg) {
    usb_host_device_close(client, dev);
    return;
  }
  auto *p = reinterpret_cast<const uint8_t *>(cfg);
  int iface = -1, alt = 0;
  uint8_t in = 0, out = 0;
  uint16_t mps = 64;
  for (size_t off = cfg->bLength; off + 2 <= cfg->wTotalLength;) {
    uint8_t len = p[off], type = p[off + 1];
    if (len < 2 || off + len > cfg->wTotalLength)
      break;
    if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE && len >= 9) {
      if (in && out)
        break;
      iface = -1;
      in = out = 0;
      if (p[off + 5] == 0xff && p[off + 6] == 0x42 && p[off + 7] == 1) {
        iface = p[off + 2];
        alt = p[off + 3];
      }
    } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && len >= 7 &&
               iface >= 0 && (p[off + 3] & 3) == 2) {
      if (p[off + 2] & 0x80) {
        in = p[off + 2];
        mps = uint16_t(p[off + 4] | (p[off + 5] << 8)) & 0x7ff;
      } else {
        out = p[off + 2];
      }
    }
    off += len;
  }
  if (iface < 0 || !in || !out || !mps ||
      usb_host_interface_claim(client, dev, iface, alt) != ESP_OK) {
    ESP_LOGW(TAG, "No claimable ADB interface");
    usb_host_device_close(client, dev);
    return;
  }
  auto ctx = std::make_shared<UsbContext>();
  ctx->client = client;
  ctx->dev = dev;
  ctx->in = in;
  ctx->out = out;
  ctx->mps = mps;
  ctx->iface = iface;
  ctx->alt = alt;
  ctx->claimed = true;
  {
    std::lock_guard<std::mutex> g(usb_lock);
    if (active) {
      // Another device raced in; undo this claim.
      usb_host_interface_release(client, dev, iface);
      usb_host_device_close(client, dev);
      return;
    }
    active = ctx;
  }
  ESP_LOGI(TAG, "ADB interface=%d bulk IN=0x%02x OUT=0x%02x mps=%u", iface, in,
           out, mps);
  notify(true);
}
static void daemon(void *) {
  for (;;) {
    uint32_t flags;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE)
      ESP_LOGI(TAG, "all devices freed");
  }
}
static void worker(void *) {
  for (;;)
    usb_host_client_handle_events(client, portMAX_DELAY);
}
void usb_start(UsbChangeCallback cb, void *ctx) {
  {
    std::lock_guard<std::mutex> g(usb_lock);
    change_cb = cb;
    change_ctx = ctx;
  }
  usb_host_config_t cfg = {};
  cfg.intr_flags = ESP_INTR_FLAG_LEVEL1;
  auto rc = usb_host_install(&cfg);
  if (rc != ESP_OK) {
    ESP_LOGW(TAG, "Host unavailable: %s; continuing", esp_err_to_name(rc));
    return;
  }
  usb_host_client_config_t cc = {};
  cc.max_num_event_msg = 5;
  cc.async.client_event_callback = event;
  rc = usb_host_client_register(&cc, &client);
  if (rc != ESP_OK) {
    ESP_LOGW(TAG, "Client unavailable: %s", esp_err_to_name(rc));
    usb_host_uninstall();
    return;
  }
  xTaskCreate(daemon, "usb-daemon", 4096, nullptr, 4, nullptr);
  xTaskCreate(worker, "usb-client", 6144, nullptr, 4, nullptr);
}
bool usb_is_attached() {
  std::lock_guard<std::mutex> g(usb_lock);
  return active && active->dev && !active->gone && !active->closed;
}
std::unique_ptr<adb::ITransport> usb_create_transport() {
  std::shared_ptr<UsbContext> ctx;
  {
    std::lock_guard<std::mutex> g(usb_lock);
    if (!active || active->gone || active->closed || active->in_use)
      return nullptr;
    active->in_use = true;
    ctx = active;
  }
  return std::make_unique<UsbAdbTransport>(ctx);
}
bool UsbAdbTransport::open() {
  if (connected)
    return true;
  if (!ctx || ctx->gone || ctx->closed || !ctx->dev)
    return false;
  done = xSemaphoreCreateBinary();
  if (!done)
    return false;
  if (usb_host_transfer_alloc(4096, 0, &transfer) != ESP_OK) {
    vSemaphoreDelete(done);
    done = nullptr;
    return false;
  }
  transfer->device_handle = ctx->dev;
  transfer->context = this;
  transfer->callback = [](usb_transfer_t *t) {
    auto *self = static_cast<UsbAdbTransport *>(t->context);
    if (self->done)
      xSemaphoreGive(self->done);
  };
  connected = true;
  return true;
}
void UsbAdbTransport::close() {
  connected = false;
  buffered.clear();
  if (pending && ctx && ctx->dev && transfer) {
    usb_host_endpoint_halt(ctx->dev, transfer->bEndpointAddress);
    usb_host_endpoint_flush(ctx->dev, transfer->bEndpointAddress);
    if (done)
      xSemaphoreTake(done, pdMS_TO_TICKS(1000));
    pending = false;
  }
  if (transfer) {
    usb_host_transfer_free(transfer);
    transfer = nullptr;
  }
  if (done) {
    vSemaphoreDelete(done);
    done = nullptr;
  }
  if (ctx && !released_use) {
    released_use = true;
    bool was_in_use = ctx->in_use.exchange(false);
    if (was_in_use && ctx->gone)
      release_context(ctx);
  }
}
int UsbAdbTransport::io(uint8_t *b, size_t n, int ms, bool wr) {
  if (!connected || pending || ms <= 0 || !ctx || !ctx->dev || ctx->gone ||
      ctx->closed)
    return -1;
  if (!n)
    return 0;
  if (!wr && !buffered.empty()) {
    size_t count = std::min(n, buffered.size());
    memcpy(b, buffered.data(), count);
    buffered.erase(buffered.begin(), buffered.begin() + count);
    return count;
  }
  size_t chunk = std::min(n, size_t(4096));
  transfer->bEndpointAddress = wr ? ctx->out : ctx->in;
  transfer->flags = wr ? USB_TRANSFER_FLAG_ZERO_PACK : 0;
  if (wr) {
    transfer->num_bytes = chunk;
    memcpy(transfer->data_buffer, b, chunk);
  } else {
    size_t rounded = ((chunk + ctx->mps - 1) / ctx->mps) * ctx->mps;
    transfer->num_bytes = std::min(rounded, size_t(4096));
  }
  if (usb_host_transfer_submit(transfer) != ESP_OK)
    return -1;
  pending = true;
  if (xSemaphoreTake(done, pdMS_TO_TICKS(ms)) != pdTRUE) {
    connected = false;
    return 0;
  }
  pending = false;
  if (transfer->status != USB_TRANSFER_STATUS_COMPLETED) {
    connected = false;
    return -1;
  }
  size_t count = std::min(chunk, size_t(transfer->actual_num_bytes));
  if (!wr) {
    memcpy(b, transfer->data_buffer, count);
    if (transfer->actual_num_bytes > count)
      buffered.assign(transfer->data_buffer + count,
                      transfer->data_buffer + transfer->actual_num_bytes);
  }
  return int(count);
}
