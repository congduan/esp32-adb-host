#include "ui.h"
#include "app_state.h"
#include "pairing_manager.h"
#include "qrcodegen.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
static DeviceManager *manager = nullptr;
static PairingManager *pairing = nullptr;
static board_display_t *panel = nullptr;
static SemaphoreHandle_t done = nullptr;
static lv_font_t body_font, small_font, title_font, subtitle_font, shell_font;

enum class Screen { List, Device, Shell, Pair };
static Screen current_screen = Screen::List;
static int current_id = -1;
static uint64_t rendered_gen = ~0ULL;

static lv_obj_t *dev_name = nullptr;
static lv_obj_t *dev_sub = nullptr;
static lv_obj_t *dev_status = nullptr;
static lv_obj_t *dev_fp = nullptr;
static lv_obj_t *dev_connect_btn = nullptr;
static lv_obj_t *dev_connect_lbl = nullptr;
static lv_obj_t *dev_shell_btn = nullptr;
static lv_obj_t *dev_port_btn = nullptr;
static lv_obj_t *dev_port_lbl = nullptr;

enum class KeypadMode { Port, PairCode };
static lv_obj_t *keypad = nullptr;
static lv_obj_t *keypad_input_lbl = nullptr;
static KeypadMode keypad_mode = KeypadMode::Port;
static int keypad_device_id = -1;
static std::string keypad_input;

static lv_obj_t *pair_qr = nullptr;
static lv_obj_t *pair_pwd = nullptr;
static lv_obj_t *pair_status = nullptr;
static std::string pair_shown_payload;
static uint16_t *qr_buf = nullptr;
static uint8_t qr_temp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
static uint8_t qr_code[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
static constexpr int kQrTargetPx = 300;
static constexpr int kQrMaxPx = 300;
static constexpr int kQrMaxVersion = 10;

static lv_obj_t *shell_title = nullptr;
static lv_obj_t *shell_dev_lbl = nullptr;
static lv_obj_t *shell_out_cont = nullptr;
static lv_obj_t *shell_out_lbl = nullptr;
static lv_obj_t *shell_status = nullptr;
static std::vector<lv_obj_t *> preset_btns;
static std::string shell_log;
static uint32_t shell_last_seq = 0;
static bool shell_was_busy = false;

static constexpr uint32_t COL_PRIMARY = 0x4c8dff;
static constexpr uint32_t COL_SUCCESS = 0x34c759;
static constexpr uint32_t COL_WARN = 0xff9f0a;
static constexpr uint32_t COL_ERR = 0xff453a;
static constexpr uint32_t COL_MUTED = 0x9aa4b2;
static constexpr uint32_t COL_CARD = 0x1a2230;
static constexpr uint32_t COL_PANEL = 0x10141a;

static const char *kPresets[] = {
    "getprop ro.product.model",
    "getprop ro.build.version.release",
    "pm list packages",
    "settings get secure authentication_state",
    "id",
};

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
static lv_obj_t *make_screen() {
  auto *s = lv_obj_create(nullptr);
  lv_obj_set_style_bg_color(s, lv_color_black(), 0);
  lv_obj_set_style_text_color(s, lv_color_white(), 0);
  lv_obj_set_style_text_font(s, &body_font, 0);
  lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  return s;
}
static lv_obj_t *make_label(lv_obj_t *parent, const char *text,
                            const lv_font_t *font, uint32_t color, int width,
                            int y) {
  auto *l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_width(l, width);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
  return l;
}
static lv_obj_t *make_button(lv_obj_t *parent, const char *text, int w, int h,
                             lv_event_cb_t cb, void *data = nullptr,
                             const lv_font_t *font = nullptr,
                             lv_obj_t **label_out = nullptr,
                             bool wrap = false) {
  auto *b = lv_button_create(parent);
  lv_obj_set_size(b, w, h);
  lv_obj_set_style_radius(b, 12, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(COL_CARD), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(COL_PRIMARY), LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(b, lv_color_hex(0x11151c), LV_STATE_DISABLED);
  lv_obj_set_style_pad_all(b, 4, 0);
  auto *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, font ? font : &body_font, 0);
  lv_obj_set_style_text_color(l, lv_color_white(), 0);
  if (wrap) {
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, w - 12);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  }
  lv_obj_center(l);
  if (label_out)
    *label_out = l;
  if (cb)
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
  return b;
}
static void replace(lv_obj_t *s) {
  auto *old = lv_screen_active();
  lv_screen_load(s);
  lv_obj_delete_async(old);
}
static const Device *find_device(const std::vector<Device> &v, int id) {
  for (auto &d : v)
    if (d.id == id)
      return &d;
  return nullptr;
}
static uint32_t state_color(const Device &d) {
  if (d.lost)
    return 0x8e8e93;
  switch (d.state) {
  case DeviceState::discovered:
    return COL_PRIMARY;
  case DeviceState::connecting:
  case DeviceState::authenticating:
    return COL_WARN;
  case DeviceState::connected:
    return COL_SUCCESS;
  case DeviceState::error:
    return COL_ERR;
  case DeviceState::disconnected:
    return 0x8e8e93;
  }
  return 0x8e8e93;
}
static std::string status_text(const Device &d) {
  if (d.lost) {
    if (!d.reason.empty())
      return d.reason;
    return "设备已丢失 (lost)";
  }
  switch (d.state) {
  case DeviceState::discovered:
    return "未连接";
  case DeviceState::connecting:
    return d.reason.empty() ? "连接中..." : d.reason;
  case DeviceState::authenticating:
    return d.reason.empty() ? "认证中" : d.reason;
  case DeviceState::connected:
    return "已连接";
  case DeviceState::error:
    return "失败: " + d.reason;
  case DeviceState::disconnected:
    return d.reason.empty() ? "已断开" : d.reason;
  }
  return "";
}
static void close_keypad() {
  if (keypad) {
    lv_obj_delete_async(keypad);
    keypad = nullptr;
  }
  keypad_input_lbl = nullptr;
  keypad_device_id = -1;
  keypad_mode = KeypadMode::Port;
}

