# M5a 实现说明：日志页 + 错误提示可观测性

> 状态：**软件/构建通过，真机待验证**。本轮没有真机板子/手机，未做任何上板、触摸、视觉或长跑验证。

## 1. 实现范围

ROADMAP M5 第 1 项拆为两部分：

- **日志页 + 错误可观测性 ✅（软件/构建通过，真机待验证）**：本轮实现。
- **长跑稳定性 ⏳待真机**：纯真机项，不在本轮范围。

### 1.1 `adb_core::LogBuffer`（纯数据结构，可主机测试）

- 文件：`firmware/components/adb_core/include/adb_log_buffer.h`、`src/adb_log_buffer.cpp`（已加入 `ADB_SOURCES`）。
- `kLogLineMax = 128`（含 NUL，127 可见字节），`kLogCapacity = 64`。
- `struct LogLine { uint8_t level; uint32_t timestamp_ms; char text[128]; }` = **136 B**（1 + 3 padding + 4 + 128）；`sizeof(LogBuffer)` = 64×136 + `head_`/`count_`/`generation_` = **8720 B**。
- `push()` 净化规则：丢弃 NUL；`\r`/`\n`/`\t` 及其他控制字符（`<0x20`、`0x7F`）逐个替换为空格；去掉首尾空格；非法 UTF-8 字节替换为 `?`；超长行在 UTF-8 码点边界截断并追加 `…`（3 B），总长 ≤ 127 B。空行按空 text 存储（由 hook 侧跳过空行，避免空白换行占用槽位）。
- `generation()` 从 0 起，每次 `push()`/`clear()` 单调递增；`at(offset_from_newest, out)`（0=最新）、`snapshot(out, max_lines)`（取最新 `max_lines` 条，按时间顺序输出，值拷贝）。
- 线程安全边界：`adb_core` 结构**不加锁**，由固件侧加锁；主机测试单线程。

### 1.2 固件日志捕获（`firmware/main/app_log.h/.cpp`）

- 内存预算（静态/PSRAM 分列）：
  - **PSRAM**：`heap_caps_malloc(sizeof(adb::LogBuffer), MALLOC_CAP_SPIRAM)` = 8720 B，一次性分配并 placement-new；超过 4 KiB 内部 RAM 红线，故不进 DIRAM。
  - **静态 DRAM**：`g_partial[256]` 行拼接缓冲 = 256 B；`g_mutex`/`g_origin`/`g_buffer`/`g_count`/`g_generation`/`g_started` 约 48 B。
  - **栈**：hook 内 `char buf[256]`（`vsnprintf` 目标）；`app_log_get()` 内 `LogLine`（136 B）。
  - 日志路径**无 malloc/free**；`vsnprintf` 使用 newlib 栈上格式化，不分配业务缓冲。
- 分配/初始化失败降级：PSRAM 分配失败或 mutex 创建失败时**禁用应用内捕获**，用 `esp_log_write()` 打一条 WARN（`applog` 标签），UART 输出完全不受影响；不退回内部 RAM 大缓冲。
- 安装时机：`app_main()` 最开头（`main.cpp:23`），早于 `console_start()`/`ui_start()`，可捕获启动阶段日志；bootloader 阶段日志不经过 app hook。
- hook 与递归防护：`esp_log_set_vprintf()` 安装 `log_vprintf_hook()`，保存原指针 `g_origin`（默认 `&vprintf`）。hook 内先 `va_copy` 调用 `g_origin(fmt, copy)` 保证 UART 不丢，再 `vsnprintf` 到栈缓冲进行捕获。**hook 内绝不调用 `ESP_LOG*`**（使用 `esp_log_write()` 仅用于启动/降级提示，且它直接走原 vprintf）；`app_log_start()` 幂等（`g_started`），若返回的旧指针是自身则回滚 hook。
- 行重组与解析：`CONFIG_LOG_VERSION=1`（`sdkconfig:1640`），`LOG_FORMAT` 形如 `E (1234) tag: msg\n`；hook 以 `\n` 切分并维护 `g_partial`，兼容无换行的 `esp_log_write()` 片段；剥离 ANSI 序列、解析级别字母与括号内 `esp_log_timestamp()` 毫秒、保留 `tag: msg` 文本。
- 锁策略：FreeRTOS mutex；hook 在**锁外**完成 UART 转发与 `vsnprintf`，取锁用 `xSemaphoreTake(g_mutex, 0)`（零超时、不可阻塞）；锁内只做字符扫描、定长拷贝和 `LogBuffer::push()`，无 `ESP_LOG*`、无动态分配。锁竞争时该行只丢应用内缓冲，UART 不丢。`app_log_generation()`/`app_log_count()` 读无锁原子供 UI 30 ms tick 使用；`app_log_get()`/`app_log_clear()` 取锁带 10 ms 超时。

