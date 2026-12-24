#include "adb_usb.h"
#include "adb_wifi.h"
#include "app_state.h"
#include "board.h"
#include "console.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "ui.h"
extern "C" void app_main() {
  esp_err_t rc = nvs_flash_init();
  if (rc == ESP_ERR_NVS_NO_FREE_PAGES || rc == ESP_ERR_NVS_NEW_VERSION_FOUND) {
    nvs_flash_erase();
    rc = nvs_flash_init();
  }
  ESP_LOGI("app", "NVS: %s", esp_err_to_name(rc));
  static DeviceManager manager;
  console_start(manager);
  wifi_start();
  usb_start();
  static board_display_t display;
  rc = board_init(&display);
  if (rc == ESP_OK)
    ui_start(&display, &manager);
  else
    ESP_LOGE("app", "Display unavailable: %s; console continues",
             esp_err_to_name(rc));
}
