#include "board.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_lcd_io_spi.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
static i2c_master_dev_handle_t touch;
static int cmd(int reg, int op = 2) { return (op << 24) | (reg << 8); }
#define TRY(x)                                                                 \
  do {                                                                         \
    esp_err_t err = (x);                                                       \
    if (err != ESP_OK)                                                         \
      return err;                                                              \
  } while (0)
esp_err_t board_init(board_display_t *d) {
  i2c_master_bus_config_t bc = {};
  bc.i2c_port = I2C_NUM_0;
  bc.sda_io_num = GPIO_NUM_15;
  bc.scl_io_num = GPIO_NUM_14;
  bc.clk_source = I2C_CLK_SRC_DEFAULT;
  bc.glitch_ignore_cnt = 7;
  bc.flags.enable_internal_pullup = true;
  i2c_master_bus_handle_t bus;
  TRY(i2c_new_master_bus(&bc, &bus));
  i2c_device_config_t dc = {};
  dc.dev_addr_length = I2C_ADDR_BIT_LEN_7;
  dc.scl_speed_hz = 400000;
  dc.device_address = 0x5a;
  TRY(i2c_master_bus_add_device(bus, &dc, &touch));
  dc.device_address = 0x34;
  i2c_master_dev_handle_t pmic;
  if (i2c_master_bus_add_device(bus, &dc, &pmic) == ESP_OK) {
    uint8_t reg = 0x90, v;
    if (i2c_master_transmit_receive(pmic, &reg, 1, &v, 1, 100) == ESP_OK) {
      uint8_t b[] = {reg, uint8_t(v | 0x34)};
      i2c_master_transmit(pmic, b, 2, 100);
    }
  }
  for (auto pin : {GPIO_NUM_39, GPIO_NUM_40}) {
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
  }
  vTaskDelay(pdMS_TO_TICKS(10));
  gpio_set_level(GPIO_NUM_39, 1);
  gpio_set_level(GPIO_NUM_40, 1);
  vTaskDelay(pdMS_TO_TICKS(150));
  spi_bus_config_t spi = {};
  spi.sclk_io_num = 38;
  spi.data0_io_num = 4;
  spi.data1_io_num = 5;
  spi.data2_io_num = 6;
  spi.data3_io_num = 7;
  spi.max_transfer_sz = 480 * 20 * 2;
  TRY(spi_bus_initialize(SPI2_HOST, &spi, SPI_DMA_CH_AUTO));
  esp_lcd_panel_io_spi_config_t io = {};
  io.cs_gpio_num = 12;
  io.dc_gpio_num = -1;
  io.spi_mode = 0;
  io.pclk_hz = 40000000;
  io.trans_queue_depth = 1;
  io.lcd_cmd_bits = 32;
  io.lcd_param_bits = 8;
  io.flags.quad_mode = true;
  TRY(esp_lcd_new_panel_io_spi(SPI2_HOST, &io, &d->io));
  TRY(esp_lcd_panel_io_tx_param(d->io, cmd(0x11), nullptr, 0));
  vTaskDelay(pdMS_TO_TICKS(600));
  const uint8_t init[][2] = {{0xfe, 0x20}, {0x19, 0x10}, {0x1c, 0xa0},
                             {0xfe, 0},    {0xc4, 0x80}, {0x3a, 0x55},
                             {0x35, 0},    {0x53, 0x20}, {0x51, 0xff},
                             {0x63, 0xff}, {0x36, 0xa0}};
  for (auto &r : init)
    TRY(esp_lcd_panel_io_tx_param(d->io, cmd(r[0]), &r[1], 1));
  TRY(esp_lcd_panel_io_tx_param(d->io, cmd(0x29), nullptr, 0));
  vTaskDelay(pdMS_TO_TICKS(600));
  return ESP_OK;
}
bool board_touch_read(uint16_t &x, uint16_t &y) {
  if (!touch)
    return false;
  uint8_t reg[] = {0xd0, 0}, b[10];
  if (i2c_master_transmit_receive(touch, reg, 2, b, 10, 20) != ESP_OK)
    return false;
  uint8_t ack[] = {0xd0, 0, 0xab};
  i2c_master_transmit(touch, ack, 3, 20);
  if (b[6] != 0xab || !(b[5] & 0x7f) || (b[0] & 15) != 6)
    return false;
  int tx = (b[1] << 4) | (b[3] >> 4), ty = (b[2] << 4) | (b[3] & 15);
  x = std::clamp(480 - ty, 0, 479);
  y = std::clamp(tx, 0, 479);
  return true;
}
esp_err_t board_draw(board_display_t *d, int x, int y, int x2, int y2,
                     const void *p) {
  uint8_t col[] = {uint8_t(x >> 8), uint8_t(x), uint8_t(x2 >> 8), uint8_t(x2)},
          row[] = {uint8_t(y >> 8), uint8_t(y), uint8_t(y2 >> 8), uint8_t(y2)};
  TRY(esp_lcd_panel_io_tx_param(d->io, cmd(0x2a), col, 4));
  TRY(esp_lcd_panel_io_tx_param(d->io, cmd(0x2b), row, 4));
  return esp_lcd_panel_io_tx_color(d->io, cmd(0x2c, 0x32), p,
                                   (x2 - x + 1) * (y2 - y + 1) * 2);
}