### 1.3 UI 日志页（`firmware/components/ui/ui.cpp`）

- 入口：设置页容器底部新增 `make_row_button(cont, "系统日志", ...)`（`ui.cpp:2474`），沿用 `kSettingsRowW = 294`、`kBtnH = 48`，进入 `Screen::Logs`；返回按钮回设置页。
- 布局与圆屏弦宽核算（圆心 (240,240)、半径 240，弦宽 `2*sqrt(240²-dy²)`，要求 `宽 + 16 ≤ 区间最小弦宽`）：

| 元素 | y 区间 | 最大 \|dy\| | 最小弦宽 | 元素宽 + 16 | 结论 |
|---|---|---|---|---|---|
| 顶部标题「日志」 | 46..92 | 194 | 282.59 | 260+16=276 | ✅ |
| 数量行 `缓冲 N/64 条` | 336..350 | 96 | 439.93 | 310+16=326 | ✅ |
| 滚动列表容器 | 100..324 | 140 | 389.87 | 310+16=326 | ✅ |
| 底部「清空」+「返回」 | 396..448 | 208 | 239.47 | 106×2+8+16=236 | ✅ |

  底部两个按钮各 **106×52**（≥48×48），中心在 ±57，总跨度 220 px（x=130..350），y=448 处圆周为 x=120.27..359.73，每侧约 9.7 px 余量。未用 210 px 单返回按钮是因为并排「清空」触控需 ≥48 px，两者无法同时满足 239.47 px 弦宽约束（210+48+间距+16 ≫ 239.47），故改为等宽双按钮（简报允许「两个按钮并排各 ≥48 高」）。
- 常驻控件数量（与日志条数无关）：`screen` 1 + `header` 1 + `logs_count` 1 + `logs_list` 1 + `logs_spacer` 1 + `logs_empty` 1 + 8 个 `logs_row_lbls` + 2 个按钮 = **16 个 LVGL 对象**（其中 8 行为回收 label，单行高 28 px = FONT_MONO 16 px + 12 px 行距，正好铺满 224 px 视口）。
- 虚拟化与 `LV_EVENT_SCROLL` 重绑算法（`ui.cpp:3172`）：
  1. `total = app_log_count()`，`scroll_y = max(0, lv_obj_get_scroll_y(logs_list))`，`first = clamp(scroll_y / kLogRowH, 0, total - 1)`；
  2. `logs_spacer` 高度 = `total * kLogRowH` 提供滚动范围；
  3. 对 `slot = 0..7`，`idx = first + slot`；若 `idx < total`，调 `app_log_get(idx, line)` 单次取一行（锁内只拷贝 136 B，无整表拷贝），格式化 `[%3u.%03u] <text>`，按级别设置颜色（ERROR→`COL_ERR`、WARN→`COL_WARN`、DEBUG/VERBOSE→`COL_MUTED`、其余→`COL_TEXT_SOFT`），`lv_obj_set_pos(l, 0, idx * kLogRowH)`；否则 `LV_OBJ_FLAG_HIDDEN`。
  4. `LV_LABEL_LONG_MODE_DOTS` 单行截断；`FONT_MONO` + `FONT_SMALL`/`FONT_BODY` 共既有 3 档字号，无新字体、无动画（滚动定位 `LV_ANIM_OFF`）。
- 刷新节奏：主循环 30 ms tick（`ui.cpp:3305`）仅当 `current_screen == Screen::Logs` 调 `update_logs_screen()`；先做一次 `app_log_generation()` 整数比较，未变化直接返回；变化时更新 spacer/数量/空态、进入或清空时 `lv_obj_scroll_to_y(..., LV_ANIM_OFF)` 滚到底部，再重绑 8 行。读旧日志时新日志到达只更新 spacer 与计数，不强制跳回底部。
- 清空：`open_confirm(ConfirmAction::LogsClear, "清空全部设备日志？")` 二次确认后 `app_log_clear()` 并重置 `logs_shown_gen`。

