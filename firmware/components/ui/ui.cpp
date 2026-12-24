#include "ui.h"
#include "app_state.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
static DeviceManager *manager;
static lv_obj_t *status_label = nullptr;
static int selected_device = -1;
static board_display_t *panel;
static SemaphoreHandle_t done;
static lv_font_t body_font, title_font, subtitle_font;
static bool color_done(esp_lcd_panel_io_handle_t,
                       esp_lcd_panel_io_event_data_t *, void *) {
  BaseType_t w = pdFALSE;
  xSemaphoreGiveFromISR(done, &w);
  return w == pdTRUE;
}
static void flush(lv_display_t *d, const lv_area_t *a, uint8_t *p) {
  lv_draw_sw_rgb565_swap(p, lv_area_get_size(a));
  if (board_draw(panel, a->x1, a->y1, a->x2, a->y2, p) == ESP_OK)
    xSemaphoreTake(done, portMAX_DELAY);
  lv_display_flush_ready(d);
}
static void touch(lv_indev_t *, lv_indev_data_t *d) {
  uint16_t x, y;
  bool down = board_touch_read(x, y);
  d->state = down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
  if (down) {
    d->point.x = x;
    d->point.y = y;
  }
}
static lv_obj_t *screen() {
  auto *s = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(s, lv_color_black(), 0);
  lv_obj_set_style_text_color(s, lv_color_white(), 0);
  lv_obj_set_style_text_font(s, &body_font, 0);
  return s;
}
static void label(lv_obj_t *s, const char *t, int y) {
  auto *l = lv_label_create(s);
  lv_label_set_text(l, t);
  lv_obj_set_style_text_font(
      l, y == 75 ? &title_font : (y == 110 ? &subtitle_font : &body_font), 0);
  lv_obj_set_width(l, 280);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
}
static void list();
static void button(lv_obj_t *s, const char *t, int y, lv_event_cb_t cb,
                   void *data = nullptr) {
  auto *b = lv_button_create(s);
  lv_obj_set_size(b, 260, 54);
  lv_obj_align(b, LV_ALIGN_TOP_MID, 0, y);
  lv_obj_set_style_radius(b, 12, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x19345b), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x4c8dff), LV_STATE_PRESSED);
  auto *l = lv_label_create(b);
  lv_label_set_text(l, t);
  lv_obj_center(l);
  lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
}
static void replace(lv_obj_t *s) {
  auto *old = lv_screen_active();
  lv_screen_load(s);
  lv_obj_delete_async(old);
}
static void detail(lv_event_t *e) {
  int i = int(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  manager->connect(i);
  auto d = manager->snapshot()[i];
  auto *s = screen();
  label(s, d.name.c_str(), 110);
  label(s, (d.transport + " · " + d.endpoint).c_str(), 150);
  selected_device = i;
  status_label = lv_label_create(s);
  lv_label_set_text(status_label, "连接中 (mock)");
  lv_obj_align(status_label, LV_ALIGN_TOP_MID, 0, 185);
  button(s, "Shell (占位)", 225, [](lv_event_t *) {});
  button(s, "返回", 290, [](lv_event_t *) { list(); });
  replace(s);
}
static void list() {
  status_label = nullptr;
  selected_device = -1;
  auto *s = screen();
  label(s, "ADB 设备", 75);
  auto devices = manager->snapshot();
  int y = 115;
  for (size_t i = 0; i < devices.size(); i++) {
    auto &d = devices[i];
    std::string text = d.name + " · " + d.transport + "\n" + d.endpoint;
    button(s, text.c_str(), y, detail, reinterpret_cast<void *>(i));
    y += 62;
  }
  if (devices.empty())
    label(s, "没有设备", 180);
  button(s, "刷新", 305, [](lv_event_t *) {
    manager->scan();
    list();
  });
  replace(s);
}
static void task(void *) {
  lv_init();
  body_font = lv_font_montserrat_16;
  body_font.fallback = &lv_font_simsun_16_cjk;
  title_font = lv_font_montserrat_26;
  title_font.fallback = &lv_font_simsun_16_cjk;
  subtitle_font = lv_font_montserrat_20;
  subtitle_font.fallback = &lv_font_simsun_16_cjk;
  lv_tick_set_cb([]() -> uint32_t { return esp_timer_get_time() / 1000; });
  auto *d = lv_display_create(480, 480);
  lv_display_set_color_format(d, LV_COLOR_FORMAT_RGB565);
  auto *buf =
      heap_caps_malloc(480 * 20 * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
  if (!buf) {
    vTaskDelete(nullptr);
    return;
  }
  lv_display_set_buffers(d, buf, nullptr, 480 * 20 * 2,
                         LV_DISPLAY_RENDER_MODE_PARTIAL);
  lv_display_set_flush_cb(d, flush);
  auto *in = lv_indev_create();
  lv_indev_set_type(in, LV_INDEV_TYPE_POINTER);
  lv_indev_set_read_cb(in, touch);
  list();
  for (;;) {
    if (status_label && selected_device >= 0) {
      auto snapshot = manager->snapshot();
      auto state = snapshot[selected_device].state;
      lv_label_set_text(status_label,
                        state == DeviceState::connected ? "已连接 (mock)"
                        : state == DeviceState::error   ? "连接失败 (mock)"
                                                        : "连接中 (mock)");
    }
    lv_timer_handler();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
void ui_start(board_display_t *d, void *m) {
  panel = d;
  manager = static_cast<DeviceManager *>(m);
  done = xSemaphoreCreateBinary();
  esp_lcd_panel_io_callbacks_t cb = {};
  cb.on_color_trans_done = color_done;
  esp_lcd_panel_io_register_event_callbacks(d->io, &cb, nullptr);
  xTaskCreate(task, "ui", 8192, nullptr, 3, nullptr);
}
