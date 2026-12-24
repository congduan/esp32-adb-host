#include "ui.h"
#include "adb_actions.h"
#include "app_state.h"
#include "pairing_manager.h"
#include "qrcodegen.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
static DeviceManager *manager = nullptr;
static PairingManager *pairing = nullptr;
static board_display_t *panel = nullptr;
static SemaphoreHandle_t done = nullptr;
static lv_font_t body_font, small_font, title_font, subtitle_font, shell_font;

enum class Screen {
  List,
  Device,
  Shell,
  Pair,
  Actions,
  DeviceInfo,
  Packages,
  Package,
  Setting,
};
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
static lv_obj_t *dev_actions_btn = nullptr;
static lv_obj_t *dev_info_box = nullptr;

enum class KeypadMode { Port, PairCode, SettingValue };
static lv_obj_t *keypad = nullptr;
static lv_obj_t *keypad_input_lbl = nullptr;
static KeypadMode keypad_mode = KeypadMode::Port;
static int keypad_device_id = -1;
static std::string keypad_input;
static std::string keypad_setting_ns;
static std::string keypad_setting_key;
static bool keypad_decimal = false;

enum class ConfirmAction { None, ForceStop, SettingDelete };
static lv_obj_t *confirm_overlay = nullptr;
static ConfirmAction confirm_action = ConfirmAction::None;
static std::string confirm_pkg;
static std::string confirm_ns;
static std::string confirm_key;

struct SettingPreset {
  const char *key;
  const char *ns;
  const char *label;
  bool decimal;
};
static const SettingPreset kSettingPresets[] = {
    {"screen_brightness", "system", "屏幕亮度", false},
    {"screen_off_timeout", "system", "熄屏时间", false},
    {"font_scale", "system", "字体缩放", true},
    {"auto_time", "global", "自动时间", false},
    {"mock_location", "secure", "模拟位置", false},
};
static constexpr int kSettingPresetCount =
    int(sizeof(kSettingPresets) / sizeof(kSettingPresets[0]));

static lv_obj_t *act_dev_lbl = nullptr;
static std::vector<lv_obj_t *> act_buttons;

static lv_obj_t *info_cont = nullptr;
static uint32_t info_seq = 0;
static bool info_submitted = false;

static lv_obj_t *pkg_count = nullptr;
static lv_obj_t *pkg_list = nullptr;
static lv_obj_t *pkg_spacer = nullptr;
static lv_obj_t *pkg_empty = nullptr;
static constexpr int kPkgRowSlots = 8;
static constexpr int kPkgRowH = 52;
static constexpr int kPkgRowBtnH = 48;
static lv_obj_t *pkg_rows[kPkgRowSlots] = {};
static lv_obj_t *pkg_row_lbls[kPkgRowSlots] = {};
static int pkg_row_idx[kPkgRowSlots] = {};
static uint32_t pkg_seq = 0;
static bool pkg_submitted = false;
static bool pkg_done = false;
static bool pkg_truncated = false;
static std::string pkg_error;
static std::vector<std::string> pkg_items;
static int pkg_loaded_id = -1;
static int pkg_scroll_saved = 0;

static lv_obj_t *pd_name = nullptr;
static lv_obj_t *pd_status = nullptr;
static lv_obj_t *pd_stop_btn = nullptr;
static lv_obj_t *pd_stop_lbl = nullptr;
static std::string pd_pkg;
static uint32_t pd_seq = 0;
static bool pd_submitted = false;

static lv_obj_t *set_title = nullptr;
static lv_obj_t *set_ns = nullptr;
static lv_obj_t *set_value = nullptr;
static lv_obj_t *set_status = nullptr;
static lv_obj_t *set_edit_btn = nullptr;
static lv_obj_t *set_del_btn = nullptr;
static int setting_index = -1;
static std::string set_current_value;
static uint32_t set_seq = 0;
static bool set_submitted = false;
enum class SettingPending { None, Get, Put, Delete };
static SettingPending set_pending = SettingPending::None;
static std::string set_pending_value;

