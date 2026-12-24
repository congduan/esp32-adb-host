#pragma once
#include "esp_err.h"
#include "esp_lcd_panel_io.h"
#include <cstdint>
struct board_display_t {
  esp_lcd_panel_io_handle_t io = nullptr;
  int width = 480, height = 480;
};
esp_err_t board_init(board_display_t *);
bool board_touch_read(uint16_t &, uint16_t &);
esp_err_t board_draw(board_display_t *, int, int, int, int, const void *);
