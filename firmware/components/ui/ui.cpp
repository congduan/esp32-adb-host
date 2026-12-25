#include "ui.h"
#include "adb_actions.h"
#include "adb_wifi.h"
#include "sync_protocol.h"
#include "app_log.h"
#include "app_settings.h"
#include "app_state.h"
#include "esp_log.h"
#include "esp_log_level.h"
#include "pairing_manager.h"
#include "qrcodegen.h"
#include "storage.h"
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
static lv_font_t body_font, small_font, subtitle_font, shell_font;
LV_FONT_DECLARE(lv_font_cjk_14);
LV_FONT_DECLARE(lv_font_cjk_16);
LV_FONT_DECLARE(lv_font_cjk_20);

// ---------- M4e design tokens (480x480 circular AMOLED) ----------
// The panel is a circle of radius 240 centered at (240, 240): the usable
// chord width at vertical offset dy is 2 * sqrt(240^2 - dy^2). The centered
// 320x320 square (x/y 80..400) stays inside the circle (chord at y=80/400 is
// ~358 px). The shared header band (y=46, 260 px wide) sits on a ~283 px
// chord; the shared back button (y=396..448, 210 px wide) on a ~240 px chord.
static constexpr int kScreenSize = 480;
static constexpr int kScreenCenter = 240;
static constexpr int kScreenRadius = 240;
static constexpr int kSafeSquare = 320;
static constexpr int kEdgeMargin = 8;
static constexpr int kHeaderY = 46;
static constexpr int kHeaderW = 260;
static constexpr int kBackY = 396;
static constexpr int kBackW = 210;
static constexpr int kBackH = 52;
static constexpr int kGapXs = 4;
static constexpr int kGapSm = 6;
static constexpr int kGapMd = 8;
static constexpr int kGapLg = 12;
static constexpr int kRadiusCard = 12;
static constexpr int kRadiusDot = 6;
static constexpr int kPadSm = 4;
static constexpr int kPadMd = 8;
static constexpr int kBtnH = 48;
static constexpr int kBtnH52 = 52;
static constexpr int kBtnH56 = 56;
static constexpr int kKeypadKeyH = 56;
static constexpr int kTouchMin = 48;
static constexpr int kPanelW = 310;
static constexpr int kRowW = 300;
static constexpr int kLabelW = 290;
static constexpr int kTextBoxW = 320;
static constexpr int kActionBtnW = 286;
static constexpr int kOverlayOpa = 235;
// List top row (pair + settings) and AppSettings screen widths/heights.
static constexpr int kListPairW = 200;
static constexpr int kListSettingsW = 150;
static constexpr int kListTopRowW = kListPairW + kGapMd + kListSettingsW;
static constexpr int kSettingsContW = kPanelW;
static constexpr int kSettingsContY = 80;
static constexpr int kSettingsContH = 308;  // y=80..388, 8px above back button
static constexpr int kSettingsRowW = kSettingsContW - 2 * kPadMd;
static constexpr int kSettingsEditW = 72;
static constexpr int kSettingsValueW = kSettingsRowW - kSettingsEditW -
                                       2 * kPadSm - kPadMd - kGapSm;
static constexpr int kSettingsLineH = 20;
static constexpr int kNameKeyW = 50;
static constexpr int kNameCols = 7;
static_assert(kScreenRadius * 2 == kScreenSize, "round screen geometry");
static_assert(kScreenCenter == kScreenRadius, "round screen center");
static_assert(kSafeSquare <= kScreenSize && kEdgeMargin > 0, "safe square");
static_assert(kBackH >= kTouchMin && kBtnH >= kTouchMin, "touch target");
static_assert(kListPairW >= kTouchMin && kListSettingsW >= kTouchMin,
              "list top row touch target");
static_assert(kSettingsEditW >= kTouchMin, "settings edit touch target");
static_assert(kSettingsContY + kSettingsContH <= kBackY - kGapMd,
              "settings container clears back button");
static_assert(kNameCols * kNameKeyW + (kNameCols - 1) * kGapXs == 374,
              "name pad grid width");
// Logs screen: 224 px viewport = 8 rows of 28 px, with 9 recycled mono label
// rows so a non-row-aligned scroll (9 spans at once) leaves no bottom gap; plus
// a fixed bottom row of two buttons (106x52 each, total span 220 px inside the
// ~239.5 px chord at y=448; see docs/m5a-notes.md).
static constexpr int kLogRowH = 28;
static constexpr int kLogsListRows = 8;
static constexpr int kLogRowSlots = kLogsListRows + 1;      // 9 rows for 8 visible
static constexpr int kLogsListY = 100;
static constexpr int kLogsListH = kLogsListRows * kLogRowH;  // 224, y=100..324
static constexpr int kLogsCountY = 336;
static constexpr int kLogsBtnW = 106;
static_assert(kLogsBtnW >= kTouchMin, "logs button touch target");
static_assert(kLogsListY + kLogsListH <= kBackY - kGapMd,
              "logs list clears bottom button row");
static_assert(kLogsCountY + 20 <= kBackY - kGapMd,
              "logs count clears bottom button row");

static constexpr uint32_t COL_PRIMARY = 0x4c8dff;
static constexpr uint32_t COL_SUCCESS = 0x34c759;
static constexpr uint32_t COL_WARN = 0xff9f0a;
static constexpr uint32_t COL_ERR = 0xff453a;
static constexpr uint32_t COL_MUTED = 0x9aa4b2;
static constexpr uint32_t COL_CARD = 0x1a2230;
static constexpr uint32_t COL_PANEL = 0x10141a;
static constexpr uint32_t COL_TEXT = 0xffffff;
static constexpr uint32_t COL_TEXT_SOFT = 0xe6edf3;
static constexpr uint32_t COL_DISABLED = 0x11151c;
static constexpr uint32_t COL_OFFLINE = 0x8e8e93;
static constexpr uint32_t COL_ACTION_BG = 0x263246;
static constexpr uint32_t COL_ACTION_BORDER = 0x3a4a63;
static constexpr uint32_t COL_DANGER_BG = 0x6e2020;

// Three text size tiers: small (14 px), body (16 px), title (20 px); the
// monospace shell font shares the 16 px tier.
static const lv_font_t *const FONT_SMALL = &small_font;
static const lv_font_t *const FONT_BODY = &body_font;
static const lv_font_t *const FONT_TITLE = &subtitle_font;
static const lv_font_t *const FONT_MONO = &shell_font;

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
  AppSettings,
  Files,
  PushList,
  AuthPrompt,
  Logs,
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
static lv_obj_t *dev_files_btn = nullptr;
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

enum class ConfirmAction {
  None,
  ForceStop,
  SettingDelete,
  ApApplySsid,
  ApApplyPassword,
  LogsClear
};
static lv_obj_t *confirm_overlay = nullptr;
static ConfirmAction confirm_action = ConfirmAction::None;
static std::string confirm_pkg;
static std::string confirm_ns;
static std::string confirm_key;
static std::string confirm_ap_ssid;
static std::string confirm_ap_pass;

// Application settings screen (fixed node count: 5 command rows).
static lv_obj_t *app_set_status = nullptr;
static lv_obj_t *app_set_ssid_lbl = nullptr;
static lv_obj_t *app_set_pass_lbl = nullptr;
static lv_obj_t *app_set_row_lbls[adb::kQuickCommandSlots] = {};
static std::string app_set_status_text;
static uint32_t app_set_status_color = COL_MUTED;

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
static constexpr int kPkgRowH = kBtnH + kGapXs;
static constexpr int kPkgRowBtnH = kBtnH;
static lv_obj_t *pkg_rows[kPkgRowSlots] = {};
static lv_obj_t *pkg_row_lbls[kPkgRowSlots] = {};
static int pkg_row_idx[kPkgRowSlots] = {};
static uint32_t pkg_seq = 0;
static bool pkg_submitted = false;
static bool pkg_done = false;
static bool pkg_truncated = false;
// False on devices without shell_v2, where the exit status is unknown and an
// empty package list may hide a failed command whose error text was filtered.
static bool pkg_exit_known = true;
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
static constexpr int kQrTargetPx = 205;
static constexpr int kQrMaxPx = 300;
static constexpr int kQrMaxVersion = 10;
static constexpr int kQrY = 74;

static lv_obj_t *shell_title = nullptr;
static lv_obj_t *shell_dev_lbl = nullptr;
static lv_obj_t *shell_out_cont = nullptr;
static lv_obj_t *shell_out_lbl = nullptr;
static lv_obj_t *shell_status = nullptr;
static std::string shell_status_text;
static std::vector<lv_obj_t *> preset_btns;
static std::string shell_log;
static uint32_t shell_last_seq = 0;
static bool shell_was_busy = false;

// Shared character keypad overlay for filenames, AP credentials and commands.
enum class NamePadMode { RemoteFile, ApSsid, ApPassword, QuickCommand };
static lv_obj_t *name_pad = nullptr;
static lv_obj_t *name_input_lbl = nullptr;
static lv_obj_t *name_grid = nullptr;
static lv_obj_t *name_mode_lbl = nullptr;
static std::string name_input;
static bool name_shift = false;
static bool name_symbols = false;
static NamePadMode name_pad_mode = NamePadMode::RemoteFile;
static size_t name_pad_max_len = 64;
static int name_pad_slot = -1;

// First-time authorization prompt screen.
static lv_obj_t *auth_name = nullptr;
static lv_obj_t *auth_fp = nullptr;
static lv_obj_t *auth_countdown = nullptr;
static lv_obj_t *auth_status = nullptr;
static lv_obj_t *auth_button = nullptr;
static lv_obj_t *auth_button_lbl = nullptr;
static int auth_seconds_shown = -1;
static bool auth_failed = false;
static uint32_t auth_prompt_seq = 0;
static std::string auth_status_text;
static std::string auth_button_text;

// Files screen.
static lv_obj_t *files_tf_lbl = nullptr;
static lv_obj_t *files_bar = nullptr;
static lv_obj_t *files_prog_lbl = nullptr;
static lv_obj_t *files_status_lbl = nullptr;
static lv_obj_t *files_pull_btn = nullptr;
static lv_obj_t *files_push_btn = nullptr;
static lv_obj_t *files_cancel_btn = nullptr;
static lv_obj_t *files_cancel_lbl = nullptr;
static lv_obj_t *files_back_btn = nullptr;
static uint32_t files_seen_seq = 0;
static uint32_t files_target_seq = 0;
static bool files_busy_cached = false;
static bool files_cancelling = false;
static std::string files_status_text;
static uint32_t files_status_color = COL_MUTED;
static std::string files_tf_text;
static std::string files_prog_text;
static StorageState files_tf_state = StorageState::NotStarted;
static uint64_t files_free_bytes = 0;
static bool files_free_valid = false;

// Push local-file list screen (virtualized, 8 recycled rows).
static lv_obj_t *push_sub = nullptr;
static lv_obj_t *push_list = nullptr;
static lv_obj_t *push_spacer = nullptr;
static lv_obj_t *push_empty = nullptr;
static constexpr int kPushRowSlots = 8;
static constexpr int kPushRowH = kBtnH + kGapXs;
static constexpr int kPushRowBtnH = kBtnH;
static lv_obj_t *push_rows[kPushRowSlots] = {};
static lv_obj_t *push_row_lbls[kPushRowSlots] = {};
static int push_row_idx[kPushRowSlots] = {};
static std::vector<StorageFile> push_items;