static lv_obj_t *pair_qr = nullptr;
static lv_obj_t *pair_pwd = nullptr;
static lv_obj_t *pair_status = nullptr;
static std::string pair_shown_payload;
static uint16_t *qr_buf = nullptr;
static uint8_t qr_temp[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
static uint8_t qr_code[qrcodegen_BUFFER_LEN_FOR_VERSION(10)];
static constexpr int kQrTargetPx = 240;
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
static lv_obj_t *make_flex_label(lv_obj_t *parent, const char *text,
                                 const lv_font_t *font, uint32_t color,
                                 int width) {
  auto *l = lv_label_create(parent);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, font, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
  lv_obj_set_width(l, width);
  lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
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
static lv_obj_t *make_text_box(lv_obj_t *parent, int w, int h, int y,
                               lv_obj_t **label_out, const lv_font_t *font,
                               uint32_t color, int label_w,
                               const char *text) {
  auto *box = lv_obj_create(parent);
  lv_obj_set_size(box, w, h);
  lv_obj_align(box, LV_ALIGN_TOP_MID, 0, y);
  lv_obj_set_style_bg_opa(box, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(box, 0, 0);
  lv_obj_set_style_pad_all(box, 0, 0);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(box, LV_SCROLLBAR_MODE_OFF);
  auto *l = make_flex_label(box, text ? text : "", font, color, label_w);
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 0);
  if (label_out)
    *label_out = l;
  return box;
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
  keypad_decimal = false;
  keypad_setting_ns.clear();
  keypad_setting_key.clear();
}
static void close_confirm() {
  if (confirm_overlay) {
    lv_obj_delete_async(confirm_overlay);
    confirm_overlay = nullptr;
  }
  confirm_action = ConfirmAction::None;
  confirm_pkg.clear();
  confirm_ns.clear();
  confirm_key.clear();
}
static void close_overlays() {
  close_keypad();
  close_confirm();
}
static void reset_screen_refs() {
  dev_name = dev_sub = dev_status = dev_fp = nullptr;
  dev_connect_btn = dev_connect_lbl = dev_shell_btn = nullptr;
  dev_port_btn = dev_port_lbl = nullptr;
  dev_actions_btn = nullptr;
  dev_info_box = nullptr;
  shell_title = shell_dev_lbl = shell_out_cont = shell_out_lbl = nullptr;
  shell_status = nullptr;
  preset_btns.clear();
  pair_qr = pair_pwd = pair_status = nullptr;
  pair_shown_payload.clear();
  act_dev_lbl = nullptr;
  act_buttons.clear();
  info_cont = nullptr;
  pkg_count = pkg_list = pkg_spacer = pkg_empty = nullptr;
  for (int i = 0; i < kPkgRowSlots; ++i) {
    pkg_rows[i] = nullptr;
    pkg_row_lbls[i] = nullptr;
    pkg_row_idx[i] = -1;
  }
  pd_name = pd_status = pd_stop_btn = pd_stop_lbl = nullptr;
  set_title = set_ns = set_value = set_status = nullptr;
  set_edit_btn = set_del_btn = nullptr;
}

// ---------- List screen ----------
static void show_list();
static void show_device(int id);
static void show_shell(int id);
static void show_pair();
static void update_pair_screen();
static void show_actions(int id);
static void show_device_info(int id);
static void show_packages(int id, bool reuse = false);
static void show_package(int id, const std::string &pkg);
static void show_setting(int id, int index);
static void update_actions_screen();
static void update_device_info_screen();
static void update_packages_screen();
static void update_package_screen();
static void update_setting_screen();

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
  close_overlays();
  current_screen = Screen::List;
  current_id = -1;
  reset_screen_refs();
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
                             const std::string &initial, bool decimal) {
  close_keypad();
  auto *s = lv_screen_active();
  keypad_mode = mode;
  keypad_decimal = decimal;
  keypad_input = initial;
  bool value_mode = mode == KeypadMode::SettingValue;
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
  make_label(keypad, title, &body_font, 0xffffff, 320, 66);
  keypad_input_lbl =
      make_label(keypad, keypad_input.c_str(),
                 value_mode ? &body_font : &title_font, 0xffffff, 360, 88);
  auto *grid = lv_obj_create(keypad);
  lv_obj_set_size(grid, value_mode ? 274 : 204, value_mode ? 180 : 242);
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
  const char *value_keys[] = {"1", "2", "3", "4", "5", "6",
                              "7", "8", "9", "0", ".", "删除"};
  for (int i = 0; i < 12; ++i) {
    if (value_mode && i == 10 && !keypad_decimal)
      continue;
    intptr_t val;
    const char *label;
    if (value_mode) {
      label = value_keys[i];
      val = i < 9 ? i + 1 : (i == 9 ? 0 : (i == 10 ? -4 : -1));
    } else {
      label = keys[i];
      val = i < 9 ? i + 1 : (i == 9 ? 0 : (i == 10 ? -1 : -2));
    }
    const lv_font_t *f = (i < 10) ? &subtitle_font : &body_font;
    auto *b = make_button(grid, label, 64, 56, keypad_cb,
                          reinterpret_cast<void *>(val), f);
    (void)b;
  }
  if (value_mode) {
    auto *confirm = make_button(keypad, "确认", 120, 48, keypad_cb,
                                reinterpret_cast<void *>(intptr_t(-2)));
    lv_obj_align(confirm, LV_ALIGN_TOP_MID, 0, 306);
  }
  auto *cancel = make_button(keypad, "取消", 90, 48, keypad_cb,
                             reinterpret_cast<void *>(intptr_t(-3)));
  lv_obj_align(cancel, LV_ALIGN_TOP_MID, 0, 364);
}
static void open_keypad(int id, uint16_t port) {
  open_keypad_impl(KeypadMode::Port, "设置端口", std::to_string(port), false);
  keypad_device_id = id;
}
static void open_pair_keypad() {
  open_keypad_impl(KeypadMode::PairCode, "输入配对码", "", false);
  keypad_device_id = -1;
}
static void open_setting_keypad(const std::string &ns, const std::string &key,
                                const std::string &current, bool decimal) {
  std::string initial;
  for (char c : current)
    if ((c >= '0' && c <= '9') || (decimal && c == '.'))
      initial.push_back(c);
  if (initial.size() > 64)
    initial.resize(64);
  open_keypad_impl(KeypadMode::SettingValue, "输入新值", initial, decimal);
  keypad_setting_ns = ns;
  keypad_setting_key = key;
}
static bool valid_setting_input(const std::string &value, bool decimal) {
  if (value.empty() || !adb::is_valid_settings_value(value))
    return false;
  if (!decimal) {
    for (char c : value)
      if (c < '0' || c > '9')
        return false;
    return true;
  }
  bool has_digit = false;
  bool has_dot = false;
  for (char c : value) {
    if (c >= '0' && c <= '9') {
      has_digit = true;
    } else if (c == '.') {
      if (has_dot)
        return false;
      has_dot = true;
    } else {
      return false;
    }
  }
  return has_digit && value.back() != '.';
}
static void keypad_cb(lv_event_t *e) {
  intptr_t v = reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
  if (!keypad)
    return;
  size_t max_len = keypad_mode == KeypadMode::PairCode
                       ? 6
                       : (keypad_mode == KeypadMode::Port ? 5 : 64);
  if (v >= 0 && v <= 9) {
    if (keypad_input.size() < max_len)
      keypad_input.push_back(char('0' + v));
  } else if (v == -4) {
    if (keypad_mode == KeypadMode::SettingValue && keypad_decimal &&
        keypad_input.size() < max_len &&
        keypad_input.find('.') == std::string::npos)
      keypad_input.push_back('.');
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
    if (keypad_mode == KeypadMode::SettingValue) {
      if (!valid_setting_input(keypad_input, keypad_decimal)) {
        if (keypad_input_lbl) {
          lv_obj_set_style_text_color(keypad_input_lbl, lv_color_hex(COL_ERR),
                                      0);
          lv_label_set_text(keypad_input_lbl, "值无效");
        }
        return;
      }
      ActionRequest req;
      req.kind = ActionKind::SettingsPut;
      req.ns = keypad_setting_ns;
      req.key = keypad_setting_key;
      req.value = keypad_input;
      uint32_t seq = 0;
      if (!manager->submit_action(req, &seq)) {
        if (keypad_input_lbl) {
          lv_obj_set_style_text_color(keypad_input_lbl, lv_color_hex(COL_ERR),
                                      0);
          lv_label_set_text(keypad_input_lbl, "提交失败（忙碌或未连接）");
        }
        return;
      }
      set_pending = SettingPending::Put;
      set_pending_value = keypad_input;
      set_seq = seq;
      set_submitted = true;
      close_keypad();
      update_setting_screen();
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
static void confirm_bg_cb(lv_event_t *e) {
  if (lv_event_get_target(e) == confirm_overlay)
    close_confirm();
}
static void confirm_no_cb(lv_event_t *) { close_confirm(); }
static void confirm_yes_cb(lv_event_t *) {
  ConfirmAction act = confirm_action;
  std::string pkg = confirm_pkg;
  std::string ns = confirm_ns;
  std::string key = confirm_key;
  close_confirm();
  if (act == ConfirmAction::ForceStop) {
    if (current_screen != Screen::Package)
      return;
    ActionRequest req;
    req.kind = ActionKind::ForceStop;
    req.package = pkg;
    uint32_t seq = 0;
    if (manager->submit_action(req, &seq)) {
      pd_seq = seq;
      pd_submitted = true;
      if (pd_status) {
        lv_obj_set_style_text_color(pd_status, lv_color_hex(COL_WARN), 0);
        lv_label_set_text(pd_status, "执行中...");
      }
    } else if (pd_status) {
      lv_obj_set_style_text_color(pd_status, lv_color_hex(COL_ERR), 0);
      lv_label_set_text(pd_status, "操作被拒绝（忙碌或未连接）");
    }
    update_package_screen();
  } else if (act == ConfirmAction::SettingDelete) {
    if (current_screen != Screen::Setting)
      return;
    ActionRequest req;
    req.kind = ActionKind::SettingsDelete;
    req.ns = ns;
    req.key = key;
    uint32_t seq = 0;
    if (manager->submit_action(req, &seq)) {
      set_seq = seq;
      set_submitted = true;
      set_pending = SettingPending::Delete;
      if (set_status) {
        lv_obj_set_style_text_color(set_status, lv_color_hex(COL_WARN), 0);
        lv_label_set_text(set_status, "删除中...");
      }
    } else if (set_status) {
      lv_obj_set_style_text_color(set_status, lv_color_hex(COL_ERR), 0);
      lv_label_set_text(set_status, "操作被拒绝（忙碌或未连接）");
    }
    update_setting_screen();
  }
}
static void open_confirm(ConfirmAction act, const std::string &msg) {
  close_confirm();
  confirm_action = act;
  auto *s = lv_screen_active();
  confirm_overlay = lv_obj_create(s);
  lv_obj_set_size(confirm_overlay, 480, 480);
  lv_obj_align(confirm_overlay, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(confirm_overlay, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(confirm_overlay, 235, 0);
  lv_obj_set_style_border_width(confirm_overlay, 0, 0);
  lv_obj_set_style_radius(confirm_overlay, 0, 0);
  lv_obj_set_style_pad_all(confirm_overlay, 0, 0);
  lv_obj_remove_flag(confirm_overlay, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(confirm_overlay, confirm_bg_cb, LV_EVENT_CLICKED,
                      nullptr);
  make_label(confirm_overlay, msg.c_str(), &body_font, 0xffffff, 320, 120);
  auto *yes = make_button(confirm_overlay, "确认", 130, 52, confirm_yes_cb);
  lv_obj_align(yes, LV_ALIGN_TOP_MID, -72, 280);
  auto *no = make_button(confirm_overlay, "取消", 130, 52, confirm_no_cb);
  lv_obj_align(no, LV_ALIGN_TOP_MID, 72, 280);
}
static void update_device_screen() {
  if (current_screen != Screen::Device)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    close_overlays();
    show_list();
    return;
  }
  if (dev_name)
    lv_label_set_text(dev_name, d->name.c_str());
  if (dev_sub)
    lv_label_set_text(dev_sub, (d->transport + " · " + d->endpoint).c_str());
  if (dev_status) {
    lv_label_set_text(dev_status, status_text(*d).c_str());
    uint32_t col = 0xffffff;
    if (d->state == DeviceState::error)
      col = COL_ERR;
    else if (d->state == DeviceState::connecting ||
             d->state == DeviceState::authenticating)
      col = COL_WARN;
    else if (d->lost || d->state == DeviceState::disconnected)
      col = COL_MUTED;
    lv_obj_set_style_text_color(dev_status, lv_color_hex(col), 0);
  }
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
  if (dev_actions_btn) {
    if (d->state == DeviceState::connected)
      lv_obj_remove_state(dev_actions_btn, LV_STATE_DISABLED);
    else
      lv_obj_add_state(dev_actions_btn, LV_STATE_DISABLED);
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
static void actions_clicked(lv_event_t *) {
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (d && d->state == DeviceState::connected)
    show_actions(current_id);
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
  close_overlays();
  current_screen = Screen::Device;
  current_id = id;
  reset_screen_refs();
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, id);
  if (!d) {
    show_list();
    return;
  }
  auto *s = make_screen();
  dev_name = make_label(s, d->name.c_str(), &subtitle_font, 0xffffff, 280, 44);
  dev_sub = make_label(s, (d->transport + " · " + d->endpoint).c_str(),
                       &body_font, COL_MUTED, 300, 74);
  dev_info_box = lv_obj_create(s);
  lv_obj_set_size(dev_info_box, 310, 86);
  lv_obj_align(dev_info_box, LV_ALIGN_TOP_MID, 0, 100);
  lv_obj_set_style_bg_opa(dev_info_box, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(dev_info_box, 0, 0);
  lv_obj_set_style_pad_all(dev_info_box, 0, 0);
  lv_obj_set_style_pad_row(dev_info_box, 4, 0);
  lv_obj_set_flex_flow(dev_info_box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(dev_info_box, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(dev_info_box, LV_SCROLLBAR_MODE_OFF);
  dev_status =
      make_flex_label(dev_info_box, "", &body_font, 0xffffff, 300);
  dev_fp = make_flex_label(dev_info_box, "", &small_font, COL_MUTED, 300);
  int y = 192;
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
  dev_actions_btn = make_button(s, "快捷操作", 210, 48, actions_clicked);
  lv_obj_align(dev_actions_btn, LV_ALIGN_TOP_MID, 0, y);
  y += 52;
  auto *back = make_button(s, "返回", 210, 48, back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, y);
  replace(s);
  update_device_screen();
}

// ---------- Quick actions screens ----------
static std::string action_error_text(const ActionView &av) {
  std::string e = av.error;
  if (e.empty()) {
    if (av.exit_code != 0)
      e = "exit " + std::to_string(av.exit_code);
    return e;
  }
  if (av.exit_code >= 0) {
    std::string exit_text = "exit " + std::to_string(av.exit_code);
    if (e != exit_text)
      e += " (exit=" + std::to_string(av.exit_code) + ")";
  }
  return e;
}
static void act_info_clicked(lv_event_t *) { show_device_info(current_id); }
static void act_packages_clicked(lv_event_t *) { show_packages(current_id); }
static void act_preset_clicked(lv_event_t *e) {
  int idx = int(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (idx >= 0 && idx < kSettingPresetCount)
    show_setting(current_id, idx);
}
static void act_back_clicked(lv_event_t *) { show_device(current_id); }
static void show_actions(int id) {
  close_overlays();
  current_screen = Screen::Actions;
  current_id = id;
  reset_screen_refs();
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, id);
  if (!d) {
    show_list();
    return;
  }
  auto *s = make_screen();
  make_label(s, "快捷操作", &subtitle_font, 0xffffff, 260, 26);
  act_dev_lbl = make_label(s, d->name.c_str(), &body_font, COL_MUTED, 320, 56);
  auto *scroll = lv_obj_create(s);
  lv_obj_set_size(scroll, 310, 300);
  lv_obj_align(scroll, LV_ALIGN_TOP_MID, 0, 86);
  lv_obj_set_style_bg_opa(scroll, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(scroll, 0, 0);
  lv_obj_set_style_pad_all(scroll, 0, 0);
  lv_obj_set_style_pad_row(scroll, 6, 0);
  lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(scroll, LV_SCROLLBAR_MODE_OFF);
  auto add_card = [&](int h) -> lv_obj_t * {
    auto *c = lv_obj_create(scroll);
    lv_obj_set_size(c, 300, h);
    lv_obj_set_style_bg_color(c, lv_color_hex(COL_CARD), 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_style_border_width(c, 0, 0);
    lv_obj_set_style_pad_all(c, 6, 0);
    lv_obj_set_style_pad_row(c, 4, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
  };
  auto style_action_button = [](lv_obj_t *b) {
    lv_obj_set_style_bg_color(b, lv_color_hex(0x263246), 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x3a4a63), 0);
  };
  auto *c1 = add_card(84);
  make_flex_label(c1, "设备信息", &small_font, COL_MUTED, 286);
  auto *info_btn =
      make_button(c1, "查看设备信息", 286, 52, act_info_clicked);
  style_action_button(info_btn);
  act_buttons.push_back(info_btn);
  auto *c2 = add_card(84);
  make_flex_label(c2, "应用", &small_font, COL_MUTED, 286);
  auto *pkg_btn = make_button(c2, "应用包列表", 286, 52, act_packages_clicked);
  style_action_button(pkg_btn);
  act_buttons.push_back(pkg_btn);
  auto *c3 = add_card(310);
  make_flex_label(c3, "设置项", &small_font, COL_MUTED, 286);
  for (int i = 0; i < kSettingPresetCount; ++i) {
    const auto &p = kSettingPresets[i];
    std::string text = std::string(p.label) + " · " + p.key + "\n" + p.ns;
    auto *b = make_button(c3, text.c_str(), 286, 52, act_preset_clicked,
                          reinterpret_cast<void *>(intptr_t(i)), &small_font,
                          nullptr, true);
    style_action_button(b);
    act_buttons.push_back(b);
  }
  auto *back = make_button(s, "返回", 160, 48, act_back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 396);
  replace(s);
  update_actions_screen();
}
static void update_actions_screen() {
  if (current_screen != Screen::Actions)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    show_list();
    return;
  }
  if (act_dev_lbl)
    lv_label_set_text(act_dev_lbl, d->name.c_str());
  bool dis = manager->action_status().busy || d->state != DeviceState::connected;
  for (auto *b : act_buttons) {
    if (dis)
      lv_obj_add_state(b, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(b, LV_STATE_DISABLED);
  }
}

static void info_back_clicked(lv_event_t *) { show_actions(current_id); }
static void show_device_info(int id) {
  close_overlays();
  current_screen = Screen::DeviceInfo;
  current_id = id;
  reset_screen_refs();
  info_seq = 0;
  info_submitted = false;
  auto devices = manager->snapshot();
  if (!find_device(devices, id)) {
    show_list();
    return;
  }
  auto *s = make_screen();
  make_label(s, "设备信息", &subtitle_font, 0xffffff, 260, 28);
  info_cont = lv_obj_create(s);
  lv_obj_set_size(info_cont, 310, 300);
  lv_obj_align(info_cont, LV_ALIGN_TOP_MID, 0, 80);
  lv_obj_set_style_bg_color(info_cont, lv_color_hex(COL_PANEL), 0);
  lv_obj_set_style_radius(info_cont, 12, 0);
  lv_obj_set_style_border_width(info_cont, 0, 0);
  lv_obj_set_style_pad_all(info_cont, 8, 0);
  lv_obj_set_style_pad_row(info_cont, 8, 0);
  lv_obj_set_flex_flow(info_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(info_cont, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(info_cont, LV_SCROLLBAR_MODE_OFF);
  make_flex_label(info_cont, "读取中...", &body_font, COL_MUTED, 290);
  auto *back = make_button(s, "返回", 160, 48, info_back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 396);
  ActionRequest req;
  req.kind = ActionKind::DeviceInfo;
  uint32_t seq = 0;
  if (manager->submit_action(req, &seq)) {
    info_seq = seq;
    info_submitted = true;
  } else {
    lv_obj_clean(info_cont);
    make_flex_label(info_cont, "无法读取：未连接或忙碌", &body_font, COL_ERR, 290);
  }
  replace(s);
  update_device_info_screen();
}
static void update_device_info_screen() {
  if (current_screen != Screen::DeviceInfo)
    return;
  auto devices = manager->snapshot();
  if (!find_device(devices, current_id)) {
    show_list();
    return;
  }
  if (!info_submitted)
    return;
  auto st = manager->action_status();
  if (st.seq != info_seq) {
    info_submitted = false;
    if (info_cont) {
      lv_obj_clean(info_cont);
      make_flex_label(info_cont, "结果已被新操作覆盖", &body_font, COL_ERR,
                      290);
    }
    return;
  }
  if (!st.done)
    return;
  auto av = manager->action_view();
  info_submitted = false;
  if (!info_cont)
    return;
  lv_obj_clean(info_cont);
  if (av.pairs.empty()) {
    std::string text = av.failed ? "读取失败" : "无数据";
    std::string e = action_error_text(av);
    if (!e.empty())
      text += ": " + e;
    make_flex_label(info_cont, text.c_str(), &body_font, COL_ERR, 290);
    return;
  }
  for (const auto &p : av.pairs) {
    std::string line = p.first + ": " + (p.second.empty() ? "(空)" : p.second);
    auto *l = make_flex_label(info_cont, line.c_str(), &body_font, 0xffffff, 290);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
  }
  if (av.failed) {
    std::string e = action_error_text(av);
    if (!e.empty())
      make_flex_label(info_cont, e.c_str(), &small_font, COL_ERR, 290);
  }
}

static void render_packages();
static void pkg_recycle_rows() {
  if (!pkg_list)
    return;
  int total = int(pkg_items.size());
  int scroll_y = lv_obj_get_scroll_y(pkg_list);
  if (scroll_y < 0)
    scroll_y = 0;
  int first = total > 0 ? scroll_y / kPkgRowH : 0;
  if (first > 0 && first > total - 1)
    first = total - 1;
  for (int s = 0; s < kPkgRowSlots; ++s) {
    auto *btn = pkg_rows[s];
    if (!btn)
      continue;
    int idx = first + s;
    if (total > 0 && idx < total) {
      pkg_row_idx[s] = idx;
      lv_obj_set_pos(btn, 0, idx * kPkgRowH);
      lv_obj_remove_flag(btn, LV_OBJ_FLAG_HIDDEN);
      if (pkg_row_lbls[s])
        lv_label_set_text(pkg_row_lbls[s], pkg_items[size_t(idx)].c_str());
    } else {
      pkg_row_idx[s] = -1;
      lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
    }
  }
}
static void pkg_scroll_cb(lv_event_t *) { pkg_recycle_rows(); }
static void pkg_item_clicked(lv_event_t *e) {
  lv_obj_t *btn = lv_event_get_target_obj(e);
  int slot = int(reinterpret_cast<intptr_t>(lv_obj_get_user_data(btn)));
  if (slot < 0 || slot >= kPkgRowSlots)
    return;
  int idx = pkg_row_idx[slot];
  if (idx < 0 || size_t(idx) >= pkg_items.size())
    return;
  if (pkg_list)
    pkg_scroll_saved = lv_obj_get_scroll_y(pkg_list);
  show_package(current_id, pkg_items[size_t(idx)]);
}
static void pkg_back_clicked(lv_event_t *) { show_actions(current_id); }
static void show_packages(int id, bool reuse) {
  close_overlays();
  current_screen = Screen::Packages;
  current_id = id;
  reset_screen_refs();
  bool have_cache = reuse && pkg_done && pkg_loaded_id == id;
  if (!have_cache) {
    pkg_seq = 0;
    pkg_submitted = false;
    pkg_done = false;
    pkg_truncated = false;
    pkg_error.clear();
    pkg_items.clear();
    pkg_loaded_id = -1;
    pkg_scroll_saved = 0;
  }
  auto devices = manager->snapshot();
  if (!find_device(devices, id)) {
    show_list();
    return;
  }
  auto *s = make_screen();
  make_label(s, "应用包", &subtitle_font, 0xffffff, 260, 24);
  pkg_count = make_label(s, "读取中...", &small_font, COL_MUTED, 320, 52);
  pkg_list = lv_obj_create(s);
  lv_obj_set_size(pkg_list, 300, 256);
  lv_obj_align(pkg_list, LV_ALIGN_TOP_MID, 0, 94);
  lv_obj_set_style_bg_opa(pkg_list, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(pkg_list, 0, 0);
  lv_obj_set_style_pad_all(pkg_list, 0, 0);
  lv_obj_set_scroll_dir(pkg_list, LV_DIR_VER);
  lv_obj_set_scrollbar_mode(pkg_list, LV_SCROLLBAR_MODE_OFF);
  lv_obj_add_flag(pkg_list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(pkg_list, pkg_scroll_cb, LV_EVENT_SCROLL, nullptr);
  pkg_spacer = lv_obj_create(pkg_list);
  lv_obj_set_size(pkg_spacer, 1, 0);
  lv_obj_set_style_bg_opa(pkg_spacer, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(pkg_spacer, 0, 0);
  lv_obj_set_style_pad_all(pkg_spacer, 0, 0);
  lv_obj_remove_flag(pkg_spacer, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(pkg_spacer, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(pkg_spacer, 0, 0);
  for (int i = 0; i < kPkgRowSlots; ++i) {
    auto *btn = make_button(pkg_list, "", 300, kPkgRowBtnH, pkg_item_clicked,
                            nullptr, &small_font, nullptr, true);
    lv_obj_set_user_data(btn, reinterpret_cast<void *>(intptr_t(i)));
    lv_obj_set_pos(btn, 0, i * kPkgRowH);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
    pkg_rows[i] = btn;
    pkg_row_lbls[i] = lv_obj_get_child(btn, 0);
    pkg_row_idx[i] = -1;
  }
  pkg_empty = make_flex_label(pkg_list, "", &body_font, COL_MUTED, 290);
  lv_obj_align(pkg_empty, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_add_flag(pkg_empty, LV_OBJ_FLAG_HIDDEN);
  auto *back = make_button(s, "返回", 150, 48, pkg_back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 406);
  if (have_cache) {
    replace(s);
    render_packages();
    lv_obj_update_layout(pkg_list);
    lv_obj_scroll_to_y(pkg_list, pkg_scroll_saved, LV_ANIM_OFF);
    pkg_recycle_rows();
  } else {
    ActionRequest req;
    req.kind = ActionKind::Packages;
    uint32_t seq = 0;
    if (manager->submit_action(req, &seq)) {
      pkg_seq = seq;
      pkg_submitted = true;
      replace(s);
      update_packages_screen();
    } else {
      pkg_error = "无法读取：未连接或忙碌";
      replace(s);
      render_packages();
    }
  }
}
static void render_packages() {
  int total = int(pkg_items.size());
  if (pkg_spacer) {
    lv_obj_set_height(pkg_spacer, total > 0 ? total * kPkgRowH : 0);
    lv_obj_set_pos(pkg_spacer, 0, 0);
  }
  if (pkg_empty) {
    if (total == 0) {
      if (!pkg_error.empty()) {
        lv_obj_set_style_text_color(pkg_empty, lv_color_hex(COL_ERR), 0);
        lv_label_set_text(pkg_empty, pkg_error.c_str());
        lv_obj_set_style_text_align(pkg_empty, LV_TEXT_ALIGN_LEFT, 0);
      } else {
        lv_obj_set_style_text_color(pkg_empty, lv_color_hex(COL_MUTED), 0);
        lv_label_set_text(pkg_empty, "(无应用)");
        lv_obj_set_style_text_align(pkg_empty, LV_TEXT_ALIGN_CENTER, 0);
      }
      lv_obj_remove_flag(pkg_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(pkg_empty, LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (pkg_list) {
    lv_obj_update_layout(pkg_list);
    pkg_recycle_rows();
  }
  if (pkg_count) {
    uint32_t col = COL_MUTED;
    std::string text;
    if (!pkg_error.empty()) {
      text = "读取失败";
      col = COL_ERR;
    } else {
      text = "共 " + std::to_string(total) + " 个";
      if (pkg_truncated)
        text += "（已截断）";
    }
    lv_label_set_text(pkg_count, text.c_str());
    lv_obj_set_style_text_color(pkg_count, lv_color_hex(col), 0);
  }
}
static void update_packages_screen() {
  if (current_screen != Screen::Packages)
    return;
  auto devices = manager->snapshot();
  if (!find_device(devices, current_id)) {
    show_list();
    return;
  }
  if (!pkg_submitted)
    return;
  auto st = manager->action_status();
  if (st.seq != pkg_seq) {
    pkg_submitted = false;
    pkg_done = false;
    pkg_error = "结果已被新操作覆盖";
    render_packages();
    return;
  }
  if (!st.done)
    return;
  auto av = manager->action_view();
  pkg_submitted = false;
  pkg_done = true;
  pkg_loaded_id = current_id;
  pkg_items = std::move(av.items);
  std::sort(pkg_items.begin(), pkg_items.end());
  pkg_truncated = av.truncated;
  pkg_error = av.failed ? action_error_text(av) : "";
  if (av.failed && pkg_error.empty())
    pkg_error = "读取失败";
  pkg_scroll_saved = 0;
  render_packages();
  if (pkg_list) {
    lv_obj_update_layout(pkg_list);
    lv_obj_scroll_to_y(pkg_list, 0, LV_ANIM_OFF);
    pkg_recycle_rows();
  }
}

static void pd_back_clicked(lv_event_t *) { show_packages(current_id, true); }
static void pd_stop_clicked(lv_event_t *) {
  if (!manager || manager->action_status().busy)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d || d->state != DeviceState::connected)
    return;
  std::string msg = "强制停止\n" + pd_pkg + "\n将结束该应用的所有进程";
  open_confirm(ConfirmAction::ForceStop, msg);
  confirm_pkg = pd_pkg;
}
static void show_package(int id, const std::string &pkg) {
  close_overlays();
  current_screen = Screen::Package;
  current_id = id;
  reset_screen_refs();
  pd_pkg = pkg;
  pd_seq = 0;
  pd_submitted = false;
  auto devices = manager->snapshot();
  if (!find_device(devices, id)) {
    show_list();
    return;
  }
  auto *s = make_screen();
  make_label(s, "包操作", &subtitle_font, 0xffffff, 260, 32);
  make_text_box(s, 320, 76, 70, &pd_name, &body_font, 0xffffff, 310,
                pkg.c_str());
  pd_stop_btn = make_button(s, "强制停止", 240, 56, pd_stop_clicked, nullptr,
                            &body_font, &pd_stop_lbl);
  lv_obj_align(pd_stop_btn, LV_ALIGN_TOP_MID, 0, 160);
  lv_obj_set_style_bg_color(pd_stop_btn, lv_color_hex(0x6e2020), 0);
  lv_obj_set_style_bg_color(pd_stop_btn, lv_color_hex(COL_ERR),
                            LV_STATE_PRESSED);
  make_text_box(s, 320, 130, 244, &pd_status, &body_font, COL_MUTED, 310,
                "尚未执行");
  auto *back = make_button(s, "返回", 160, 48, pd_back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 396);
  replace(s);
  update_package_screen();
}
static void update_package_screen() {
  if (current_screen != Screen::Package)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    show_list();
    return;
  }
  auto st = manager->action_status();
  if (pd_submitted) {
    if (st.seq != pd_seq) {
      pd_submitted = false;
      if (pd_status) {
        lv_obj_set_style_text_color(pd_status, lv_color_hex(COL_ERR), 0);
        lv_label_set_text(pd_status, "结果已被新操作覆盖");
      }
    } else if (st.done) {
      auto av = manager->action_view();
      pd_submitted = false;
      if (pd_status) {
        std::string text;
        uint32_t col;
        if (av.failed) {
          text = "失败: " + action_error_text(av);
          col = COL_ERR;
        } else {
          text = "已停止 (exit=" + std::to_string(av.exit_code) + ")";
          col = COL_SUCCESS;
        }
        lv_obj_set_style_text_color(pd_status, lv_color_hex(col), 0);
        lv_label_set_text(pd_status, text.c_str());
      }
    }
  }
  bool busy = st.busy || pd_submitted;
  bool dis = busy || d->state != DeviceState::connected;
  if (pd_stop_btn) {
    if (dis)
      lv_obj_add_state(pd_stop_btn, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(pd_stop_btn, LV_STATE_DISABLED);
  }
  if (pd_stop_lbl)
    lv_label_set_text(pd_stop_lbl, busy ? "执行中..." : "强制停止");
}

static void set_back_clicked(lv_event_t *) { show_actions(current_id); }
static void set_edit_clicked(lv_event_t *) {
  if (setting_index < 0 || setting_index >= kSettingPresetCount)
    return;
  if (manager->action_status().busy)
    return;
  const auto &p = kSettingPresets[setting_index];
  std::string cur = set_current_value;
  if (cur == "(已删除)" || cur == "(空)")
    cur.clear();
  open_setting_keypad(p.ns, p.key, cur, p.decimal);
}
static void set_delete_clicked(lv_event_t *) {
  if (setting_index < 0 || setting_index >= kSettingPresetCount)
    return;
  if (manager->action_status().busy)
    return;
  const auto &p = kSettingPresets[setting_index];
  std::string msg =
      "删除设置项?\n" + std::string(p.ns) + " " + std::string(p.key);
  open_confirm(ConfirmAction::SettingDelete, msg);
  confirm_ns = p.ns;
  confirm_key = p.key;
}
static void show_setting(int id, int index) {
  close_overlays();
  current_screen = Screen::Setting;
  current_id = id;
  reset_screen_refs();
  setting_index = index;
  set_current_value.clear();
  set_seq = 0;
  set_submitted = false;
  set_pending = SettingPending::None;
  set_pending_value.clear();
  auto devices = manager->snapshot();
  if (!find_device(devices, id) || index < 0 || index >= kSettingPresetCount) {
    show_list();
    return;
  }
  const auto &p = kSettingPresets[index];
  auto *s = make_screen();
  make_label(s, "设置项", &subtitle_font, 0xffffff, 260, 28);
  set_title = make_label(s, p.key, &body_font, 0xffffff, 320, 58);
  std::string ns = std::string("namespace · ") + p.ns;
  set_ns = make_label(s, ns.c_str(), &small_font, COL_MUTED, 320, 86);
  make_text_box(s, 320, 70, 112, &set_value, &subtitle_font, 0xffffff, 310,
                "当前值: 读取中...");
  make_text_box(s, 320, 70, 188, &set_status, &body_font, COL_MUTED, 310, "");
  set_edit_btn = make_button(s, "修改", 130, 52, set_edit_clicked);
  lv_obj_align(set_edit_btn, LV_ALIGN_TOP_MID, -72, 270);
  set_del_btn = make_button(s, "删除", 130, 52, set_delete_clicked);
  lv_obj_align(set_del_btn, LV_ALIGN_TOP_MID, 72, 270);
  auto *back = make_button(s, "返回", 160, 48, set_back_clicked);
  lv_obj_align(back, LV_ALIGN_TOP_MID, 0, 396);
  ActionRequest req;
  req.kind = ActionKind::SettingsGet;
  req.ns = p.ns;
  req.key = p.key;
  uint32_t seq = 0;
  if (manager->submit_action(req, &seq)) {
    set_seq = seq;
    set_submitted = true;
    set_pending = SettingPending::Get;
    if (set_status) {
      lv_obj_set_style_text_color(set_status, lv_color_hex(COL_MUTED), 0);
      lv_label_set_text(set_status, "读取中...");
    }
  } else if (set_status) {
    lv_obj_set_style_text_color(set_status, lv_color_hex(COL_ERR), 0);
    lv_label_set_text(set_status, "无法读取：未连接或忙碌");
  }
  replace(s);
  update_setting_screen();
}
static void update_setting_screen() {
  if (current_screen != Screen::Setting)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    show_list();
    return;
  }
  if (set_submitted) {
    auto st = manager->action_status();
    if (st.seq != set_seq) {
      set_submitted = false;
      set_pending = SettingPending::None;
      if (set_status) {
        lv_obj_set_style_text_color(set_status, lv_color_hex(COL_ERR), 0);
        lv_label_set_text(set_status, "结果已被新操作覆盖");
      }
    } else if (st.done) {
      auto av = manager->action_view();
      set_submitted = false;
      SettingPending pending = set_pending;
      set_pending = SettingPending::None;
      if (pending == SettingPending::Get) {
        if (av.failed) {
          if (set_value)
            lv_label_set_text(set_value, "当前值: ?");
          if (set_status) {
            std::string text = "读取失败: " + action_error_text(av);
            lv_obj_set_style_text_color(set_status, lv_color_hex(COL_ERR), 0);
            lv_label_set_text(set_status, text.c_str());
          }
        } else {
          set_current_value = av.text;
          if (set_value) {
            std::string text = "当前值: " +
                               (set_current_value.empty() ? std::string("(空)")
                                                          : set_current_value);
            lv_label_set_text(set_value, text.c_str());
          }
          if (set_status)
            lv_label_set_text(set_status, "");
        }
      } else if (pending == SettingPending::Put) {
        if (av.failed) {
          if (set_status) {
            std::string text = "修改失败: " + action_error_text(av);
            lv_obj_set_style_text_color(set_status, lv_color_hex(COL_ERR), 0);
            lv_label_set_text(set_status, text.c_str());
          }
        } else {
          set_current_value = set_pending_value;
          if (set_value) {
            std::string text = "当前值: " + set_current_value;
            lv_label_set_text(set_value, text.c_str());
          }
          if (set_status) {
            std::string text =
                "修改成功 (exit=" + std::to_string(av.exit_code) + ")";
            lv_obj_set_style_text_color(set_status, lv_color_hex(COL_SUCCESS),
                                        0);
            lv_label_set_text(set_status, text.c_str());
          }
        }
      } else if (pending == SettingPending::Delete) {
        if (av.failed) {
          if (set_status) {
            std::string text = "删除失败: " + action_error_text(av);
            lv_obj_set_style_text_color(set_status, lv_color_hex(COL_ERR), 0);
            lv_label_set_text(set_status, text.c_str());
          }
        } else {
          set_current_value = "(已删除)";
          if (set_value)
            lv_label_set_text(set_value, "当前值: (已删除)");
          if (set_status) {
            std::string text =
                "已删除 (exit=" + std::to_string(av.exit_code) + ")";
            lv_obj_set_style_text_color(set_status, lv_color_hex(COL_SUCCESS),
                                        0);
            lv_label_set_text(set_status, text.c_str());
          }
        }
      }
    }
  }
  bool dis = manager->action_status().busy || set_submitted ||
             d->state != DeviceState::connected;
  if (set_edit_btn) {
    if (dis)
      lv_obj_add_state(set_edit_btn, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(set_edit_btn, LV_STATE_DISABLED);
  }
  if (set_del_btn) {
    if (dis)
      lv_obj_add_state(set_del_btn, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(set_del_btn, LV_STATE_DISABLED);
  }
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
  close_overlays();
  current_screen = Screen::Shell;
  current_id = id;
  reset_screen_refs();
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
    lv_obj_align(pair_qr, LV_ALIGN_TOP_MID, 0, 46);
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
      lv_obj_align(pair_pwd, LV_ALIGN_TOP_MID, 0, 290);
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
  close_overlays();
  current_screen = Screen::Pair;
  current_id = -1;
  reset_screen_refs();
  auto *s = make_screen();
  make_label(s, "无线调试配对", &subtitle_font, 0xffffff, 260, 10);
  pair_qr = lv_canvas_create(s);
  lv_obj_set_size(pair_qr, kQrTargetPx, kQrTargetPx);
  lv_obj_align(pair_qr, LV_ALIGN_TOP_MID, 0, 46);
  pair_pwd = make_label(s, "P: ------", &body_font, COL_MUTED, 320, 290);
  make_text_box(s, 330, 62, 312, &pair_status, &small_font, COL_MUTED, 320,
                "等待手机扫码...");
  auto *row = lv_obj_create(s);
  lv_obj_set_size(row, 260, 48);
  lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 384);
  lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(row, 0, 0);
  lv_obj_set_style_pad_all(row, 0, 0);
  lv_obj_set_style_pad_column(row, 4, 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  make_button(row, "重新生成", 84, 48, pair_regenerate_clicked, nullptr,
              &small_font);
  make_button(row, "输入配对码", 84, 48, pair_code_clicked, nullptr,
              &small_font);
  make_button(row, "返回", 84, 48, pair_back_clicked, nullptr, &small_font);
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
      } else if (current_screen == Screen::Pair) {
        update_pair_screen();
      } else if (current_screen == Screen::Actions) {
        update_actions_screen();
      } else if (current_screen == Screen::DeviceInfo) {
        update_device_info_screen();
      } else if (current_screen == Screen::Packages) {
        update_packages_screen();
      } else if (current_screen == Screen::Package) {
        update_package_screen();
      } else {
        update_setting_screen();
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