// ---------- List screen ----------
static void show_list();
static void show_device(int id);
static void show_shell(int id);
static void show_pair();
static void update_pair_screen();

static void card_clicked(lv_event_t *e) {
  int id = int(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  show_device(id);
}
static void refresh_clicked(lv_event_t *) {
  manager->scan();
  show_list();
}
static void pair_clicked(lv_event_t *) { show_pair(); }
static void show_list() {
  close_keypad();
  current_screen = Screen::List;
  current_id = -1;
  dev_name = dev_sub = dev_status = dev_fp = nullptr;
  dev_connect_btn = dev_connect_lbl = dev_shell_btn = nullptr;
  dev_port_btn = dev_port_lbl = nullptr;
  shell_title = shell_dev_lbl = shell_out_cont = shell_out_lbl = nullptr;
  shell_status = nullptr;
  preset_btns.clear();
  pair_qr = pair_pwd = pair_status = nullptr;
  pair_shown_payload.clear();
  auto *s = make_screen();
  make_label(s, "ADB 设备", &title_font, 0xffffff, 240, 46);
  auto *pair_btn = make_button(s, "配对新设备", 210, 48, pair_clicked);
  lv_obj_align(pair_btn, LV_ALIGN_TOP_MID, 0, 96);
  auto *list = lv_obj_create(s);
  lv_obj_set_size(list, 280, 164);
  lv_obj_align(list, LV_ALIGN_TOP_MID, 0, 152);
  lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(list, 0, 0);
  lv_obj_set_style_pad_all(list, 0, 0);
  lv_obj_set_style_pad_row(list, 6, 0);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
  auto devices = manager->snapshot();
  if (devices.empty()) {
    auto *l = lv_label_create(list);
    lv_label_set_text(l, "手机连接热点 esp32-adb\n后在这里出现");
    lv_obj_set_style_text_font(l, &body_font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(COL_MUTED), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, 260);
    lv_obj_set_style_pad_top(l, 64, 0);
  } else {
    for (auto &d : devices) {
      auto *card = lv_button_create(list);
      lv_obj_set_size(card, 276, 60);
      lv_obj_set_style_radius(card, 12, 0);
      lv_obj_set_style_bg_color(card, lv_color_hex(COL_CARD), 0);
      lv_obj_set_style_bg_color(card, lv_color_hex(COL_PRIMARY),
                                LV_STATE_PRESSED);
      lv_obj_set_style_pad_all(card, 0, 0);
      std::string name = d.name;
      if (name.size() > 24)
        name = name.substr(0, 22) + "...";
      std::string text = name + "\n" + d.transport + " · " + d.endpoint +
                         (d.lost ? " · lost" : "");
      auto *l = lv_label_create(card);
      lv_label_set_text(l, text.c_str());
      lv_obj_set_style_text_font(l, &body_font, 0);
      lv_obj_set_style_text_color(l, lv_color_white(), 0);
      lv_obj_set_width(l, 224);
      lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
      lv_obj_align(l, LV_ALIGN_LEFT_MID, 12, 0);
      auto *dot = lv_obj_create(card);
      lv_obj_set_size(dot, 12, 12);
      lv_obj_set_style_radius(dot, 6, 0);
      lv_obj_set_style_border_width(dot, 0, 0);
      lv_obj_set_style_pad_all(dot, 0, 0);
      lv_obj_set_style_bg_color(dot, lv_color_hex(state_color(d)), 0);
      lv_obj_align(dot, LV_ALIGN_RIGHT_MID, -12, 0);
      lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(card, card_clicked, LV_EVENT_CLICKED,
                          reinterpret_cast<void *>(intptr_t(d.id)));
    }
  }
  auto *refresh = make_button(s, "刷新", 180, 48, refresh_clicked);
  lv_obj_align(refresh, LV_ALIGN_TOP_MID, 0, 326);
  replace(s);
  rendered_gen = manager->generation();
}

// ---------- Device screen ----------
static void keypad_cb(lv_event_t *e);
static void keypad_bg_cb(lv_event_t *e) {
  if (lv_event_get_target(e) == keypad)
    close_keypad();
}
static void open_keypad_impl(KeypadMode mode, const char *title,
                             const std::string &initial) {
  close_keypad();
  auto *s = lv_screen_active();
  keypad_mode = mode;
  keypad_input = initial;
  keypad = lv_obj_create(s);
  lv_obj_set_size(keypad, 480, 480);
  lv_obj_align(keypad, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(keypad, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(keypad, 235, 0);
  lv_obj_set_style_border_width(keypad, 0, 0);
  lv_obj_set_style_radius(keypad, 0, 0);
  lv_obj_set_style_pad_all(keypad, 0, 0);
  lv_obj_remove_flag(keypad, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(keypad, keypad_bg_cb, LV_EVENT_CLICKED, nullptr);
  make_label(keypad, title, &body_font, 0xffffff, 200, 66);
  keypad_input_lbl =
      make_label(keypad, keypad_input.c_str(), &title_font, 0xffffff, 200, 88);
  auto *grid = lv_obj_create(keypad);
  lv_obj_set_size(grid, 204, 242);
  lv_obj_align(grid, LV_ALIGN_TOP_MID, 0, 116);
  lv_obj_set_style_bg_opa(grid, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(grid, 0, 0);
  lv_obj_set_style_pad_all(grid, 0, 0);
  lv_obj_set_style_pad_row(grid, 6, 0);
  lv_obj_set_style_pad_column(grid, 6, 0);
  lv_obj_set_flex_flow(grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_remove_flag(grid, LV_OBJ_FLAG_SCROLLABLE);
  const char *keys[] = {"1", "2", "3", "4", "5", "6",
                        "7", "8", "9", "0", "删除", "确认"};
  for (int i = 0; i < 12; ++i) {
    intptr_t val = i < 9 ? i + 1 : (i == 9 ? 0 : (i == 10 ? -1 : -2));
    const lv_font_t *f = (i < 10) ? &subtitle_font : &body_font;
    auto *b = make_button(grid, keys[i], 64, 56, keypad_cb,
                          reinterpret_cast<void *>(val), f);
    (void)b;
  }
  auto *cancel = make_button(keypad, "取消", 90, 48, keypad_cb,
                             reinterpret_cast<void *>(intptr_t(-3)));
  lv_obj_align(cancel, LV_ALIGN_TOP_MID, 0, 364);
}
static void open_keypad(int id, uint16_t port) {
  keypad_device_id = id;
  open_keypad_impl(KeypadMode::Port, "设置端口", std::to_string(port));
}
static void open_pair_keypad() {
  keypad_device_id = -1;
  open_keypad_impl(KeypadMode::PairCode, "输入配对码", "");
}
static void keypad_cb(lv_event_t *e) {
  intptr_t v = reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
  if (!keypad)
    return;
  if (v >= 0 && v <= 9) {
    size_t max_len = keypad_mode == KeypadMode::PairCode ? 6 : 5;
    if (keypad_input.size() < max_len)
      keypad_input.push_back(char('0' + v));
  } else if (v == -1) {
    if (!keypad_input.empty())
      keypad_input.pop_back();
  } else if (v == -2) {
    if (keypad_mode == KeypadMode::PairCode) {
      if (keypad_input.size() == 6 && pairing) {
        pairing->start_code(keypad_input);
        close_keypad();
        update_pair_screen();
        return;
      }
      if (keypad_input_lbl) {
        lv_obj_set_style_text_color(keypad_input_lbl, lv_color_hex(COL_ERR), 0);
        lv_label_set_text(keypad_input_lbl, "请输入6位配对码");
      }
      return;
    }
    int port = keypad_input.empty() ? 0 : std::atoi(keypad_input.c_str());
    if (port >= 1 && port <= 65535 &&
        manager->set_port(keypad_device_id, uint16_t(port))) {
      close_keypad();
      return;
    }
    if (keypad_input_lbl) {
      lv_obj_set_style_text_color(keypad_input_lbl, lv_color_hex(COL_ERR), 0);
      lv_label_set_text(keypad_input_lbl, "端口无效");
    }
    return;
  } else if (v == -3) {
    close_keypad();
    return;
  }
  if (keypad_input_lbl) {
    lv_obj_set_style_text_color(keypad_input_lbl, lv_color_white(), 0);
    lv_label_set_text(keypad_input_lbl,
                      keypad_input.empty() ? "_" : keypad_input.c_str());
  }
}
static void update_device_screen() {
  if (current_screen != Screen::Device)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    close_keypad();
    show_list();
    return;
  }
  if (dev_name)
    lv_label_set_text(dev_name, d->name.c_str());
  if (dev_sub)
    lv_label_set_text(dev_sub, (d->transport + " · " + d->endpoint).c_str());
  if (dev_status)
    lv_label_set_text(dev_status, status_text(*d).c_str());
  if (dev_fp) {
    auto k = manager->key_info();
    std::string fp =
        k.ready ? ("公钥 " + k.fingerprint) : std::string("公钥生成中...");
    lv_label_set_text(dev_fp, fp.c_str());
  }
  if (dev_port_lbl) {
    std::string p = "端口 " + std::to_string(d->port);
    lv_label_set_text(dev_port_lbl, p.c_str());
  }
  if (dev_connect_lbl) {
    const char *t = "连接";
    if (d->state == DeviceState::connected)
      t = "断开";
    else if (d->state == DeviceState::connecting)
      t = "连接中...";
    else if (d->state == DeviceState::authenticating)
      t = "认证中...";
    lv_label_set_text(dev_connect_lbl, t);
  }
  if (dev_connect_btn) {
    bool dis = d->lost || d->state == DeviceState::connecting ||
               d->state == DeviceState::authenticating;
    if (dis)
      lv_obj_add_state(dev_connect_btn, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(dev_connect_btn, LV_STATE_DISABLED);
  }
  if (dev_port_btn) {
    bool dis = d->lost || d->state == DeviceState::connecting ||
               d->state == DeviceState::authenticating ||
               d->state == DeviceState::connected;
    if (dis)
      lv_obj_add_state(dev_port_btn, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(dev_port_btn, LV_STATE_DISABLED);
  }
  if (dev_shell_btn) {
    if (d->state == DeviceState::connected)
      lv_obj_remove_state(dev_shell_btn, LV_STATE_DISABLED);
    else
      lv_obj_add_state(dev_shell_btn, LV_STATE_DISABLED);
  }
}
static void connect_clicked(lv_event_t *) {
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d)
    return;
  if (d->state == DeviceState::connected)
    manager->disconnect();
  else
    manager->connect(current_id);
  update_device_screen();
}
static void shell_clicked(lv_event_t *) {
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (d && d->state == DeviceState::connected)
    show_shell(current_id);
}
static void back_clicked(lv_event_t *) { show_list(); }
static void port_clicked(lv_event_t *) {
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d || d->usb)
    return;
  open_keypad(current_id, d->port);
}
static void show_device(int id) {
  close_keypad();
  current_screen = Screen::Device;
  current_id = id;
  dev_name = dev_sub = dev_status = dev_fp = nullptr;
  dev_connect_btn = dev_connect_lbl = dev_shell_btn = nullptr;
  dev_port_btn = dev_port_lbl = nullptr;
  shell_title = shell_dev_lbl = shell_out_cont = shell_out_lbl = nullptr;
  shell_status = nullptr;
  preset_btns.clear();
  pair_qr = pair_pwd = pair_status = nullptr;
  pair_shown_payload.clear();
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, id);
  if (!d) {
    show_list();
    return;
  }
  auto *s = make_screen();
  dev_name = make_label(s, d->name.c_str(), &subtitle_font, 0xffffff, 260, 54);
  dev_sub = make_label(s, (d->transport + " · " + d->endpoint).c_str(),
                       &body_font, COL_MUTED, 280, 84);
  dev_status = make_label(s, "", &body_font, 0xffffff, 280, 110);
  dev_fp = make_label(s, "", &body_font, COL_MUTED, 280, 148);
  int y = 172;
  if (!d->usb) {
    dev_port_btn = make_button(s, "端口 5555", 210, 48, port_clicked);
    lv_obj_align(dev_port_btn, LV_ALIGN_TOP_MID, 0, y);
    dev_port_lbl = lv_obj_get_child(dev_port_btn, 0);
    y += 52;
  }
  dev_connect_btn = make_button(s, "连接", 210, 48, connect_clicked, nullptr,
                                &body_font, &dev_connect_lbl);
  lv_obj_align(dev_connect_btn, LV_ALIGN_TOP_MID, 0, y);
  y += 52;
  dev_shell_btn = make_button(s, "Shell", 210, 48, shell_clicked);
  lv_obj_align(dev_shell_btn, LV_ALIGN_TOP_MID, 0, y);
  y += 52;
  auto *back = make_button(s, "返回", 210, 48, back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, y);
  replace(s);
  update_device_screen();
}

// ---------- Shell screen ----------
static void update_shell_screen();
static void preset_clicked(lv_event_t *e) {
  const char *cmd = static_cast<const char *>(lv_event_get_user_data(e));
  if (!cmd || manager->shell_status().busy)
    return;
  uint32_t seq = 0;
  manager->submit_shell(cmd, &seq);
  update_shell_screen();
}
static void shell_back_clicked(lv_event_t *) { show_device(current_id); }
static void update_shell_screen() {
  if (current_screen != Screen::Shell)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    show_list();
    return;
  }
  if (shell_dev_lbl)
    lv_label_set_text(shell_dev_lbl, d->name.c_str());
  auto st = manager->shell_status();
  if (st.done && st.seq != shell_last_seq) {
    auto sv = manager->shell_view();
    shell_last_seq = sv.seq;
    shell_log += "$ " + sv.cmd + "\n";
    if (!sv.error.empty()) {
      shell_log += "[error] " + sv.error + "\n";
    } else {
      if (!sv.out.empty()) {
        shell_log += sv.out;
        if (sv.out.back() != '\n')
          shell_log += "\n";
      }
      if (!sv.err.empty()) {
        shell_log += "[stderr] " + sv.err;
        if (sv.err.back() != '\n')
          shell_log += "\n";
      }
      shell_log += "[exit=" + std::to_string(sv.exit_code) + "]\n";
    }
    shell_log += "\n";
    if (shell_log.size() > 12000)
      shell_log = "...\n" + shell_log.substr(shell_log.size() - 12000);
    if (shell_out_lbl)
      lv_label_set_text(shell_out_lbl, shell_log.c_str());
    if (shell_out_cont) {
      lv_obj_update_layout(shell_out_cont);
      lv_obj_scroll_to_y(shell_out_cont,
                         lv_obj_get_scroll_y(shell_out_cont) +
                             lv_obj_get_scroll_bottom(shell_out_cont),
                         LV_ANIM_OFF);
    }
  }
  if (shell_status) {
    if (st.busy)
      lv_label_set_text(shell_status, "执行中...");
    else if (st.seq == 0)
      lv_label_set_text(shell_status, "就绪");
    else if (st.failed)
      lv_label_set_text(shell_status, "失败");
    else {
      std::string s = "完成 exit=" + std::to_string(st.exit_code);
      lv_label_set_text(shell_status, s.c_str());
    }
  }
  if (st.busy != shell_was_busy) {
    shell_was_busy = st.busy;
    for (auto *b : preset_btns) {
      if (st.busy)
        lv_obj_add_state(b, LV_STATE_DISABLED);
      else
        lv_obj_remove_state(b, LV_STATE_DISABLED);
    }
  }
}
static void show_shell(int id) {
  close_keypad();
  current_screen = Screen::Shell;
  current_id = id;
  dev_name = dev_sub = dev_status = dev_fp = nullptr;
  dev_connect_btn = dev_connect_lbl = dev_shell_btn = nullptr;
  dev_port_btn = dev_port_lbl = nullptr;
  shell_title = shell_dev_lbl = shell_out_cont = shell_out_lbl = nullptr;
  shell_status = nullptr;
  preset_btns.clear();
  pair_qr = pair_pwd = pair_status = nullptr;
  pair_shown_payload.clear();
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, id);
  if (!d) {
    show_list();
    return;
  }
  auto *s = make_screen();
  shell_title = make_label(s, "Shell", &subtitle_font, 0xffffff, 260, 50);
  shell_dev_lbl = make_label(s, d->name.c_str(), &body_font, COL_MUTED, 280, 78);
  shell_out_cont = lv_obj_create(s);
  lv_obj_set_size(shell_out_cont, 300, 156);
  lv_obj_align(shell_out_cont, LV_ALIGN_TOP_MID, 0, 108);
  lv_obj_set_style_bg_color(shell_out_cont, lv_color_hex(COL_PANEL), 0);
  lv_obj_set_style_radius(shell_out_cont, 12, 0);
  lv_obj_set_style_border_width(shell_out_cont, 0, 0);
  lv_obj_set_style_pad_all(shell_out_cont, 8, 0);
  lv_obj_set_scroll_dir(shell_out_cont, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(shell_out_cont, LV_SCROLLBAR_MODE_OFF);
  shell_out_lbl = lv_label_create(shell_out_cont);
  lv_label_set_long_mode(shell_out_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_width(shell_out_lbl, 280);
  lv_obj_set_style_text_font(shell_out_lbl, &shell_font, 0);
  lv_obj_set_style_text_color(shell_out_lbl, lv_color_hex(0xe6edf3), 0);
  lv_obj_set_style_text_line_space(shell_out_lbl, 0, 0);
  lv_obj_align(shell_out_lbl, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_label_set_text(shell_out_lbl, "(无输出)");
  auto *row = lv_obj_create(s);
  lv_obj_set_size(row, 300, 48);
  lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 270);
  lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(row, 0, 0);
  lv_obj_set_style_pad_all(row, 0, 0);
  lv_obj_set_style_pad_column(row, 6, 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_scroll_dir(row, LV_DIR_HOR);
  lv_obj_set_scrollbar_mode(row, LV_SCROLLBAR_MODE_OFF);
  for (auto *cmd : kPresets) {
    auto *b = make_button(row, cmd, 190, 48, preset_clicked,
                          const_cast<char *>(cmd), &small_font, nullptr, true);
    if (manager->shell_status().busy)
      lv_obj_add_state(b, LV_STATE_DISABLED);
    preset_btns.push_back(b);
  }
  shell_status = make_label(s, "就绪", &body_font, COL_MUTED, 240, 322);
  auto *back = make_button(s, "返回", 170, 48, shell_back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 348);
  shell_log.clear();
  auto st = manager->shell_status();
  shell_last_seq = st.done ? st.seq : (st.seq ? st.seq - 1 : 0);
  shell_was_busy = st.busy;
  replace(s);
  update_shell_screen();
}


// ---------- Pair screen ----------
static bool draw_qr_payload(const std::string &payload) {
  if (!qr_buf) {
    qr_buf = static_cast<uint16_t *>(
        heap_caps_malloc(kQrMaxPx * kQrMaxPx * 2, MALLOC_CAP_SPIRAM));
    if (!qr_buf)
      return false;
  }
  if (!qrcodegen_encodeText(payload.c_str(), qr_temp, qr_code,
                            qrcodegen_Ecc_MEDIUM, 1, kQrMaxVersion,
                            qrcodegen_Mask_AUTO, true))
    return false;
  int modules = qrcodegen_getSize(qr_code);
  int total = modules + 8; // 4-module quiet zone on every side
  int scale = kQrTargetPx / total;
  if (scale < 1)
    scale = 1;
  int px = total * scale;
  if (px > kQrMaxPx) {
    scale = kQrMaxPx / total;
    if (scale < 1)
      return false;
    px = total * scale;
  }
  for (int i = 0; i < px * px; ++i)
    qr_buf[i] = 0xFFFF; // white background
  for (int y = 0; y < modules; ++y) {
    for (int x = 0; x < modules; ++x) {
      if (!qrcodegen_getModule(qr_code, x, y))
        continue;
      int x0 = (x + 4) * scale;
      int y0 = (y + 4) * scale;
      for (int dy = 0; dy < scale; ++dy)
        for (int dx = 0; dx < scale; ++dx)
          qr_buf[(y0 + dy) * px + (x0 + dx)] = 0x0000;
    }
  }
  if (pair_qr) {
    lv_canvas_set_buffer(pair_qr, qr_buf, px, px, LV_COLOR_FORMAT_RGB565);
    lv_obj_set_size(pair_qr, px, px);
    lv_obj_align(pair_qr, LV_ALIGN_TOP_MID, 0, 60);
    lv_obj_invalidate(pair_qr);
  }
  return true;
}
static void pair_regenerate_clicked(lv_event_t *) {
  if (pairing)
    pairing->start_qr();
  pair_shown_payload.clear();
  update_pair_screen();
}
static void pair_code_clicked(lv_event_t *) { open_pair_keypad(); }
static void pair_back_clicked(lv_event_t *) { show_list(); }
static void update_pair_screen() {
  if (current_screen != Screen::Pair || !pairing)
    return;
  auto snap = pairing->snapshot();
  if (pair_qr) {
    if (snap.code_mode) {
      lv_obj_add_flag(pair_qr, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_remove_flag(pair_qr, LV_OBJ_FLAG_HIDDEN);
      if (!snap.payload.empty() && snap.payload != pair_shown_payload) {
        if (draw_qr_payload(snap.payload))
          pair_shown_payload = snap.payload;
      }
    }
  }
  if (pair_pwd) {
    if (snap.code_mode) {
      std::string p = "配对码: " + snap.password;
      lv_obj_set_style_text_font(pair_pwd, &subtitle_font, 0);
      lv_label_set_text(pair_pwd, p.c_str());
      lv_obj_align(pair_pwd, LV_ALIGN_TOP_MID, 0, 220);
    } else {
      std::string p = "P: " + snap.password;
      lv_obj_set_style_text_font(pair_pwd, &body_font, 0);
      lv_label_set_text(pair_pwd, p.c_str());
      lv_obj_align(pair_pwd, LV_ALIGN_TOP_MID, 0, 348);
    }
  }
  if (pair_status) {
    std::string text;
    uint32_t color = COL_MUTED;
    switch (snap.state) {
    case PairingState::Idle:
      text = "准备中...";
      break;
    case PairingState::WaitingScan:
      text = snap.code_mode ? "配对码模式：等待手机开启配对服务"
                            : "等待手机扫码...";
      break;
    case PairingState::FoundService:
      text = "已发现配对服务 " + snap.peer_ip + ":" +
             std::to_string(snap.peer_port);
      color = COL_SUCCESS;
      break;
    case PairingState::Pairing:
      text = "配对中...";
      break;
    case PairingState::Paired:
      text = "配对成功 " + snap.device_guid;
      color = COL_SUCCESS;
      break;
    case PairingState::Error:
      text = snap.error.empty() ? "配对失败" : snap.error;
      color = COL_ERR;
      break;
    }
    lv_obj_set_style_text_color(pair_status, lv_color_hex(color), 0);
    lv_label_set_text(pair_status, text.c_str());
  }
}
static void show_pair() {
  close_keypad();
  current_screen = Screen::Pair;
  current_id = -1;
  dev_name = dev_sub = dev_status = dev_fp = nullptr;
  dev_connect_btn = dev_connect_lbl = dev_shell_btn = nullptr;
  dev_port_btn = dev_port_lbl = nullptr;
  shell_title = shell_dev_lbl = shell_out_cont = shell_out_lbl = nullptr;
  shell_status = nullptr;
  preset_btns.clear();
  pair_qr = pair_pwd = pair_status = nullptr;
  pair_shown_payload.clear();
  auto *s = make_screen();
  make_label(s, "无线调试配对", &subtitle_font, 0xffffff, 260, 10);
  pair_qr = lv_canvas_create(s);
  lv_obj_set_size(pair_qr, kQrTargetPx, kQrTargetPx);
  lv_obj_align(pair_qr, LV_ALIGN_TOP_MID, 0, 60);
  pair_pwd = make_label(s, "P: ------", &body_font, COL_MUTED, 320, 348);
  pair_status = make_label(s, "等待手机扫码...", &small_font, COL_MUTED, 340, 364);
  auto *row = lv_obj_create(s);
  lv_obj_set_size(row, 286, 48);
  lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 404);
  lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(row, 0, 0);
  lv_obj_set_style_pad_all(row, 0, 0);
  lv_obj_set_style_pad_column(row, 4, 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  make_button(row, "重新生成", 90, 48, pair_regenerate_clicked);
  make_button(row, "输入配对码", 90, 48, pair_code_clicked);
  make_button(row, "返回", 90, 48, pair_back_clicked);
  replace(s);
  if (pairing) {
    auto snap = pairing->snapshot();
    if (snap.state == PairingState::Idle)
      pairing->start_qr();
  }
  update_pair_screen();
}

// ---------- UI task ----------
static void task(void *) {
  lv_init();
  body_font = lv_font_montserrat_16;
  body_font.fallback = &lv_font_simsun_16_cjk;
  small_font = lv_font_montserrat_14;
  small_font.fallback = &lv_font_simsun_16_cjk;
  title_font = lv_font_montserrat_26;
  title_font.fallback = &lv_font_simsun_16_cjk;
  subtitle_font = lv_font_montserrat_20;
  subtitle_font.fallback = &lv_font_simsun_16_cjk;
  shell_font = lv_font_unscii_16;
  shell_font.fallback = &lv_font_simsun_16_cjk;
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
  show_list();
  for (;;) {
    if (manager) {
      if (current_screen == Screen::List) {
        if (manager->generation() != rendered_gen)
          show_list();
      } else if (current_screen == Screen::Device) {
        update_device_screen();
      } else if (current_screen == Screen::Shell) {
        update_shell_screen();
      } else {
        update_pair_screen();
      }
    }
    lv_timer_handler();
    vTaskDelay(pdMS_TO_TICKS(30));
  }
}
void ui_start(board_display_t *d, void *m, void *p) {
  panel = d;
  manager = static_cast<DeviceManager *>(m);
  pairing = static_cast<PairingManager *>(p);
  done = xSemaphoreCreateBinary();
  esp_lcd_panel_io_callbacks_t cb = {};
  cb.on_color_trans_done = color_done;
  esp_lcd_panel_io_register_event_callbacks(d->io, &cb, nullptr);
  xTaskCreate(task, "ui", 8192, nullptr, 3, nullptr);
}