// Logs screen (virtualized: 9 recycled label rows, no per-line widgets).
static lv_obj_t *logs_list = nullptr;
static lv_obj_t *logs_spacer = nullptr;
static lv_obj_t *logs_empty = nullptr;
static lv_obj_t *logs_count = nullptr;
static lv_obj_t *logs_row_lbls[kLogRowSlots] = {};
static uint64_t logs_shown_gen = ~0ULL;
static bool logs_scroll_pending = true;
static int logs_bound_first = -1;
static uint64_t logs_bound_gen = ~0ULL;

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
  lv_obj_set_style_text_color(s, lv_color_hex(COL_TEXT), 0);
  lv_obj_set_style_text_font(s, FONT_BODY, 0);
  lv_obj_remove_flag(s, LV_OBJ_FLAG_SCROLLABLE);
  return s;
}
static void style_plain_box(lv_obj_t *o) {
  lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
}
static void style_card_box(lv_obj_t *o, uint32_t bg, int radius) {
  lv_obj_set_style_bg_color(o, lv_color_hex(bg), 0);
  lv_obj_set_style_radius(o, radius, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_OFF);
}
static void style_action_button(lv_obj_t *b) {
  lv_obj_set_style_bg_color(b, lv_color_hex(COL_ACTION_BG), 0);
  lv_obj_set_style_border_width(b, 1, 0);
  lv_obj_set_style_border_color(b, lv_color_hex(COL_ACTION_BORDER), 0);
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
  lv_obj_set_style_radius(b, kRadiusCard, 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(COL_CARD), 0);
  lv_obj_set_style_bg_color(b, lv_color_hex(COL_PRIMARY), LV_STATE_PRESSED);
  lv_obj_set_style_bg_color(b, lv_color_hex(COL_DISABLED), LV_STATE_DISABLED);
  lv_obj_set_style_pad_all(b, kPadSm, 0);
  auto *l = lv_label_create(b);
  lv_label_set_text(l, text);
  lv_obj_set_style_text_font(l, font ? font : FONT_BODY, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(COL_TEXT), 0);
  if (wrap) {
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(l, w - 2 * kGapSm);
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
  style_plain_box(box);
  lv_obj_set_scroll_dir(box, LV_DIR_VER);
  auto *l = make_flex_label(box, text ? text : "", font, color, label_w);
  lv_obj_align(l, LV_ALIGN_TOP_MID, 0, 0);
  if (label_out)
    *label_out = l;
  return box;
}
static lv_obj_t *make_header(lv_obj_t *parent, const char *text) {
  return make_label(parent, text, FONT_TITLE, COL_TEXT, kHeaderW, kHeaderY);
}
static lv_obj_t *make_back_button(lv_obj_t *parent, lv_event_cb_t cb) {
  auto *b = make_button(parent, "返回", kBackW, kBackH, cb, nullptr, FONT_BODY);
  lv_obj_align(b, LV_ALIGN_TOP_MID, 0, kBackY);
  return b;
}
static lv_obj_t *make_overlay(lv_event_cb_t bg_cb) {
  auto *o = lv_obj_create(lv_screen_active());
  lv_obj_set_size(o, kScreenSize, kScreenSize);
  lv_obj_align(o, LV_ALIGN_CENTER, 0, 0);
  lv_obj_set_style_bg_color(o, lv_color_black(), 0);
  lv_obj_set_style_bg_opa(o, kOverlayOpa, 0);
  lv_obj_set_style_border_width(o, 0, 0);
  lv_obj_set_style_radius(o, 0, 0);
  lv_obj_set_style_pad_all(o, 0, 0);
  lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(o, bg_cb, LV_EVENT_CLICKED, nullptr);
  return o;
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
    return COL_OFFLINE;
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
    return COL_OFFLINE;
  }
  return COL_OFFLINE;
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
static void close_name_pad() {
  if (name_pad) {
    lv_obj_delete_async(name_pad);
    name_pad = nullptr;
  }
  name_input_lbl = nullptr;
  name_grid = nullptr;
  name_mode_lbl = nullptr;
  name_input.clear();
  name_shift = false;
  name_symbols = false;
  name_pad_mode = NamePadMode::RemoteFile;
  name_pad_max_len = 64;
  name_pad_slot = -1;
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
  confirm_ap_ssid.clear();
  confirm_ap_pass.clear();
}
static void close_overlays() {
  close_keypad();
  close_name_pad();
  close_confirm();
}
static void reset_screen_refs() {
  dev_name = dev_sub = dev_status = dev_fp = nullptr;
  dev_connect_btn = dev_connect_lbl = dev_shell_btn = nullptr;
  dev_port_btn = dev_port_lbl = nullptr;
  dev_actions_btn = nullptr;
  dev_files_btn = nullptr;
  dev_info_box = nullptr;
  shell_title = shell_dev_lbl = shell_out_cont = shell_out_lbl = nullptr;
  shell_status = nullptr;
  shell_status_text.clear();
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
  auth_name = auth_fp = auth_countdown = auth_status = nullptr;
  auth_button = auth_button_lbl = nullptr;
  auth_seconds_shown = -1;
  auth_failed = false;
  auth_prompt_seq = 0;
  auth_status_text.clear();
  auth_button_text.clear();
  files_tf_lbl = files_bar = files_prog_lbl = files_status_lbl = nullptr;
  files_pull_btn = files_push_btn = files_cancel_btn = nullptr;
  files_cancel_lbl = files_back_btn = nullptr;
  files_prog_text.clear();
  files_tf_text.clear();
  push_sub = push_list = push_spacer = push_empty = nullptr;
  for (int i = 0; i < kPushRowSlots; ++i) {
    push_rows[i] = nullptr;
    push_row_lbls[i] = nullptr;
    push_row_idx[i] = -1;
  }
  app_set_status = app_set_ssid_lbl = app_set_pass_lbl = nullptr;
  for (size_t i = 0; i < adb::kQuickCommandSlots; ++i)
    app_set_row_lbls[i] = nullptr;
  app_set_status_text.clear();
  app_set_status_color = COL_MUTED;
  logs_list = logs_spacer = logs_empty = logs_count = nullptr;
  for (int i = 0; i < kLogRowSlots; ++i)
    logs_row_lbls[i] = nullptr;
  logs_shown_gen = ~0ULL;
  logs_scroll_pending = true;
  logs_bound_first = -1;
  logs_bound_gen = ~0ULL;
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
static void show_app_settings();
static void set_app_settings_status(const std::string &text, uint32_t color);
static void update_app_settings_ui();
static void show_files(int id, bool show_latest = false);
static void show_push_list(int id);
static void show_auth_prompt(int id);
static void show_logs();
static void update_logs_screen();
static void update_auth_prompt_screen();
static void update_actions_screen();
static void update_device_info_screen();
static void update_packages_screen();
static void update_package_screen();
static void update_setting_screen();
static void update_files_screen();

static void card_clicked(lv_event_t *e) {
  int id = int(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  show_device(id);
}
static void refresh_clicked(lv_event_t *) {
  manager->scan();
  show_list();
}
static void pair_clicked(lv_event_t *) { show_pair(); }
static void app_settings_clicked(lv_event_t *) { show_app_settings(); }
static void show_list() {
  close_overlays();
  current_screen = Screen::List;
  current_id = -1;
  reset_screen_refs();
  auto *s = make_screen();
  make_header(s, "ADB 设备");
  auto *top_row = lv_obj_create(s);
  lv_obj_set_size(top_row, kListTopRowW, kBtnH);
  lv_obj_align(top_row, LV_ALIGN_TOP_MID, 0, 96);
  style_plain_box(top_row);
  lv_obj_set_style_pad_column(top_row, kGapMd, 0);
  lv_obj_set_flex_flow(top_row, LV_FLEX_FLOW_ROW);
  lv_obj_remove_flag(top_row, LV_OBJ_FLAG_SCROLLABLE);
  make_button(top_row, "配对新设备", kListPairW, kBtnH, pair_clicked);
  make_button(top_row, "设置", kListSettingsW, kBtnH, app_settings_clicked);
  auto *list = lv_obj_create(s);
  lv_obj_set_size(list, 280, 164);
  lv_obj_align(list, LV_ALIGN_TOP_MID, 0, 152);
  style_plain_box(list);
  lv_obj_set_style_pad_row(list, kGapSm, 0);
  lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(list, LV_DIR_VER);
  auto devices = manager->snapshot();
  if (devices.empty()) {
    auto *l = lv_label_create(list);
    std::string hint = "手机连接热点 " + app_settings.ap_ssid() + "\n后在这里出现";
    lv_label_set_text(l, hint.c_str());
    lv_obj_set_style_text_font(l, FONT_BODY, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(COL_MUTED), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, 260);
    lv_obj_set_style_pad_top(l, 64, 0);
  } else {
    for (auto &d : devices) {
      auto *card = lv_button_create(list);
      lv_obj_set_size(card, 276, 60);
      style_card_box(card, COL_CARD, kRadiusCard);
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
      lv_obj_set_style_text_font(l, FONT_BODY, 0);
      lv_obj_set_style_text_color(l, lv_color_hex(COL_TEXT), 0);
      lv_obj_set_width(l, 224);
      lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
      lv_obj_align(l, LV_ALIGN_LEFT_MID, kGapLg, 0);
      auto *dot = lv_obj_create(card);
      lv_obj_set_size(dot, 12, 12);
      lv_obj_set_style_radius(dot, kRadiusDot, 0);
      lv_obj_set_style_border_width(dot, 0, 0);
      lv_obj_set_style_pad_all(dot, 0, 0);
      lv_obj_set_style_bg_color(dot, lv_color_hex(state_color(d)), 0);
      lv_obj_align(dot, LV_ALIGN_RIGHT_MID, -kGapLg, 0);
      lv_obj_remove_flag(dot, LV_OBJ_FLAG_SCROLLABLE);
      lv_obj_remove_flag(dot, LV_OBJ_FLAG_CLICKABLE);
      lv_obj_add_event_cb(card, card_clicked, LV_EVENT_CLICKED,
                          reinterpret_cast<void *>(intptr_t(d.id)));
    }
  }
  auto *refresh = make_button(s, "刷新", 180, kBtnH, refresh_clicked);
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
  keypad_mode = mode;
  keypad_decimal = decimal;
  keypad_input = initial;
  bool value_mode = mode == KeypadMode::SettingValue;
  keypad = make_overlay(keypad_bg_cb);
  make_label(keypad, title, FONT_BODY, COL_TEXT, 300, 66);
  keypad_input_lbl =
      make_label(keypad, keypad_input.c_str(),
                 value_mode ? FONT_BODY : FONT_TITLE, COL_TEXT, 340, 88);
  auto *grid = lv_obj_create(keypad);
  lv_obj_set_size(grid, value_mode ? 274 : 204, value_mode ? 180 : 242);
  lv_obj_align(grid, LV_ALIGN_TOP_MID, 0, 116);
  style_plain_box(grid);
  lv_obj_set_style_pad_row(grid, kGapSm, 0);
  lv_obj_set_style_pad_column(grid, kGapSm, 0);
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
    const lv_font_t *f = (i < 10) ? FONT_TITLE : FONT_BODY;
    auto *b = make_button(grid, label, 64, kKeypadKeyH, keypad_cb,
                          reinterpret_cast<void *>(val), f);
    (void)b;
  }
  if (value_mode) {
    auto *confirm = make_button(keypad, "确认", 120, kBtnH, keypad_cb,
                                reinterpret_cast<void *>(intptr_t(-2)));
    lv_obj_align(confirm, LV_ALIGN_TOP_MID, 0, 306);
  }
  auto *cancel = make_button(keypad, "取消", 90, kBtnH, keypad_cb,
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
    lv_obj_set_style_text_color(keypad_input_lbl, lv_color_hex(COL_TEXT), 0);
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
  std::string ap_ssid = confirm_ap_ssid;
  std::string ap_pass = confirm_ap_pass;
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
  } else if (act == ConfirmAction::ApApplySsid ||
             act == ConfirmAction::ApApplyPassword) {
    if (current_screen != Screen::AppSettings)
      return;
    std::string old_ssid = app_settings.ap_ssid();
    std::string old_pass = app_settings.ap_password();
    std::string new_ssid =
        (act == ConfirmAction::ApApplySsid) ? ap_ssid : old_ssid;
    std::string new_pass =
        (act == ConfirmAction::ApApplyPassword) ? ap_pass : old_pass;
    // Apply to WiFi first so a failed reconfiguration never touches NVS.
    if (!wifi_apply_ap_config(new_ssid, new_pass)) {
      ESP_LOGW("ui", "AP apply failed, config unchanged");
      set_app_settings_status("热点应用失败，配置未变更", COL_ERR);
      return;
    }
    bool saved = (act == ConfirmAction::ApApplySsid)
                     ? app_settings.set_ap_ssid(new_ssid)
                     : app_settings.set_ap_password(new_pass);
    if (!saved) {
      bool rolled_back = wifi_apply_ap_config(old_ssid, old_pass);
      ESP_LOGE("ui", "AP config NVS save failed (rolled_back=%d)",
               rolled_back ? 1 : 0);
      set_app_settings_status(rolled_back
                                  ? "保存失败（NVS 写入错误），已回滚热点"
                                  : "保存失败（NVS 写入错误），热点回滚失败",
                              COL_ERR);
      return;
    }
    set_app_settings_status("热点配置已保存并生效", COL_SUCCESS);
    update_app_settings_ui();
  } else if (act == ConfirmAction::LogsClear) {
    if (current_screen != Screen::Logs)
      return;
    app_log_clear();
    logs_shown_gen = ~0ULL;
    logs_scroll_pending = true;
    logs_bound_first = -1;
    logs_bound_gen = ~0ULL;
    update_logs_screen();
  }
}
static void open_confirm(ConfirmAction act, const std::string &msg) {
  close_confirm();
  confirm_action = act;
  confirm_overlay = make_overlay(confirm_bg_cb);
  make_text_box(confirm_overlay, kTextBoxW, 140, 100, nullptr, FONT_BODY,
                COL_TEXT, kTextBoxW, msg.c_str());
  auto *yes = make_button(confirm_overlay, "确认", 130, kBtnH52, confirm_yes_cb);
  lv_obj_align(yes, LV_ALIGN_TOP_MID, -72, 280);
  auto *no = make_button(confirm_overlay, "取消", 130, kBtnH52, confirm_no_cb);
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
  auto prompt = manager->auth_prompt();
  if (prompt.pending && prompt.device_id == current_id) {
    show_auth_prompt(current_id);
    return;
  }
  if (dev_name)
    lv_label_set_text(dev_name, d->name.c_str());
  if (dev_sub)
    lv_label_set_text(dev_sub, (d->transport + " · " + d->endpoint).c_str());
  if (dev_status) {
    lv_label_set_text(dev_status, status_text(*d).c_str());
    uint32_t col = COL_TEXT;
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
  if (dev_files_btn) {
    if (d->state == DeviceState::connected)
      lv_obj_remove_state(dev_files_btn, LV_STATE_DISABLED);
    else
      lv_obj_add_state(dev_files_btn, LV_STATE_DISABLED);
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
static void files_clicked(lv_event_t *) {
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (d && d->state == DeviceState::connected)
    show_files(current_id);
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
  dev_name = make_label(s, d->name.c_str(), FONT_TITLE, COL_TEXT, kHeaderW,
                        kHeaderY);
  lv_label_set_long_mode(dev_name, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(dev_name, 24);
  dev_sub = make_label(s, (d->transport + " · " + d->endpoint).c_str(),
                       FONT_BODY, COL_MUTED, 300, 74);
  dev_info_box = lv_obj_create(s);
  lv_obj_set_size(dev_info_box, kPanelW, 76);
  lv_obj_align(dev_info_box, LV_ALIGN_TOP_MID, 0, 100);
  style_plain_box(dev_info_box);
  lv_obj_set_style_pad_row(dev_info_box, 2, 0);
  lv_obj_set_flex_flow(dev_info_box, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(dev_info_box, LV_DIR_VER);
  dev_status = make_flex_label(dev_info_box, "", FONT_BODY, COL_TEXT, kRowW);
  dev_fp = make_flex_label(dev_info_box, "", FONT_SMALL, COL_MUTED, kRowW);
  int y1 = 178, y2 = 230, y3 = 282;
  if (!d->usb) {
    dev_port_btn = make_button(s, "端口 5555", 148, kBtnH, port_clicked);
    lv_obj_align(dev_port_btn, LV_ALIGN_TOP_MID, -78, y1);
    dev_port_lbl = lv_obj_get_child(dev_port_btn, 0);
    dev_connect_btn = make_button(s, "连接", 148, kBtnH, connect_clicked,
                                  nullptr, FONT_BODY, &dev_connect_lbl);
    lv_obj_align(dev_connect_btn, LV_ALIGN_TOP_MID, 78, y1);
  } else {
    dev_connect_btn = make_button(s, "连接", 210, kBtnH, connect_clicked,
                                  nullptr, FONT_BODY, &dev_connect_lbl);
    lv_obj_align(dev_connect_btn, LV_ALIGN_TOP_MID, 0, y1);
  }
  dev_shell_btn = make_button(s, "Shell", 148, kBtnH, shell_clicked);
  lv_obj_align(dev_shell_btn, LV_ALIGN_TOP_MID, -78, y2);
  dev_actions_btn = make_button(s, "快捷操作", 148, kBtnH, actions_clicked);
  lv_obj_align(dev_actions_btn, LV_ALIGN_TOP_MID, 78, y2);
  dev_files_btn = make_button(s, "文件传输", 210, kBtnH, files_clicked);
  lv_obj_align(dev_files_btn, LV_ALIGN_TOP_MID, 0, y3);
  make_back_button(s, back_clicked);
  replace(s);
  update_device_screen();
}

// ---------- Quick actions screens ----------
static const char *kExitUnknownText = "退出码未知（设备不支持 shell_v2）";
static std::string action_error_text(const ActionView &av) {
  std::string e = av.error;
  if (av.exit_known) {
    if (e.empty()) {
      if (av.exit_code != 0)
        e = "exit " + std::to_string(av.exit_code);
      return e;
    }
    if (av.exit_code != 0) {
      std::string exit_text = "exit " + std::to_string(av.exit_code);
      if (e != exit_text)
        e += " (exit=" + std::to_string(av.exit_code) + ")";
    }
    return e;
  }
  // Transport errors, timeouts and disconnects also leave exit_known false;
  // never append a shell_v2 conclusion to those errors.
  return e.empty() ? "操作失败" : e;
}
// Plain "shell:" merges stderr into stdout and gives no exit status. Include a
// bounded excerpt of device output so an error message is not swallowed.
static std::string action_unknown_text(const ActionView &av,
                                       const char *neutral) {
  static constexpr size_t kMaxExcerpt = 120;
  std::string text = neutral;
  std::string excerpt;
  // Copy whole UTF-8 code points only: a truncated lead/continuation sequence
  // would leave invalid bytes for the label renderer.
  size_t i = 0;
  while (i < av.text.size()) {
    const unsigned char c = static_cast<unsigned char>(av.text[i]);
    size_t n = 0;
    if (c < 0x80)
      n = 1;
    else if (c >= 0xC2 && c <= 0xDF)
      n = 2;
    else if (c >= 0xE0 && c <= 0xEF)
      n = 3;
    else if (c >= 0xF0 && c <= 0xF4)
      n = 4;
    if (n == 0) { // stray continuation byte or invalid lead byte
      ++i;
      continue;
    }
    if (i + n > av.text.size())
      break; // truncated tail: stop instead of emitting a partial character
    bool valid = true;
    for (size_t k = 1; k < n; ++k) {
      if ((static_cast<unsigned char>(av.text[i + k]) & 0xC0) != 0x80) {
        valid = false;
        break;
      }
    }
    if (!valid) {
      ++i;
      continue;
    }
    if (excerpt.size() + n > kMaxExcerpt)
      break;
    for (size_t k = 0; k < n; ++k) {
      const unsigned char cc =
          static_cast<unsigned char>(av.text[i + k]);
      excerpt.push_back((cc == '\r' || cc == '\n') ? ' '
                                                   : static_cast<char>(cc));
    }
    i += n;
  }
  if (!excerpt.empty())
    text += "：" + excerpt;
  return text;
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
  make_header(s, "快捷操作");
  act_dev_lbl = make_label(s, d->name.c_str(), FONT_BODY, COL_MUTED, 320, 74);
  lv_label_set_long_mode(act_dev_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(act_dev_lbl, 24);
  auto *scroll = lv_obj_create(s);
  lv_obj_set_size(scroll, kPanelW, 276);
  lv_obj_align(scroll, LV_ALIGN_TOP_MID, 0, 104);
  style_plain_box(scroll);
  lv_obj_set_style_pad_row(scroll, kGapSm, 0);
  lv_obj_set_flex_flow(scroll, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(scroll, LV_DIR_VER);
  auto add_card = [&](int h) -> lv_obj_t * {
    auto *c = lv_obj_create(scroll);
    lv_obj_set_size(c, kRowW, h);
    style_card_box(c, COL_CARD, kRadiusCard);
    lv_obj_set_style_pad_all(c, kGapSm, 0);
    lv_obj_set_style_pad_row(c, kGapXs, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_remove_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    return c;
  };
  auto *c1 = add_card(84);
  make_flex_label(c1, "设备信息", FONT_SMALL, COL_MUTED, kActionBtnW);
  auto *info_btn =
      make_button(c1, "查看设备信息", kActionBtnW, kBtnH52, act_info_clicked);
  style_action_button(info_btn);
  act_buttons.push_back(info_btn);
  auto *c2 = add_card(84);
  make_flex_label(c2, "应用", FONT_SMALL, COL_MUTED, kActionBtnW);
  auto *pkg_btn =
      make_button(c2, "应用包列表", kActionBtnW, kBtnH52, act_packages_clicked);
  style_action_button(pkg_btn);
  act_buttons.push_back(pkg_btn);
  auto *c3 = add_card(310);
  make_flex_label(c3, "设置项", FONT_SMALL, COL_MUTED, kActionBtnW);
  for (int i = 0; i < kSettingPresetCount; ++i) {
    const auto &p = kSettingPresets[i];
    std::string text = std::string(p.label) + " · " + p.key + "\n" + p.ns;
    auto *b = make_button(c3, text.c_str(), kActionBtnW, kBtnH52,
                          act_preset_clicked,
                          reinterpret_cast<void *>(intptr_t(i)), FONT_SMALL,
                          nullptr, true);
    style_action_button(b);
    act_buttons.push_back(b);
  }
  make_back_button(s, act_back_clicked);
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
  make_header(s, "设备信息");
  info_cont = lv_obj_create(s);
  lv_obj_set_size(info_cont, kPanelW, 300);
  lv_obj_align(info_cont, LV_ALIGN_TOP_MID, 0, 80);
  style_card_box(info_cont, COL_PANEL, kRadiusCard);
  lv_obj_set_style_pad_all(info_cont, kPadMd, 0);
  lv_obj_set_style_pad_row(info_cont, kPadMd, 0);
  lv_obj_set_flex_flow(info_cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(info_cont, LV_DIR_VER);
  make_flex_label(info_cont, "读取中...", FONT_BODY, COL_MUTED, kLabelW);
  make_back_button(s, info_back_clicked);
  ActionRequest req;
  req.kind = ActionKind::DeviceInfo;
  uint32_t seq = 0;
  if (manager->submit_action(req, &seq)) {
    info_seq = seq;
    info_submitted = true;
  } else {
    lv_obj_clean(info_cont);
    make_flex_label(info_cont, "无法读取：未连接或忙碌", FONT_BODY, COL_ERR,
                    kLabelW);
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
      make_flex_label(info_cont, "结果已被新操作覆盖", FONT_BODY, COL_ERR,
                      kLabelW);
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
    make_flex_label(info_cont, text.c_str(), FONT_BODY, COL_ERR, kLabelW);
    return;
  }
  for (const auto &p : av.pairs) {
    std::string line = p.first + ": " + (p.second.empty() ? "(空)" : p.second);
    auto *l = make_flex_label(info_cont, line.c_str(), FONT_BODY, COL_TEXT,
                              kLabelW);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
  }
  if (av.failed) {
    std::string e = action_error_text(av);
    if (!e.empty())
      make_flex_label(info_cont, e.c_str(), FONT_SMALL, COL_ERR, kLabelW);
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
    pkg_exit_known = true;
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
  make_header(s, "应用包");
  pkg_count = make_label(s, "读取中...", FONT_SMALL, COL_MUTED, 320, 74);
  pkg_list = lv_obj_create(s);
  lv_obj_set_size(pkg_list, kRowW, 256);
  lv_obj_align(pkg_list, LV_ALIGN_TOP_MID, 0, 100);
  style_plain_box(pkg_list);
  lv_obj_set_scroll_dir(pkg_list, LV_DIR_VER);
  lv_obj_add_flag(pkg_list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(pkg_list, pkg_scroll_cb, LV_EVENT_SCROLL, nullptr);
  pkg_spacer = lv_obj_create(pkg_list);
  lv_obj_set_size(pkg_spacer, 1, 0);
  style_plain_box(pkg_spacer);
  lv_obj_remove_flag(pkg_spacer, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(pkg_spacer, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(pkg_spacer, 0, 0);
  for (int i = 0; i < kPkgRowSlots; ++i) {
    auto *btn = make_button(pkg_list, "", kRowW, kPkgRowBtnH, pkg_item_clicked,
                            nullptr, FONT_SMALL, nullptr, true);
    lv_obj_set_user_data(btn, reinterpret_cast<void *>(intptr_t(i)));
    lv_obj_set_pos(btn, 0, i * kPkgRowH);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
    pkg_rows[i] = btn;
    pkg_row_lbls[i] = lv_obj_get_child(btn, 0);
    pkg_row_idx[i] = -1;
  }
  pkg_empty = make_flex_label(pkg_list, "", FONT_BODY, COL_MUTED, kLabelW);
  lv_obj_align(pkg_empty, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_add_flag(pkg_empty, LV_OBJ_FLAG_HIDDEN);
  make_back_button(s, pkg_back_clicked);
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
        lv_label_set_text(pkg_empty, pkg_exit_known ? "(无应用)"
                                                    : "(无应用，退出码未知)");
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
      if (!pkg_exit_known)
        text += "（退出码未知）";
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
    pkg_exit_known = true;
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
  pkg_exit_known = av.exit_known;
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
  make_header(s, "包操作");
  make_text_box(s, kTextBoxW, 76, 76, &pd_name, FONT_BODY, COL_TEXT, 310,
                pkg.c_str());
  pd_stop_btn = make_button(s, "强制停止", 240, kBtnH56, pd_stop_clicked,
                            nullptr, FONT_BODY, &pd_stop_lbl);
  lv_obj_align(pd_stop_btn, LV_ALIGN_TOP_MID, 0, 160);
  lv_obj_set_style_bg_color(pd_stop_btn, lv_color_hex(COL_DANGER_BG), 0);
  lv_obj_set_style_bg_color(pd_stop_btn, lv_color_hex(COL_ERR),
                            LV_STATE_PRESSED);
  make_text_box(s, kTextBoxW, 130, 244, &pd_status, FONT_BODY, COL_MUTED, 310,
                "尚未执行");
  make_back_button(s, pd_back_clicked);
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
        } else if (av.exit_known) {
          text = "已停止 (exit=" + std::to_string(av.exit_code) + ")";
          col = COL_SUCCESS;
        } else {
          text = action_unknown_text(av, "命令已发送（退出码未知）");
          col = COL_WARN;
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
  make_header(s, "设置项");
  set_title = make_label(s, p.key, FONT_BODY, COL_TEXT, 320, 74);
  std::string ns = std::string("namespace · ") + p.ns;
  set_ns = make_label(s, ns.c_str(), FONT_SMALL, COL_MUTED, 320, 98);
  make_text_box(s, kTextBoxW, 70, 122, &set_value, FONT_TITLE, COL_TEXT, 310,
                "当前值: 读取中...");
  make_text_box(s, kTextBoxW, 70, 198, &set_status, FONT_BODY, COL_MUTED, 310,
                "");
  set_edit_btn = make_button(s, "修改", 130, kBtnH52, set_edit_clicked);
  lv_obj_align(set_edit_btn, LV_ALIGN_TOP_MID, -72, 278);
  set_del_btn = make_button(s, "删除", 130, kBtnH52, set_delete_clicked);
  lv_obj_align(set_del_btn, LV_ALIGN_TOP_MID, 72, 278);
  make_back_button(s, set_back_clicked);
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
        } else if (av.exit_known) {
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
        } else {
          // Plain shell gives no exit status: keep the cached value and ask
          // the user to re-read instead of claiming success.
          if (set_value)
            lv_label_set_text(set_value, "当前值: 待确认（请重新读取）");
          if (set_status) {
            std::string text =
                action_unknown_text(av, "命令已发送（退出码未知，请重新读取）");
            lv_obj_set_style_text_color(set_status, lv_color_hex(COL_WARN), 0);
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
        } else if (av.exit_known) {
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
        } else {
          if (set_value)
            lv_label_set_text(set_value, "当前值: 待确认（请重新读取）");
          if (set_status) {
            std::string text =
                action_unknown_text(av, "命令已发送（退出码未知，请重新读取）");
            lv_obj_set_style_text_color(set_status, lv_color_hex(COL_WARN), 0);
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

// ---------- Authorization prompt screen ----------
static void auth_button_clicked(lv_event_t *) {
  if (current_screen != Screen::AuthPrompt)
    return;
  if (auth_failed) {
    show_device(current_id);
    return;
  }
  if (manager)
    manager->disconnect();
  show_device(current_id);
}
static std::string auth_fingerprint_text() {
  auto k = manager->key_info();
  if (k.ready && k.fingerprint.size() >= 8)
    return "公钥指纹 " + k.fingerprint.substr(0, 8) + "\n" +
           k.fingerprint.substr(8);
  return "公钥指纹 生成中...";
}
static void update_auth_prompt_screen() {
  if (current_screen != Screen::AuthPrompt)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    show_list();
    return;
  }
  if (d->state == DeviceState::connected) {
    show_device(current_id);
    return;
  }
  auto prompt = manager->auth_prompt();
  if (prompt.seq != auth_prompt_seq) {
    auth_prompt_seq = prompt.seq;
    auth_seconds_shown = -1;
    auth_failed = false;
    if (auth_name)
      lv_label_set_text(auth_name, d->name.c_str());
    if (auth_fp) {
      std::string fp = auth_fingerprint_text();
      lv_label_set_text(auth_fp, fp.c_str());
    }
    if (auth_countdown)
      lv_obj_remove_flag(auth_countdown, LV_OBJ_FLAG_HIDDEN);
    auth_status_text.clear();
    if (auth_status)
      lv_label_set_text(auth_status, "");
  }
  if (d->lost || d->state == DeviceState::error ||
      d->state == DeviceState::disconnected) {
    if (!auth_failed) {
      auth_failed = true;
      std::string reason;
      if (d->lost)
        reason = "设备已丢失";
      else
        reason = d->reason.empty() ? std::string("连接失败") : d->reason;
      if (auth_countdown)
        lv_obj_add_flag(auth_countdown, LV_OBJ_FLAG_HIDDEN);
      auth_status_text = reason;
      if (auth_status) {
        lv_obj_set_style_text_color(auth_status, lv_color_hex(COL_ERR), 0);
        lv_label_set_text(auth_status, reason.c_str());
      }
      auth_button_text = "返回";
      if (auth_button_lbl)
        lv_label_set_text(auth_button_lbl, "返回");
    }
    if (auth_button)
      lv_obj_remove_state(auth_button, LV_STATE_DISABLED);
    return;
  }
  bool pending = prompt.pending && prompt.device_id == current_id;
  if (pending) {
    if (auth_failed) {
      auth_failed = false;
      if (auth_countdown)
        lv_obj_remove_flag(auth_countdown, LV_OBJ_FLAG_HIDDEN);
    }
    int sec = prompt.seconds_left;
    if (sec != auth_seconds_shown) {
      auth_seconds_shown = sec;
      std::string text = "剩余 " + std::to_string(sec) + "s";
      if (auth_countdown)
        lv_label_set_text(auth_countdown, text.c_str());
    }
    if (!auth_status_text.empty()) {
      auth_status_text.clear();
      if (auth_status)
        lv_label_set_text(auth_status, "");
    }
    if (auth_button_text != "取消") {
      auth_button_text = "取消";
      if (auth_button_lbl)
        lv_label_set_text(auth_button_lbl, "取消");
    }
    if (auth_button)
      lv_obj_remove_state(auth_button, LV_STATE_DISABLED);
    return;
  }
  if (d->state == DeviceState::discovered) {
    if (!auth_failed) {
      show_device(current_id);
      return;
    }
    if (auth_button)
      lv_obj_remove_state(auth_button, LV_STATE_DISABLED);
    return;
  }
  // Wait for the handshake outcome to settle (avoid page thrashing).
  if (auth_button)
    lv_obj_add_state(auth_button, LV_STATE_DISABLED);
}
static void show_auth_prompt(int id) {
  close_overlays();
  current_screen = Screen::AuthPrompt;
  current_id = id;
  reset_screen_refs();
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, id);
  if (!d) {
    show_list();
    return;
  }
  auto *s = make_screen();
  make_header(s, "等待手机授权");
  auth_name = make_label(s, d->name.c_str(), FONT_BODY, COL_TEXT, kHeaderW, 74);
  lv_label_set_long_mode(auth_name, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(auth_name, 24);
  std::string fp = auth_fingerprint_text();
  auth_fp = make_label(s, fp.c_str(), FONT_SMALL, COL_MUTED, 280, 102);
  make_label(s, "请在手机上点「允许 USB 调试」\n若未弹出，请检查线缆/解锁屏幕",
             FONT_BODY, COL_TEXT, 280, 152);
  auth_countdown = make_label(s, "剩余 60s", FONT_TITLE, COL_WARN, 240, 218);
  make_text_box(s, 300, 76, 256, &auth_status, FONT_BODY, COL_ERR, 288, "");
  auth_button = make_button(s, "取消", kBackW, kBackH, auth_button_clicked,
                            nullptr, FONT_BODY, &auth_button_lbl);
  lv_obj_align(auth_button, LV_ALIGN_TOP_MID, 0, kBackY);
  auth_button_text = "取消";
  replace(s);
  update_auth_prompt_screen();
}

// ---------- Files / sync transfer screens ----------
static std::string format_bytes(uint64_t v) {
  char buf[32];
  if (v < 1024)
    snprintf(buf, sizeof(buf), "%llu B", (unsigned long long)v);
  else if (v < 1024ull * 1024)
    snprintf(buf, sizeof(buf), "%.1f KB", double(v) / 1024.0);
  else if (v < 1024ull * 1024 * 1024)
    snprintf(buf, sizeof(buf), "%.1f MB", double(v) / (1024.0 * 1024.0));
  else
    snprintf(buf, sizeof(buf), "%.2f GB",
             double(v) / (1024.0 * 1024.0 * 1024.0));
  return buf;
}
static void set_files_status(const std::string &text, uint32_t color) {
  if (text == files_status_text && color == files_status_color &&
      files_status_lbl)
    return;
  files_status_text = text;
  files_status_color = color;
  if (files_status_lbl) {
    lv_obj_set_style_text_color(files_status_lbl, lv_color_hex(color), 0);
    lv_label_set_text(files_status_lbl, text.c_str());
  }
}
static void files_refresh_tf(bool force_free) {
  StorageState ts = storage_state();
  if (ts == files_tf_state && !force_free)
    return;
  files_tf_state = ts;
  if (ts == StorageState::Mounted) {
    files_free_bytes = storage_free_bytes();
    files_free_valid = true;
  } else {
    files_free_valid = false;
  }
  std::string text = std::string("TF 卡：") + storage_status_text();
  if (ts == StorageState::Mounted && files_free_valid)
    text += " · 剩余 " + format_bytes(files_free_bytes);
  else if (ts == StorageState::Error && storage_error()[0])
    text += " · " + std::string(storage_error());
  uint32_t col = COL_MUTED;
  if (ts == StorageState::Mounted)
    col = COL_SUCCESS;
  else if (ts == StorageState::Error)
    col = COL_ERR;
  if (text != files_tf_text || !files_tf_lbl) {
    files_tf_text = text;
    if (files_tf_lbl) {
      lv_obj_set_style_text_color(files_tf_lbl, lv_color_hex(col), 0);
      lv_label_set_text(files_tf_lbl, text.c_str());
    }
  }
}

// Character keypad for remote filenames.
static void name_update_input() {
  if (!name_input_lbl)
    return;
  lv_obj_set_style_text_color(name_input_lbl, lv_color_hex(COL_TEXT), 0);
  lv_label_set_text(name_input_lbl,
                    name_input.empty() ? "_" : name_input.c_str());
  lv_obj_t *box = lv_obj_get_parent(name_input_lbl);
  if (box) {
    lv_obj_update_layout(box);
    lv_obj_scroll_to_y(box, 9999, LV_ANIM_OFF);
  }
}
static void name_key_cb(lv_event_t *e);
static void name_build_keys() {
  if (!name_grid)
    return;
  lv_obj_clean(name_grid);
  int key_count = 0;
  auto add_key = [&](const char *label, intptr_t val, const lv_font_t *font) {
    make_button(name_grid, label, kNameKeyW, kBtnH, name_key_cb,
                reinterpret_cast<void *>(val), font);
    ++key_count;
  };
  if (!name_symbols) {
    const char *rows[4] = {"abcdefg", "hijklmn", "opqrstu", "vwxyz"};
    for (int r = 0; r < 4; ++r) {
      for (const char *p = rows[r]; *p; ++p) {
        char c = name_shift ? char(*p - 'a' + 'A') : *p;
        char label[2] = {c, 0};
        add_key(label, intptr_t((unsigned char)c), FONT_TITLE);
      }
    }
    add_key(name_shift ? "小写" : "大写", -4, FONT_SMALL);
    add_key("删除", -1, FONT_SMALL);
  } else {
    const char *rows[3] = {"1234567", "890._-", "=/:@#"};
    int row_count = name_pad_mode == NamePadMode::RemoteFile ? 2 : 3;
    for (int r = 0; r < row_count; ++r) {
      for (const char *p = rows[r]; *p; ++p) {
        char label[2] = {*p, 0};
        add_key(label, intptr_t((unsigned char)*p), FONT_TITLE);
      }
    }
    if (name_pad_mode != NamePadMode::RemoteFile)
      add_key("空格", intptr_t(' '), FONT_SMALL);
    add_key("删除", -1, FONT_SMALL);
  }
  int grid_rows = (key_count + kNameCols - 1) / kNameCols;
  lv_obj_set_height(name_grid, grid_rows * (kBtnH + kGapXs) - kGapXs);
}
static void name_input_err(const char *msg) {
  if (!name_input_lbl)
    return;
  lv_obj_set_style_text_color(name_input_lbl, lv_color_hex(COL_ERR), 0);
  lv_label_set_text(name_input_lbl, msg);
}
static void name_confirm() {
  if (name_pad_mode != NamePadMode::RemoteFile) {
    if (name_pad_mode == NamePadMode::ApSsid) {
      if (!adb::is_valid_ap_ssid(name_input)) {
        name_input_err("SSID 需 1-32 位可打印字符，无首尾空格");
        return;
      }
      open_confirm(ConfirmAction::ApApplySsid, "修改热点将断开已连接设备");
      confirm_ap_ssid = name_input;
      confirm_ap_pass = app_settings.ap_password();
      close_name_pad();
    } else if (name_pad_mode == NamePadMode::ApPassword) {
      if (!adb::is_valid_ap_password(name_input)) {
        name_input_err("密码需 8-63 位可打印字符");
        return;
      }
      open_confirm(ConfirmAction::ApApplyPassword, "修改热点将断开已连接设备");
      confirm_ap_ssid = app_settings.ap_ssid();
      confirm_ap_pass = name_input;
      close_name_pad();
    } else if (name_pad_mode == NamePadMode::QuickCommand) {
      if (!adb::is_valid_quick_command(name_input)) {
        name_input_err("命令需 1-64 位可打印字符");
        return;
      }
      if (name_pad_slot < 0 ||
          size_t(name_pad_slot) >= adb::kQuickCommandSlots)
        return;
      std::string cmd = adb::trim(name_input);
      if (adb::is_duplicate_quick_command(app_settings.quick_commands(),
                                          size_t(name_pad_slot), cmd)) {
        name_input_err("命令已存在");
        return;
      }
      if (!app_settings.set_quick_command(size_t(name_pad_slot), cmd)) {
        name_input_err("保存失败（NVS 写入错误）");
        return;
      }
      close_name_pad();
      set_app_settings_status("快捷命令已保存", COL_SUCCESS);
      update_app_settings_ui();
    }
    return;
  }
  std::string clean;
  if (!adb::sanitize_sync_name(name_input, clean)) {
    name_input_err("文件名无效");
    return;
  }
  FileRequest req;
  req.kind = FileKind::Pull;
  req.remote_name = clean;
  req.local_name = clean;
  if (!manager->submit_file(req)) {
    name_input_err("提交失败（未连接/忙碌/无卡）");
    return;
  }
  close_name_pad();
  show_files(current_id, true);
}
static void name_key_cb(lv_event_t *e) {
  intptr_t v = reinterpret_cast<intptr_t>(lv_event_get_user_data(e));
  if (!name_pad)
    return;
  if (v > 0 && v < 127) {
    char c = char(v);
    if (c >= 0x20 && c <= 0x7E && name_input.size() < name_pad_max_len)
      name_input.push_back(c);
  } else if (v == -1) {
    if (!name_input.empty())
      name_input.pop_back();
  } else if (v == -4) {
    name_shift = !name_shift;
    name_build_keys();
  } else if (v == -2) {
    name_confirm();
    return;
  } else if (v == -3) {
    close_name_pad();
    return;
  }
  name_update_input();
}
static void name_pad_bg_cb(lv_event_t *e) {
  if (lv_event_get_target(e) == name_pad)
    close_name_pad();
}
static void name_mode_cb(lv_event_t *) {
  if (!name_pad)
    return;
  name_symbols = !name_symbols;
  name_build_keys();
  if (name_mode_lbl)
    lv_label_set_text(name_mode_lbl, name_symbols ? "abc" : "123");
}
static void open_name_pad(NamePadMode mode = NamePadMode::RemoteFile,
                          const std::string &initial = "", int slot = -1) {
  close_overlays();
  name_pad_mode = mode;
  name_pad_slot = slot;
  name_pad_max_len = 64;
  const char *title = "输入远端文件名";
  if (mode == NamePadMode::ApSsid) {
    title = "输入热点名称";
    name_pad_max_len = adb::kApSsidMaxLen;
  } else if (mode == NamePadMode::ApPassword) {
    title = "输入热点密码";
    name_pad_max_len = adb::kApPasswordMaxLen;
  } else if (mode == NamePadMode::QuickCommand) {
    title = "输入快捷命令";
    name_pad_max_len = adb::kQuickCommandMaxLen;
  }
  name_pad = make_overlay(name_pad_bg_cb);
  make_label(name_pad, title, FONT_BODY, COL_TEXT, 240, 44);
  make_text_box(name_pad, 270, 44, 70, &name_input_lbl, FONT_TITLE, COL_TEXT,
                258, "_");
  name_grid = lv_obj_create(name_pad);
  lv_obj_set_size(name_grid,
                  kNameCols * kNameKeyW + (kNameCols - 1) * kGapXs, 204);
  lv_obj_align(name_grid, LV_ALIGN_TOP_MID, 0, 118);
  style_plain_box(name_grid);
  lv_obj_set_style_pad_row(name_grid, kGapXs, 0);
  lv_obj_set_style_pad_column(name_grid, kGapXs, 0);
  lv_obj_set_flex_flow(name_grid, LV_FLEX_FLOW_ROW_WRAP);
  lv_obj_remove_flag(name_grid, LV_OBJ_FLAG_SCROLLABLE);
  auto *bottom = lv_obj_create(name_pad);
  lv_obj_set_size(bottom, 320, kBtnH);
  lv_obj_align(bottom, LV_ALIGN_TOP_MID, 0, 330);
  style_plain_box(bottom);
  lv_obj_set_style_pad_column(bottom, kGapMd, 0);
  lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_ROW);
  lv_obj_remove_flag(bottom, LV_OBJ_FLAG_SCROLLABLE);
  make_button(bottom, "123", 96, kBtnH, name_mode_cb, nullptr, FONT_BODY,
              &name_mode_lbl);
  make_button(bottom, "确认", 100, kBtnH, name_key_cb,
              reinterpret_cast<void *>(intptr_t(-2)));
  make_button(bottom, "取消", 100, kBtnH, name_key_cb,
              reinterpret_cast<void *>(intptr_t(-3)));
  name_input = initial;
  if (name_input.size() > name_pad_max_len)
    name_input.resize(name_pad_max_len);
  name_build_keys();
  name_update_input();
}

// ---------- Application settings screen ----------
static void set_app_settings_status(const std::string &text, uint32_t color) {
  app_set_status_text = text;
  app_set_status_color = color;
  if (app_set_status) {
    lv_label_set_text(app_set_status, text.c_str());
    lv_obj_set_style_text_color(app_set_status, lv_color_hex(color), 0);
  }
}
static void update_app_settings_ui() {
  if (app_set_ssid_lbl) {
    std::string text = "SSID: " + app_settings.ap_ssid();
    lv_label_set_text(app_set_ssid_lbl, text.c_str());
  }
  if (app_set_pass_lbl)
    lv_label_set_text(app_set_pass_lbl, "密码: ••••••••");
  auto cmds = app_settings.quick_commands();
  for (size_t i = 0; i < adb::kQuickCommandSlots; ++i) {
    if (!app_set_row_lbls[i])
      continue;
    std::string text = std::to_string(i + 1) + ". " +
                       ((i < cmds.size() && !cmds[i].empty()) ? cmds[i]
                                                               : "(未设置)");
    lv_label_set_text(app_set_row_lbls[i], text.c_str());
  }
  if (app_set_status) {
    lv_label_set_text(app_set_status, app_set_status_text.c_str());
    lv_obj_set_style_text_color(app_set_status,
                                lv_color_hex(app_set_status_color), 0);
  }
}
static lv_obj_t *make_settings_row(lv_obj_t *parent, lv_obj_t **value_out,
                                   lv_event_cb_t cb) {
  auto *row = lv_obj_create(parent);
  lv_obj_set_size(row, kSettingsRowW, kBtnH);
  style_card_box(row, COL_CARD, kRadiusCard);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_set_style_pad_all(row, 0, 0);
  auto *l = lv_label_create(row);
  lv_label_set_text(l, "");
  lv_obj_set_style_text_font(l, FONT_SMALL, 0);
  lv_obj_set_style_text_color(l, lv_color_hex(COL_TEXT), 0);
  lv_obj_set_width(l, kSettingsValueW);
  lv_obj_set_height(l, kSettingsLineH);
  lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_align(l, LV_ALIGN_LEFT_MID, kPadMd, 0);
  if (value_out)
    *value_out = l;
  auto *btn = make_button(row, "修改", kSettingsEditW, kBtnH, cb, nullptr,
                          FONT_SMALL);
  style_action_button(btn);
  lv_obj_align(btn, LV_ALIGN_RIGHT_MID, -kPadSm, 0);
  return row;
}
static lv_obj_t *make_row_button(lv_obj_t *parent, const char *text,
                                 lv_event_cb_t cb, void *data,
                                 lv_obj_t **label_out) {
  auto *b = make_button(parent, text, kSettingsRowW, kBtnH, cb, data,
                        FONT_SMALL, label_out);
  if (label_out && *label_out) {
    lv_obj_set_width(*label_out, kSettingsRowW - 2 * kPadMd);
    lv_obj_set_height(*label_out, kSettingsLineH);
    lv_label_set_long_mode(*label_out, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(*label_out, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_align(*label_out, LV_ALIGN_LEFT_MID, kPadMd, 0);
  }
  return b;
}
static void app_settings_back_clicked(lv_event_t *) { show_list(); }
static void logs_clicked(lv_event_t *) { show_logs(); }
static void ap_ssid_edit_clicked(lv_event_t *) {
  open_name_pad(NamePadMode::ApSsid, app_settings.ap_ssid());
}
static void ap_password_edit_clicked(lv_event_t *) {
  open_name_pad(NamePadMode::ApPassword, "");
}
static void quick_cmd_edit_clicked(lv_event_t *e) {
  int idx = int(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (idx < 0 || size_t(idx) >= adb::kQuickCommandSlots)
    return;
  auto cmds = app_settings.quick_commands();
  open_name_pad(NamePadMode::QuickCommand, cmds[size_t(idx)], idx);
}
static void quick_cmd_reset_clicked(lv_event_t *) {
  if (!app_settings.reset_quick_commands()) {
    ESP_LOGE("ui", "quick command reset failed (NVS write error)");
    set_app_settings_status("恢复默认失败（NVS 写入错误）", COL_ERR);
    return;
  }
  set_app_settings_status("已恢复默认快捷命令", COL_SUCCESS);
  update_app_settings_ui();
}
static void show_app_settings() {
  close_overlays();
  current_screen = Screen::AppSettings;
  current_id = -1;
  reset_screen_refs();
  auto *s = make_screen();
  make_header(s, "设置");
  auto *cont = lv_obj_create(s);
  lv_obj_set_size(cont, kSettingsContW, kSettingsContH);
  lv_obj_align(cont, LV_ALIGN_TOP_MID, 0, kSettingsContY);
  style_plain_box(cont);
  lv_obj_set_style_pad_left(cont, kPadMd, 0);
  lv_obj_set_style_pad_right(cont, kPadMd, 0);
  lv_obj_set_style_pad_row(cont, kGapMd, 0);
  lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_COLUMN);
  lv_obj_set_scroll_dir(cont, LV_DIR_VER);
  lv_obj_add_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
  make_flex_label(cont, "热点", FONT_SMALL, COL_MUTED, kSettingsRowW);
  make_settings_row(cont, &app_set_ssid_lbl, ap_ssid_edit_clicked);
  make_settings_row(cont, &app_set_pass_lbl, ap_password_edit_clicked);
  make_flex_label(cont, "修改后将重启热点，已连接的手机需要重新连接",
                  FONT_SMALL, COL_MUTED, kSettingsRowW);
  app_set_status =
      make_flex_label(cont, "", FONT_SMALL, COL_MUTED, kSettingsRowW);
  make_flex_label(cont, "Shell 快捷命令", FONT_SMALL, COL_MUTED,
                  kSettingsRowW);
  for (size_t i = 0; i < adb::kQuickCommandSlots; ++i) {
    make_row_button(cont, "", quick_cmd_edit_clicked,
                    reinterpret_cast<void *>(intptr_t(i)),
                    &app_set_row_lbls[i]);
  }
  make_row_button(cont, "恢复默认", quick_cmd_reset_clicked, nullptr, nullptr);
  make_row_button(cont, "系统日志", logs_clicked, nullptr, nullptr);
  make_back_button(s, app_settings_back_clicked);
  update_app_settings_ui();
  replace(s);
}

static void files_pull_clicked(lv_event_t *);
static void files_push_clicked(lv_event_t *);
static void files_cancel_clicked(lv_event_t *);
static void files_back_clicked(lv_event_t *);
static void update_files_screen() {
  if (current_screen != Screen::Files)
    return;
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d) {
    show_list();
    return;
  }
  files_refresh_tf(false);
  bool mounted = storage_mounted();
  bool connected = d->state == DeviceState::connected;
  auto st = manager->file_status();
  if (st.busy) {
    if (files_target_seq != st.seq)
      files_target_seq = st.seq;
    if (!files_busy_cached) {
      files_busy_cached = true;
      files_cancelling = false;
      set_files_status(st.kind == FileKind::Pull ? "正在从手机拉取..."
                                                 : "正在推送到手机...",
                       COL_WARN);
    }
    if (files_cancelling)
      set_files_status("正在取消...", COL_WARN);
  } else {
    files_busy_cached = false;
    if (st.done && st.seq != 0 && st.seq == files_target_seq &&
        st.seq != files_seen_seq) {
      auto fv = manager->file_view();
      files_seen_seq = st.seq;
      files_cancelling = false;
      if (fv.failed) {
        std::string e = fv.error.empty() ? "传输失败" : fv.error;
        // File-transfer failures are logged once in app_state.cpp.
        if (fv.cancelled)
          set_files_status(e == "已取消" ? e : ("已取消: " + e), COL_WARN);
        else
          set_files_status("失败: " + e, COL_ERR);
      } else {
        set_files_status(fv.message.empty() ? "传输完成" : fv.message,
                         COL_SUCCESS);
      }
      files_refresh_tf(true);
    }
  }
  int pct = 0;
  if (st.bytes_total > 0)
    pct = int((st.bytes * 100) / st.bytes_total);
  if (pct > 100)
    pct = 100;
  bool watching = st.seq != 0 && st.seq == files_target_seq;
  if (files_bar)
    lv_bar_set_value(files_bar, watching ? pct : 0, LV_ANIM_OFF);
  std::string pt;
  if (!watching)
    pt = "—";
  else {
    pt = "已传 " + format_bytes(st.bytes);
    if (st.bytes_total > 0)
      pt += " / " + format_bytes(st.bytes_total) + " (" +
            std::to_string(pct) + "%)";
  }
  if (pt != files_prog_text) {
    files_prog_text = pt;
    if (files_prog_lbl)
      lv_label_set_text(files_prog_lbl, pt.c_str());
  }
  bool busy = st.busy;
  bool can_start = mounted && connected && !busy;
  if (files_pull_btn) {
    if (can_start)
      lv_obj_remove_state(files_pull_btn, LV_STATE_DISABLED);
    else
      lv_obj_add_state(files_pull_btn, LV_STATE_DISABLED);
  }
  if (files_push_btn) {
    if (can_start)
      lv_obj_remove_state(files_push_btn, LV_STATE_DISABLED);
    else
      lv_obj_add_state(files_push_btn, LV_STATE_DISABLED);
  }
  if (files_cancel_btn) {
    if (busy && !files_cancelling)
      lv_obj_remove_state(files_cancel_btn, LV_STATE_DISABLED);
    else
      lv_obj_add_state(files_cancel_btn, LV_STATE_DISABLED);
  }
  if (files_cancel_lbl)
    lv_label_set_text(files_cancel_lbl,
                      files_cancelling ? "取消中..." : "取消传输");
  if (files_back_btn) {
    if (busy)
      lv_obj_add_state(files_back_btn, LV_STATE_DISABLED);
    else
      lv_obj_remove_state(files_back_btn, LV_STATE_DISABLED);
  }
}
static void files_pull_clicked(lv_event_t *) {
  if (!storage_mounted()) {
    ESP_LOGW("ui", "pull refused: TF card not mounted");
    set_files_status("未检测到 TF 卡，无法拉取", COL_ERR);
    return;
  }
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d || d->state != DeviceState::connected) {
    ESP_LOGW("ui", "pull refused: device not connected");
    set_files_status("设备未连接", COL_ERR);
    return;
  }
  if (manager->file_status().busy)
    return;
  open_name_pad();
}
static void files_push_clicked(lv_event_t *) {
  if (!storage_mounted()) {
    ESP_LOGW("ui", "push refused: TF card not mounted");
    set_files_status("未检测到 TF 卡，无法推送", COL_ERR);
    return;
  }
  auto devices = manager->snapshot();
  const Device *d = find_device(devices, current_id);
  if (!d || d->state != DeviceState::connected) {
    ESP_LOGW("ui", "push refused: device not connected");
    set_files_status("设备未连接", COL_ERR);
    return;
  }
  if (manager->file_status().busy)
    return;
  show_push_list(current_id);
}
static void files_cancel_clicked(lv_event_t *) {
  if (!manager->file_status().busy)
    return;
  manager->cancel_file();
  files_cancelling = true;
  set_files_status("正在取消...", COL_WARN);
  update_files_screen();
}
static void files_back_clicked(lv_event_t *) {
  if (manager->file_status().busy)
    return;
  show_device(current_id);
}
static void show_files(int id, bool show_latest) {
  close_overlays();
  current_screen = Screen::Files;
  current_id = id;
  reset_screen_refs();
  files_seen_seq = 0;
  {
    auto st0 = manager->file_status();
    files_target_seq = show_latest ? st0.seq : (st0.busy ? st0.seq : 0);
  }
  files_busy_cached = false;
  files_cancelling = false;
  files_tf_state = StorageState::NotStarted;
  files_free_valid = false;
  files_status_text.clear();
  files_tf_text.clear();
  files_prog_text.clear();
  auto devices = manager->snapshot();
  if (!find_device(devices, id)) {
    show_list();
    return;
  }
  auto *s = make_screen();
  make_header(s, "文件传输");
  files_tf_lbl = make_label(s, "TF 卡：...", FONT_SMALL, COL_MUTED, 280, 74);
  lv_label_set_long_mode(files_tf_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(files_tf_lbl, 40);
  files_bar = lv_bar_create(s);
  lv_obj_set_size(files_bar, 260, 14);
  lv_obj_align(files_bar, LV_ALIGN_TOP_MID, 0, 120);
  lv_bar_set_range(files_bar, 0, 100);
  lv_bar_set_value(files_bar, 0, LV_ANIM_OFF);
  lv_obj_set_style_bg_color(files_bar, lv_color_hex(COL_CARD), LV_PART_MAIN);
  lv_obj_set_style_bg_color(files_bar, lv_color_hex(COL_PRIMARY),
                            LV_PART_INDICATOR);
  files_prog_lbl = make_label(s, "—", FONT_SMALL, COL_MUTED, 300, 140);
  make_text_box(s, kTextBoxW, 80, 164, &files_status_lbl, FONT_BODY, COL_MUTED,
                310, "");
  files_pull_btn = make_button(s, "从手机拉取", 148, kBtnH, files_pull_clicked);
  lv_obj_align(files_pull_btn, LV_ALIGN_TOP_MID, -78, 252);
  files_push_btn = make_button(s, "推送到手机", 148, kBtnH, files_push_clicked);
  lv_obj_align(files_push_btn, LV_ALIGN_TOP_MID, 78, 252);
  files_cancel_btn = make_button(s, "取消传输", 160, kBtnH, files_cancel_clicked,
                                 nullptr, FONT_BODY, &files_cancel_lbl);
  lv_obj_align(files_cancel_btn, LV_ALIGN_TOP_MID, 0, 308);
  files_back_btn = make_back_button(s, files_back_clicked);
  replace(s);
  files_refresh_tf(true);
  bool mounted = storage_mounted();
  set_files_status(mounted ? "选择操作" : "未检测到 TF 卡，无法传输",
                   mounted ? COL_MUTED : COL_ERR);
  update_files_screen();
}

// Local file list for push (bounded 8-slot virtual list).
static void push_recycle_rows() {
  if (!push_list)
    return;
  int total = int(push_items.size());
  int scroll_y = lv_obj_get_scroll_y(push_list);
  if (scroll_y < 0)
    scroll_y = 0;
  int first = total > 0 ? scroll_y / kPushRowH : 0;
  if (first > 0 && first > total - 1)
    first = total - 1;
  for (int s = 0; s < kPushRowSlots; ++s) {
    auto *btn = push_rows[s];
    if (!btn)
      continue;
    int idx = first + s;
    if (total > 0 && idx < total) {
      push_row_idx[s] = idx;
      lv_obj_set_pos(btn, 0, idx * kPushRowH);
      lv_obj_remove_flag(btn, LV_OBJ_FLAG_HIDDEN);
      if (push_row_lbls[s]) {
        const auto &f = push_items[size_t(idx)];
        std::string text = f.name + "\n" + format_bytes(f.size);
        lv_label_set_text(push_row_lbls[s], text.c_str());
      }
    } else {
      push_row_idx[s] = -1;
      lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
    }
  }
}
static void push_scroll_cb(lv_event_t *) { push_recycle_rows(); }
static void push_item_clicked(lv_event_t *e) {
  lv_obj_t *btn = lv_event_get_target_obj(e);
  int slot = int(reinterpret_cast<intptr_t>(lv_obj_get_user_data(btn)));
  if (slot < 0 || slot >= kPushRowSlots)
    return;
  int idx = push_row_idx[slot];
  if (idx < 0 || size_t(idx) >= push_items.size())
    return;
  FileRequest req;
  req.kind = FileKind::Push;
  req.local_name = push_items[size_t(idx)].name;
  req.remote_name = req.local_name;
  if (!manager->submit_file(req)) {
    if (push_sub) {
      lv_obj_set_style_text_color(push_sub, lv_color_hex(COL_ERR), 0);
      lv_label_set_text(push_sub, "无法推送（未连接/忙碌/文件名无效）");
    }
    return;
  }
  show_files(current_id, true);
}
static void push_back_clicked(lv_event_t *) { show_files(current_id); }
static void show_push_list(int id) {
  close_overlays();
  current_screen = Screen::PushList;
  current_id = id;
  reset_screen_refs();
  auto devices = manager->snapshot();
  if (!find_device(devices, id)) {
    show_list();
    return;
  }
  bool mounted = storage_mounted();
  push_items = storage_list("/sdcard");
  auto *s = make_screen();
  make_header(s, "选择本地文件");
  std::string sub;
  uint32_t sub_col = COL_MUTED;
  if (!mounted) {
    sub = "未检测到 TF 卡";
    if (storage_error()[0])
      sub += " · " + std::string(storage_error());
    sub_col = COL_ERR;
  } else {
    sub = "TF 卡 · 共 " + std::to_string(push_items.size()) + " 个文件";
  }
  push_sub = make_label(s, sub.c_str(), FONT_SMALL, sub_col, 320, 74);
  push_list = lv_obj_create(s);
  lv_obj_set_size(push_list, kRowW, 246);
  lv_obj_align(push_list, LV_ALIGN_TOP_MID, 0, 110);
  style_plain_box(push_list);
  lv_obj_set_scroll_dir(push_list, LV_DIR_VER);
  lv_obj_add_flag(push_list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(push_list, push_scroll_cb, LV_EVENT_SCROLL, nullptr);
  push_spacer = lv_obj_create(push_list);
  lv_obj_set_size(push_spacer, 1, 0);
  style_plain_box(push_spacer);
  lv_obj_remove_flag(push_spacer, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(push_spacer, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(push_spacer, 0, 0);
  for (int i = 0; i < kPushRowSlots; ++i) {
    auto *btn = make_button(push_list, "", kRowW, kPushRowBtnH,
                            push_item_clicked, nullptr, FONT_SMALL, nullptr,
                            true);
    lv_obj_set_user_data(btn, reinterpret_cast<void *>(intptr_t(i)));
    lv_obj_set_pos(btn, 0, i * kPushRowH);
    lv_obj_add_flag(btn, LV_OBJ_FLAG_HIDDEN);
    push_rows[i] = btn;
    push_row_lbls[i] = lv_obj_get_child(btn, 0);
    push_row_idx[i] = -1;
  }
  push_empty = make_flex_label(push_list, "", FONT_BODY, COL_MUTED, kLabelW);
  lv_obj_align(push_empty, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_add_flag(push_empty, LV_OBJ_FLAG_HIDDEN);
  make_back_button(s, push_back_clicked);
  replace(s);
  int total = int(push_items.size());
  if (push_spacer)
    lv_obj_set_height(push_spacer, total > 0 ? total * kPushRowH : 0);
  if (push_empty) {
    if (total == 0) {
      lv_label_set_text(push_empty, mounted ? "(无文件)" : "未检测到 TF 卡");
      lv_obj_remove_flag(push_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(push_empty, LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (push_list) {
    lv_obj_update_layout(push_list);
    push_recycle_rows();
  }
}

// ---------- Shell screen ----------
static void update_shell_screen();
static void preset_clicked(lv_event_t *e) {
  int idx = int(reinterpret_cast<intptr_t>(lv_event_get_user_data(e)));
  if (idx < 0 || size_t(idx) >= adb::kQuickCommandSlots ||
      manager->shell_status().busy)
    return;
  auto cmds = app_settings.quick_commands();
  if (size_t(idx) >= cmds.size() || cmds[size_t(idx)].empty())
    return;
  uint32_t seq = 0;
  manager->submit_shell(cmds[size_t(idx)], &seq);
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
      shell_log += sv.exit_known
                       ? ("[exit=" + std::to_string(sv.exit_code) + "]\n")
                       : (std::string("[") + kExitUnknownText + "]\n");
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
    std::string s;
    uint32_t col = COL_MUTED;
    if (st.busy) {
      s = "执行中...";
      col = COL_WARN;
    } else if (st.seq == 0) {
      s = "就绪";
    } else if (st.failed) {
      s = "失败";
      col = COL_ERR;
    } else {
      s = st.exit_known ? ("完成 exit=" + std::to_string(st.exit_code))
                        : "完成（退出码未知）";
      col = (st.exit_known && st.exit_code == 0) ? COL_SUCCESS : COL_WARN;
    }
    if (s != shell_status_text) {
      shell_status_text = s;
      lv_label_set_text(shell_status, s.c_str());
      lv_obj_set_style_text_color(shell_status, lv_color_hex(col), 0);
    }
  }
  if (st.busy != shell_was_busy) {
    shell_was_busy = st.busy;
    auto cmds = app_settings.quick_commands();
    for (size_t i = 0; i < preset_btns.size(); ++i) {
      if (st.busy || (i < cmds.size() && cmds[i].empty()))
        lv_obj_add_state(preset_btns[i], LV_STATE_DISABLED);
      else
        lv_obj_remove_state(preset_btns[i], LV_STATE_DISABLED);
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
  shell_title = make_header(s, "Shell");
  shell_dev_lbl = make_label(s, d->name.c_str(), FONT_BODY, COL_MUTED, 280, 74);
  lv_label_set_long_mode(shell_dev_lbl, LV_LABEL_LONG_MODE_DOTS);
  lv_obj_set_height(shell_dev_lbl, 24);
  shell_out_cont = lv_obj_create(s);
  lv_obj_set_size(shell_out_cont, kRowW, 156);
  lv_obj_align(shell_out_cont, LV_ALIGN_TOP_MID, 0, 100);
  style_card_box(shell_out_cont, COL_PANEL, kRadiusCard);
  lv_obj_set_style_pad_all(shell_out_cont, kPadMd, 0);
  lv_obj_set_scroll_dir(shell_out_cont, LV_DIR_VER);
  shell_out_lbl = lv_label_create(shell_out_cont);
  lv_label_set_long_mode(shell_out_lbl, LV_LABEL_LONG_MODE_WRAP);
  lv_obj_set_width(shell_out_lbl, 280);
  lv_obj_set_style_text_font(shell_out_lbl, FONT_MONO, 0);
  lv_obj_set_style_text_color(shell_out_lbl, lv_color_hex(COL_TEXT_SOFT), 0);
  lv_obj_set_style_text_line_space(shell_out_lbl, 0, 0);
  lv_obj_align(shell_out_lbl, LV_ALIGN_TOP_LEFT, 0, 0);
  lv_label_set_text(shell_out_lbl, "(无输出)");
  auto *row = lv_obj_create(s);
  lv_obj_set_size(row, kRowW, kBtnH);
  lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 262);
  style_plain_box(row);
  lv_obj_set_style_pad_column(row, kGapSm, 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_set_scroll_dir(row, LV_DIR_HOR);
  auto cmds = app_settings.quick_commands();
  for (size_t i = 0; i < adb::kQuickCommandSlots; ++i) {
    const std::string &cmd = cmds[i];
    bool empty = cmd.empty();
    lv_obj_t *lbl = nullptr;
    auto *b = make_button(row, empty ? "(未设置)" : cmd.c_str(), 190, kBtnH,
                          preset_clicked,
                          reinterpret_cast<void *>(intptr_t(i)), FONT_SMALL,
                          &lbl);
    if (lbl) {
      lv_obj_set_width(lbl, 190 - 2 * kPadSm);
      lv_label_set_long_mode(lbl, LV_LABEL_LONG_MODE_DOTS);
      lv_obj_center(lbl);
    }
    if (empty || manager->shell_status().busy)
      lv_obj_add_state(b, LV_STATE_DISABLED);
    preset_btns.push_back(b);
  }
  shell_status = make_label(s, "就绪", FONT_BODY, COL_MUTED, 240, 314);
  make_back_button(s, shell_back_clicked);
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
    lv_obj_align(pair_qr, LV_ALIGN_TOP_MID, 0, kQrY);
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
      lv_obj_set_style_text_font(pair_pwd, FONT_TITLE, 0);
      lv_label_set_text(pair_pwd, p.c_str());
      lv_obj_align(pair_pwd, LV_ALIGN_TOP_MID, 0, 220);
    } else {
      std::string p = "P: " + snap.password;
      lv_obj_set_style_text_font(pair_pwd, FONT_BODY, 0);
      lv_label_set_text(pair_pwd, p.c_str());
      lv_obj_align(pair_pwd, LV_ALIGN_TOP_MID, 0, 282);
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
  make_header(s, "无线调试配对");
  pair_qr = lv_canvas_create(s);
  lv_obj_set_size(pair_qr, kQrTargetPx, kQrTargetPx);
  lv_obj_align(pair_qr, LV_ALIGN_TOP_MID, 0, kQrY);
  pair_pwd = make_label(s, "P: ------", FONT_BODY, COL_MUTED, 320, 282);
  make_text_box(s, 300, 34, 304, &pair_status, FONT_SMALL, COL_MUTED, 290,
                "等待手机扫码...");
  auto *row = lv_obj_create(s);
  lv_obj_set_size(row, 268, kBtnH);
  lv_obj_align(row, LV_ALIGN_TOP_MID, 0, 342);
  style_plain_box(row);
  lv_obj_set_style_pad_column(row, kGapMd, 0);
  lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
  lv_obj_remove_flag(row, LV_OBJ_FLAG_SCROLLABLE);
  make_button(row, "重新生成", 130, kBtnH, pair_regenerate_clicked, nullptr,
              FONT_SMALL);
  make_button(row, "输入配对码", 130, kBtnH, pair_code_clicked, nullptr,
              FONT_SMALL);
  make_back_button(s, pair_back_clicked);
  replace(s);
  if (pairing) {
    auto snap = pairing->snapshot();
    if (snap.state == PairingState::Idle)
      pairing->start_qr();
  }
  update_pair_screen();
}

// ---------- Logs screen (virtualized, 9 recycled label rows) ----------
static void logs_recycle_rows();
static void logs_clear_clicked(lv_event_t *) {
  open_confirm(ConfirmAction::LogsClear, "清空全部设备日志？");
}
static void logs_back_clicked(lv_event_t *) { show_app_settings(); }
static void logs_scroll_cb(lv_event_t *e) {
  if (lv_event_get_target(e) == logs_list)
    logs_recycle_rows();
}
static void show_logs() {
  close_overlays();
  current_screen = Screen::Logs;
  current_id = -1;
  reset_screen_refs();
  logs_shown_gen = ~0ULL;
  logs_scroll_pending = true;
  logs_bound_first = -1;
  logs_bound_gen = ~0ULL;
  auto *s = make_screen();
  make_header(s, "日志");
  logs_count = make_label(s, "缓冲 0/64 条", FONT_SMALL, COL_MUTED, kPanelW,
                          kLogsCountY);
  logs_list = lv_obj_create(s);
  lv_obj_set_size(logs_list, kPanelW, kLogsListH);
  lv_obj_align(logs_list, LV_ALIGN_TOP_MID, 0, kLogsListY);
  style_plain_box(logs_list);
  lv_obj_set_scroll_dir(logs_list, LV_DIR_VER);
  lv_obj_add_flag(logs_list, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_add_event_cb(logs_list, logs_scroll_cb, LV_EVENT_SCROLL, nullptr);
  logs_spacer = lv_obj_create(logs_list);
  lv_obj_set_size(logs_spacer, 1, 0);
  style_plain_box(logs_spacer);
  lv_obj_remove_flag(logs_spacer, LV_OBJ_FLAG_SCROLLABLE);
  lv_obj_remove_flag(logs_spacer, LV_OBJ_FLAG_CLICKABLE);
  lv_obj_set_pos(logs_spacer, 0, 0);
  logs_empty = make_flex_label(logs_list, "(暂无日志)", FONT_SMALL, COL_MUTED,
                               kPanelW - 8);
  lv_obj_align(logs_empty, LV_ALIGN_TOP_MID, 0, 0);
  lv_obj_add_flag(logs_empty, LV_OBJ_FLAG_HIDDEN);
  for (int i = 0; i < kLogRowSlots; ++i) {
    auto *l = lv_label_create(logs_list);
    lv_label_set_text(l, "");
    lv_obj_set_style_text_font(l, FONT_MONO, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(COL_TEXT_SOFT), 0);
    lv_obj_set_width(l, kPanelW);
    lv_obj_set_height(l, kLogRowH);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_pos(l, 0, i * kLogRowH);
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    logs_row_lbls[i] = l;
  }
  auto *clear_btn = make_button(s, "清空", kLogsBtnW, kBackH,
                                logs_clear_clicked, nullptr, FONT_SMALL);
  lv_obj_align(clear_btn, LV_ALIGN_TOP_MID, -(kLogsBtnW + kGapMd) / 2, kBackY);
  auto *back_btn = make_button(s, "返回", kLogsBtnW, kBackH, logs_back_clicked,
                               nullptr, FONT_BODY);
  lv_obj_align(back_btn, LV_ALIGN_TOP_MID, (kLogsBtnW + kGapMd) / 2, kBackY);
  replace(s);
  update_logs_screen();
}
static void logs_recycle_rows() {
  if (!logs_list)
    return;
  // Read generation before count: the writer stores count (relaxed) then
  // generation (release), so acquire-loading generation first guarantees the
  // following count read is at least as new as the generation we cache.
  uint64_t gen = app_log_generation();
  int total = int(app_log_count());
  int scroll_y = lv_obj_get_scroll_y(logs_list);
  if (scroll_y < 0)
    scroll_y = 0;
  int first = total > 0 ? scroll_y / kLogRowH : 0;
  if (first > 0 && first > total - 1)
    first = total - 1;
  if (first < 0)
    first = 0;
  if (first == logs_bound_first && gen == logs_bound_gen)
    return;  // throttle: same rows and same buffer generation, nothing to rebind
  logs_bound_first = first;
  logs_bound_gen = gen;
  bool incomplete = false;
  for (int slot = 0; slot < kLogRowSlots; ++slot) {
    auto *l = logs_row_lbls[slot];
    if (!l)
      continue;
    int idx = first + slot;
    if (idx < total) {
      adb::LogLine line{};
      if (app_log_get(size_t(idx), line)) {
        char row[adb::kLogLineMax + 24];
        std::snprintf(row, sizeof(row), "[%3u.%03u] %s",
                      static_cast<unsigned>(line.timestamp_ms / 1000),
                      static_cast<unsigned>(line.timestamp_ms % 1000),
                      line.text);
        lv_label_set_text(l, row);
        uint32_t col = COL_TEXT_SOFT;
        if (line.level == ESP_LOG_ERROR)
          col = COL_ERR;
        else if (line.level == ESP_LOG_WARN)
          col = COL_WARN;
        else if (line.level != ESP_LOG_INFO)
          col = COL_MUTED;
        lv_obj_set_style_text_color(l, lv_color_hex(col), 0);
        lv_obj_set_pos(l, 0, idx * kLogRowH);
        lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
        continue;
      }
      incomplete = true;  // buffer lock timeout: retry on the next tick
    }
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
  }
  if (incomplete)
    logs_bound_gen = ~0ULL;  // force a rebind next tick instead of caching a gap
}
static void update_logs_screen() {
  if (current_screen != Screen::Logs)
    return;
  uint64_t gen = app_log_generation();
  if (gen == logs_shown_gen) {
    // A timed-out row read in logs_recycle_rows() marks logs_bound_gen invalid;
    // retry the (cheap) row rebind next tick even though the generation is
    // unchanged, so a gap is not cached until the next log line arrives.
    if (logs_bound_gen == ~0ULL && logs_list)
      logs_recycle_rows();
    return;
  }
  logs_shown_gen = gen;
  size_t total = app_log_count();
  if (logs_spacer)
    lv_obj_set_height(logs_spacer, int(total) * kLogRowH);
  if (logs_count) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "缓冲 %u/%u 条",
                  static_cast<unsigned>(total),
                  static_cast<unsigned>(adb::kLogCapacity));
    lv_label_set_text(logs_count, buf);
  }
  if (logs_empty) {
    if (total == 0) {
      lv_label_set_text(logs_empty, "(暂无日志)");
      lv_obj_remove_flag(logs_empty, LV_OBJ_FLAG_HIDDEN);
    } else {
      lv_obj_add_flag(logs_empty, LV_OBJ_FLAG_HIDDEN);
    }
  }
  if (logs_list) {
    lv_obj_update_layout(logs_list);
    if (logs_scroll_pending) {
      lv_obj_scroll_to_y(logs_list, int(total) * kLogRowH, LV_ANIM_OFF);
      logs_scroll_pending = false;
    }
    logs_recycle_rows();
  }
}

// ---------- UI task ----------
static void task(void *) {
  lv_init();
  body_font = lv_font_montserrat_16;
  body_font.fallback = &lv_font_cjk_16;
  small_font = lv_font_montserrat_14;
  small_font.fallback = &lv_font_cjk_14;
  subtitle_font = lv_font_montserrat_20;
  subtitle_font.fallback = &lv_font_cjk_20;
  shell_font = lv_font_unscii_16;
  shell_font.fallback = &lv_font_cjk_16;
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
      } else if (current_screen == Screen::Setting) {
        update_setting_screen();
      } else if (current_screen == Screen::Files) {
        update_files_screen();
      } else if (current_screen == Screen::PushList) {
        auto devices = manager->snapshot();
        if (!find_device(devices, current_id))
          show_list();
      } else if (current_screen == Screen::AuthPrompt) {
        update_auth_prompt_screen();
      } else if (current_screen == Screen::Logs) {
        update_logs_screen();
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
