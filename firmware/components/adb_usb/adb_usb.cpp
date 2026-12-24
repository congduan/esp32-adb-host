#include "adb_usb.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/usb_host.h"
static usb_host_client_handle_t client;
static usb_device_handle_t device;
static int claimed = -1;
static void event(const usb_host_client_event_msg_t *m, void *) {
  if (m->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
    if (device) {
      if (claimed >= 0)
        usb_host_interface_release(client, device, claimed);
      usb_host_device_close(client, device);
      device = nullptr;
      claimed = -1;
    }
    ESP_LOGI("usb", "device removed");
    return;
  }
  if (m->event != USB_HOST_CLIENT_EVENT_NEW_DEV || device)
    return;
  if (usb_host_device_open(client, m->new_dev.address, &device) != ESP_OK)
    return;
  const usb_config_desc_t *cfg;
  if (usb_host_get_active_config_descriptor(device, &cfg) != ESP_OK)
    return;
  auto *p = reinterpret_cast<const uint8_t *>(cfg);
  int iface = -1, alt = 0;
  uint8_t in = 0, out = 0;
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
      if (p[off + 2] & 0x80)
        in = p[off + 2];
      else
        out = p[off + 2];
    }
    off += len;
  }
  if (iface >= 0 && in && out &&
      usb_host_interface_claim(client, device, iface, alt) == ESP_OK) {
    claimed = iface;
    ESP_LOGI("usb",
             "ADB interface=%d bulk IN=0x%02x OUT=0x%02x (enumeration only)",
             iface, in, out);
  } else {
    ESP_LOGW("usb", "No claimable ADB interface");
    usb_host_device_close(client, device);
    device = nullptr;
  }
}
static void daemon(void *) {
  for (;;) {
    uint32_t flags;
    usb_host_lib_handle_events(portMAX_DELAY, &flags);
    if (flags & USB_HOST_LIB_EVENT_FLAGS_ALL_FREE)
      ESP_LOGI("usb", "all devices freed");
  }
}
static void worker(void *) {
  for (;;)
    usb_host_client_handle_events(client, portMAX_DELAY);
}
void usb_start() {
  usb_host_config_t cfg = {};
  cfg.intr_flags = ESP_INTR_FLAG_LEVEL1;
  auto rc = usb_host_install(&cfg);
  if (rc != ESP_OK) {
    ESP_LOGW("usb", "Host unavailable: %s; continuing", esp_err_to_name(rc));
    return;
  }
  usb_host_client_config_t cc = {};
  cc.max_num_event_msg = 5;
  cc.async.client_event_callback = event;
  rc = usb_host_client_register(&cc, &client);
  if (rc != ESP_OK) {
    ESP_LOGW("usb", "Client unavailable: %s", esp_err_to_name(rc));
    usb_host_uninstall();
    return;
  }
  xTaskCreate(daemon, "usb-daemon", 4096, nullptr, 4, nullptr);
  xTaskCreate(worker, "usb-client", 4096, nullptr, 4, nullptr);
}

#include <algorithm>
#include <cstring>
bool UsbAdbTransport::open() {
  if (connected)
    return true;
  if (!device || !packet_size || packet_size > 512)
    return false;
  done = xSemaphoreCreateBinary();
  if (!done)
    return false;
  if (usb_host_transfer_alloc(4096, 0, &transfer) != ESP_OK) {
    vSemaphoreDelete(done);
    done = nullptr;
    return false;
  }
  transfer->device_handle = device;
  transfer->context = this;
  transfer->callback = [](usb_transfer_t *t) {
    auto *self = static_cast<UsbAdbTransport *>(t->context);
    xSemaphoreGive(self->done);
  };
  connected = true;
  return true;
}
void UsbAdbTransport::close() {
  connected = false;
  buffered.clear();
  if (pending) {
    usb_host_endpoint_halt(device, transfer->bEndpointAddress);
    usb_host_endpoint_flush(device, transfer->bEndpointAddress);
    xSemaphoreTake(done, portMAX_DELAY);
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
}
int UsbAdbTransport::io(uint8_t *b, size_t n, int ms, bool wr) {
  if (!connected || pending || ms <= 0)
    return -1;
  if (!n)
    return 0;
  if (!wr && !buffered.empty()) {
    size_t count = std::min(n, buffered.size());
    memcpy(b, buffered.data(), count);
    buffered.erase(buffered.begin(), buffered.begin() + count);
    return count;
  }
  n = std::min(n, size_t(4096));
  transfer->bEndpointAddress = wr ? out : in;
  transfer->flags = wr ? USB_TRANSFER_FLAG_ZERO_PACK : 0;
  transfer->num_bytes =
      wr ? n : ((n + packet_size - 1) / packet_size) * packet_size;
  if (wr)
    memcpy(transfer->data_buffer, b, n);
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
  size_t count = std::min(n, size_t(transfer->actual_num_bytes));
  if (!wr) {
    memcpy(b, transfer->data_buffer, count);
    buffered.assign(transfer->data_buffer + count,
                    transfer->data_buffer + transfer->actual_num_bytes);
  }
  return count;
}
