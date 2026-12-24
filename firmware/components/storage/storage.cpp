#include "storage.h"
#include "driver/gpio.h"
#include "driver/sdspi_host.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <sys/stat.h>

static const char *TAG = "storage";
static constexpr const char *kMountPoint = "/sdcard";
static constexpr int kTfMosi = 1;
static constexpr int kTfMiso = 3;
static constexpr int kTfClk = 2;
static constexpr int kTfCs = 41;

static std::atomic<StorageState> g_state{StorageState::NotStarted};
static std::atomic<bool> g_started{false};
static sdmmc_card_t *g_card = nullptr;
static char g_error[128] = {0};

static void set_error(const char *prefix, esp_err_t err) {
  const char *name = esp_err_to_name(err);
  snprintf(g_error, sizeof(g_error), "%s (%s)", prefix,
           name ? name : "unknown");
}

static void mount_task(void *) {
  g_state.store(StorageState::Mounting, std::memory_order_release);
  spi_bus_config_t bus = {};
  bus.mosi_io_num = kTfMosi;
  bus.miso_io_num = kTfMiso;
  bus.sclk_io_num = kTfClk;
  bus.quadwp_io_num = -1;
  bus.quadhd_io_num = -1;
  bus.max_transfer_sz = 4096;
  esp_err_t err = spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_CH_AUTO);
  if (err != ESP_OK) {
    set_error("SPI3 初始化失败", err);
    ESP_LOGW(TAG, "TF SPI3 init failed: %s", esp_err_to_name(err));
    g_state.store(StorageState::Error, std::memory_order_release);
    vTaskDelete(nullptr);
    return;
  }
  sdmmc_host_t host = SDSPI_HOST_DEFAULT();
  host.slot = SPI3_HOST;
  sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
  slot.host_id = SPI3_HOST;
  slot.gpio_cs = (gpio_num_t)kTfCs;
  esp_vfs_fat_mount_config_t mount = {};
  mount.format_if_mount_failed = false;
  mount.max_files = 4;
  mount.allocation_unit_size = 0;
  sdmmc_card_t *card = nullptr;
  err = esp_vfs_fat_sdspi_mount(kMountPoint, &host, &slot, &mount, &card);
  if (err != ESP_OK) {
    set_error("挂载失败", err);
    ESP_LOGW(TAG, "TF mount failed: %s", esp_err_to_name(err));
    spi_bus_free(SPI3_HOST);
    g_state.store(StorageState::Error, std::memory_order_release);
    vTaskDelete(nullptr);
    return;
  }
  g_card = card;
  g_error[0] = '\0';
  ESP_LOGI(TAG, "TF card mounted at %s", kMountPoint);
  g_state.store(StorageState::Mounted, std::memory_order_release);
  vTaskDelete(nullptr);
}

void storage_start() {
  if (g_started.exchange(true))
    return;
  if (xTaskCreate(mount_task, "storage", 4096, nullptr, 1, nullptr) != pdPASS) {
    g_started.store(false);
    snprintf(g_error, sizeof(g_error), "无法启动 TF 任务");
    g_state.store(StorageState::Error, std::memory_order_release);
  }
}

bool storage_mounted() {
  return g_state.load(std::memory_order_acquire) == StorageState::Mounted;
}

StorageState storage_state() {
  return g_state.load(std::memory_order_acquire);
}

const char *storage_status_text() {
  switch (storage_state()) {
  case StorageState::NotStarted:
    return "未初始化";
  case StorageState::Mounting:
    return "挂载中...";
  case StorageState::Mounted:
    return "已挂载";
  case StorageState::Error:
    return "未检测到 TF 卡";
  }
  return "未知";
}

const char *storage_error() {
  return storage_state() == StorageState::Error ? g_error : "";
}

std::vector<StorageFile> storage_list(const char *dir, int max_entries) {
  std::vector<StorageFile> out;
  if (!storage_mounted() || !dir || max_entries <= 0)
    return out;
  DIR *d = opendir(dir);
  if (!d)
    return out;
  while (struct dirent *e = readdir(d)) {
    if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0)
      continue;
    if (e->d_name[0] == '.')
      continue;
    std::string path = std::string(dir) + "/" + e->d_name;
    struct stat st;
    if (stat(path.c_str(), &st) != 0 || !S_ISREG(st.st_mode))
      continue;
    StorageFile f;
    f.name = e->d_name;
    f.size = st.st_size > 0 ? uint32_t(st.st_size) : 0;
    out.push_back(std::move(f));
    if (int(out.size()) >= max_entries)
      break;
  }
  closedir(d);
  std::sort(out.begin(), out.end(),
            [](const StorageFile &a, const StorageFile &b) {
              return a.name < b.name;
            });
  return out;
}

uint64_t storage_free_bytes() {
  if (!storage_mounted())
    return 0;
  uint64_t total = 0, free_bytes = 0;
  if (esp_vfs_fat_info(kMountPoint, &total, &free_bytes) != ESP_OK)
    return 0;
  return free_bytes;
}