## 2. 改动清单（file:line）

| 文件 | 位置 | 内容 |
|---|---|---|
| `firmware/components/adb_core/include/adb_log_buffer.h` | :25-72 | `LogBuffer` 常量/结构/API 与锁边界注释 |
| `firmware/components/adb_core/src/adb_log_buffer.cpp` | :1-153 | 净化、UTF-8 边界截断、环形回绕、取行/快照 |
| `firmware/components/adb_core/CMakeLists.txt` | :1 | `ADB_SOURCES` 新增 `src/adb_log_buffer.cpp` |
| `host_tests/log_tests.cpp` | :1-157 | 第 8 个主机测试套件 |
| `host_tests/CMakeLists.txt` | :35-37 | 注册 `log_tests` |
| `firmware/main/app_log.h` | :1-30 | 内存预算与锁策略注释、API |
| `firmware/main/app_log.cpp` | :1-207 | vprintf hook、PSRAM 分配、行重组、锁与降级 |
| `firmware/main/CMakeLists.txt` | :1 | `SRCS` 新增 `app_log.cpp` |
| `firmware/main/main.cpp` | :3, :23 | `app_main()` 开头调用 `app_log_start()` |
| `firmware/main/app_state.cpp` | :898, :1242, :1461, :1638 | 连接/shell/action/文件传输失败补 `ESP_LOGW` |
| `firmware/components/ui/ui.cpp` | :93-105, :139, :173-179, :626-657, :997-1022, :2419, :2435, :2474, :2518, :2584-2608, :3116-3248, :3305 | 日志页 token/状态/确认/入口/UI 错误日志/虚拟化与主循环 |

## 3. 核对过的错误路径清单

已有日志（核对确认）：

- NVS 打开/写入/默认值回退：`firmware/main/app_settings.cpp:35,44,67,76,82,87,118,125`；`firmware/main/key_store.cpp:78,83,96,99,112,124,138`。
- SoftAP 配置/重配失败：`firmware/components/adb_wifi.cpp:74,94,103,106,112,127,134,138,148,165`；`firmware/main/app_settings.cpp:35,44`。
- USB host 初始化/接口失败：`firmware/components/adb_usb.cpp:155,178,204,212`。
- TF 卡挂载/PSRAM scratch 降级：`firmware/components/storage/storage.cpp:47,65`；`firmware/main/app_state.cpp:1547`。
- 设备管理器 model 查询失败：`firmware/main/app_state.cpp:1106`。
- 显示初始化失败：`firmware/main/main.cpp:44`。
- 配对任务分配失败：`firmware/main/pairing_manager.cpp:30`。

本轮补日志（原先只改 UI 状态、不记日志）：

- 连接/握手失败：`firmware/main/app_state.cpp:898`（`fail_device` 统一入口，`reason` 含 TLS 细节）。
- Shell 执行失败：`firmware/main/app_state.cpp:1242`。
- 快捷操作失败：`firmware/main/app_state.cpp:1461`。
- 文件传输失败：`firmware/main/app_state.cpp:1638`；`firmware/components/ui/ui.cpp:2518`。
- 传输前置拒绝（TF 未挂载/未连接）：`firmware/components/ui/ui.cpp:2584,2591,2601,2608`。
- AP 应用失败与 NVS 保存/回滚失败：`firmware/components/ui/ui.cpp:997,1006`。
- 快捷命令恢复默认 NVS 失败：`firmware/components/ui/ui.cpp:2435`。

既有 UI 文案语义未改；仅新增日志调用。

## 4. 验收数据（软件/构建，非真机）

主机测试：`ctest` 8/8 全绿（原 7 套件断言未改，新增 `log_tests` 覆盖空缓冲/generation、环形回绕、控制字符/NUL/首尾空白、UTF-8 码点边界与 3 种长度边界、快照截断与值拷贝、10×容量压力）。

固件构建：`BUILD_EXIT=0`、`SIZE_EXIT=0`、`grep -c "warning:"` = 0。

| 指标 | M4f 基线 (`87dd7f3`) | M5a (`c1eab0a`) | Delta |
|---|---|---|---|
| bin 文件 | `0x1eb0c0` (2,011,328 B) | `0x1ec920` (2,015,264 B) | +3,936 B |
| Flash Code | 1,393,686 | 1,398,194 | +4,508 B |
| Flash Data | 484,160 | 485,740 | +1,580 B |
| DIRAM | 210,383 (61.56%) | 210,867 (61.7%，余 130,893) | +484 B |
| IRAM | 16,384 | 16,384 | 0 |

