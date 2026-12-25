#include "adb_usb.h"
#include "adb_wifi.h"
#include "app_log.h"
#include "app_settings.h"
#include "app_state.h"
#include "board.h"
#include "console.h"
#include "esp_log.h"
#include "key_store.h"
#include "pairing_manager.h"
#include "nvs_flash.h"
#include "storage.h"
#include "ui.h"
static void usb_changed(void *ctx, bool attached) {
  auto *m = static_cast<DeviceManager *>(ctx);
  if (attached)
    m->usb_attached();
  else
    m->usb_detached();
}
extern "C" void app_main() {
  // Install the vprintf hook early so startup logs are visible in the UI.
  app_log_start();
  esp_err_t rc = nvs_flash_init();
  if (rc == ESP_ERR_NVS_NO_FREE_PAGES || rc == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    rc = nvs_flash_init();
  }
  ESP_LOGI("app", "NVS: %s", esp_err_to_name(rc));
  storage_start();
  static KeyStore keys;
  keys.start();
  static DeviceManager manager;
  manager.start(&keys);
  static PairingManager pairing;
  pairing.start(&manager, &keys);
  console_start(manager, pairing);
  app_settings.load();
  wifi_set_boot_ap_config(app_settings.ap_ssid(), app_settings.ap_password());
  wifi_start();
  usb_start(usb_changed, &manager);
  static board_display_t display;
  rc = board_init(&display);
  if (rc == ESP_OK)
    ui_start(&display, &manager, &pairing);
  else
    ESP_LOGE("app", "Display unavailable: %s; console continues",
             esp_err_to_name(rc));
}