Delta 解释：新增 `adb_log_buffer.cpp`、`app_log.cpp`、UI 日志页代码与中文提示字符串带来 Flash Code/Data 正常增长；DIRAM 仅 +484 B（256 B `g_partial` + 原子/指针/UI 静态变量），**8720 B 的 `LogBuffer` 在 PSRAM**，未把大缓冲放进内部 RAM；IRAM 无变化。

静态审计：`grep -n "lv_anim\|LV_ANIM_ON" firmware/components/ui/ui.cpp` 为空；日志页常驻 16 个 LVGL 对象（8 行 label + 1 spacer + 1 容器 + 标题/计数/空态 + 2 按钮）；触控 106×52、设置页入口 294×48，均 ≥48×48；字号沿用既有 3 档。

## 5. 冲突与取舍

1. **简报称 `ui.cpp` 约 3140 行**：HEAD `87dd7f3` 实测为 3133 行，行号按源码核实后使用。
2. **ESP-IDF 5.5.5 日志 API 核实**：`esp_log_set_vprintf` 在 `esp_log_write.h:33`，签名 `typedef int (*vprintf_like_t)(const char *, va_list)`；`esp_log_timestamp()` 在 `esp_log_timestamp.h:38`；`sdkconfig:1640` 为 `CONFIG_LOG_VERSION=1`，故 hook 收到的是完整 `E (ms) tag: msg\n` 行（而非 v2 的分片），仍实现 `\n` 行重组以兼容 `esp_log_write()` 片段。
3. **底部触控与弦宽冲突**：210 px 单返回按钮 + 48 px 清空按钮无法同时放进 y=448 处 239.47 px 弦宽，故选择 106×52 双按钮（简报允许的并排方案）。
4. **hook 只捕获应用启动后的日志**：bootloader/早期 ROM 日志不经过 `esp_log_set_vprintf`，日志页看不到；UART 仍完整输出。
5. **PSRAM 失败策略**：选择禁用应用内捕获而非内部 RAM 小容量降级，避免 >4 KiB 缓冲落进 DIRAM 或引入第二套容量模板；失败时 UART 不受影响并打 WARN。
6. **锁竞争丢行**：hook 取锁零超时，保证 UART 路径不被 UI/后台阻塞；高并发行下可能丢个别应用内日志行，但缓冲不会崩、不会递归死锁。
7. **未新增 `logs` console 命令**：遵照简报建议控制改动面。

## 6. 诚实边界（未上板验证）

- 日志页触摸滚动、`LV_EVENT_SCROLL` 重绑流畅度与显示效果**未上板验证**。
- 长时间运行下日志缓冲与 LVGL 堆的真实内存稳定性**未上板验证**。
- PSRAM 分配失败路径仅在代码中处理，**未上板注入验证**。
- vprintf hook 与多任务并发日志的真实竞争行为、UART 输出完整性**未上板验证**。
- 所有验收措辞以「软件/构建通过，真机待验证」为准，不代表真机验证。

## 7. 接板核对清单

1. 设置页底部「系统日志」可点击进入，触控命中正常，返回按钮回设置页。
2. 日志页能显示 `[  秒.毫秒] tag: 内容`，ERROR 红、WARN 橙、其余浅色/灰，长行以 `…` 单行截断。
3. 手指上下滑动列表时滚动流畅，8 行内容随滚动正确重绑，不出现错行/空白/重影。
4. 触发一次失败操作（如断开的手机执行 shell、TF 未挂载时拉取、AP 应用失败），确认对应错误出现在日志页且 UART 日志未丢失。
5. 「清空」弹出二次确认，确认后显示「(暂无日志)」且计数归零，取消不清空。
6. 长跑后（数十分钟）日志缓冲计数 ≤64，DIRAM 与 LVGL 堆不随日志条数上涨。
7. 若串口出现 `PSRAM allocation failed` WARN，确认 UART 仍可用且 UI 不崩。

## 8. 未做项

- 长跑稳定性实测/压力脚本（纯真机项，⏳待真机）。
- `logs` console 命令、Release/tag、字体/动画/键盘扩展、既有协议/设置/sync 代码改动。
