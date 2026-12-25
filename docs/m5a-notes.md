# M5a 实现说明：日志页 + 错误提示可观测性

> 状态：**软件/构建通过，真机待验证**。本轮没有真机板子/手机，未做任何上板、触摸、视觉或长跑验证。

## 1. 实现范围

ROADMAP M5 第 1 项拆为两部分：

- **日志页 + 错误可观测性 ✅（软件/构建通过，真机待验证）**：本轮实现。
- **长跑稳定性 ⏳待真机**：纯真机项，不在本轮范围。

### 1.1 `adb_core::LogBuffer`（纯数据结构，可主机测试）

- 文件：`firmware/components/adb_core/include/adb_log_buffer.h`、`firmware/components/adb_core/src/adb_log_buffer.cpp`（已加入 `ADB_SOURCES`）。
- `kLogLineMax = 128`（含 NUL，127 可见字节），`kLogCapacity = 64`。
- `struct LogLine { uint8_t level; uint32_t timestamp_ms; char text[128]; }` = **136 B**（8 B 头：1 + 3 padding + 4，加 128 B text）；`sizeof(LogBuffer)` = 64×136 + 16 B 元数据（`head_` 4 + `count_` 4 + `generation_` 8）= **8704 + 16 = 8720 B**，与 `firmware/main/app_log.h:9` 注释一致。
- `push(uint8_t level, uint32_t timestamp_ms, const char *raw, size_t len)` 为零堆分配核心，直接在目标 `LogLine::text` 内原地净化；`push(const std::string &)` 仅委托给它（主机测试兼容）。
- `push()` 净化规则：丢弃 NUL；`\r`/`\n`/`\t` 及其他控制字符（`<0x20`、`0x7F`）逐个替换为空格；去掉首尾空格；非法 UTF-8 字节（含 RFC 3629 过长编码 `E0 80..9F`/`F0 80..8F`、代理项 `ED A0..BF`、> U+10FFFF 的 `F4 90..BF` 与串尾截断多字节）逐个替换为 `?`；超长行在 UTF-8 码点边界截断并追加 `…`（3 B），总长 ≤ 127 B。空行按空 text 存储（由 hook 侧跳过空行，避免空白换行占用槽位）。
- 纯解析函数（无 ESP-IDF 依赖、零分配、纳入主机测试）：`strip_ansi(raw, len, out, out_cap)` 剥离 ANSI CSI/SGR 序列；`parse_log_header(line, len, level, timestamp_ms)` 仅当完整 `X (<digits>)`（X∈`EWIDV`）存在时解析 ESP-IDF 级别（1..5）与毫秒时间戳并返回前缀长度，否则返回 0 保留整行。
- `generation()` 从 0 起，每次 `push()`/`clear()` 单调递增；`at(offset_from_newest, out)`（0=最新）、`snapshot(out, max_lines)`（取最新 `max_lines` 条，按时间顺序输出，值拷贝；仅主机测试使用）。
- 线程安全边界：`adb_core` 结构**不加锁**，由固件侧加锁；主机测试单线程。

### 1.2 固件日志捕获（`firmware/main/app_log.h/.cpp`）

- 内存预算（静态/PSRAM 分列）：
  - **PSRAM**：`heap_caps_malloc(sizeof(adb::LogBuffer), MALLOC_CAP_SPIRAM)` = 8720 B，一次性分配并 placement-new；超过 4 KiB 内部 RAM 红线，故不进 DIRAM。
  - **静态 DRAM**：`g_partial[256]` 行拼接缓冲 = 256 B；`g_mutex`/`g_origin`/`g_buffer`/`g_count`/`g_generation`/`g_started` 约 48 B。
  - **栈**：hook 内 `char buf[256]`（`vsnprintf` 目标）、`push_line()` 内 `char clean[256]`、`LogBuffer::push()` 内 `LogLine`（136 B）；`app_log_get()` 内 `LogLine`（136 B）。
  - 日志路径**全程无 malloc/free**：`strip_ansi`/`parse_log_header` 仅操作栈上定长 `clean[256]` 切片，`LogBuffer::push()` 原地净化写入 `LogLine::text`，`vsnprintf` 使用 newlib 栈上格式化，不分配业务缓冲（OOM 路径日志不会触发 `std::bad_alloc`）。
- 分配/初始化失败降级：PSRAM 分配失败或 mutex 创建失败时**禁用应用内捕获**，用标准 `ESP_LOGW("applog", ...)` 打一条 WARN（`CONFIG_LOG_VERSION=1` 下 `esp_log_write()` 不加级别/时间戳/tag 前缀且**会**进入 `esp_log_vprint_func` 即我们的 hook，故不使用），UART 输出完全不受影响；不退回内部 RAM 大缓冲。
- 安装时机：`app_main()` 最开头（`main.cpp:23`），早于 `console_start()`/`ui_start()`，可捕获启动阶段日志；bootloader 阶段日志不经过 app hook。
- hook 与递归防护：`g_origin` 为 `std::atomic<vprintf_like_t>`，初值 `&vprintf`，`app_log_start()` 先以 `vprintf_like_t prev = esp_log_set_vprintf(log_vprintf_hook)` 原子发布 hook；若 `prev == log_vprintf_hook` 则显式 `esp_log_set_vprintf(&vprintf)` 恢复原厂输出并告警返回（避免把 hook 自身重新装回并永久静音），否则 `g_origin.store(prev ? prev : &vprintf, std::memory_order_release)`。hook 开头 `load(acquire)`（为空时降级 `&vprintf`），先 `va_copy` 调用原 vprintf 保证 UART 不丢，再 `vsnprintf` 到栈缓冲捕获。**hook 内绝不调用 `ESP_LOG*`**；`app_log_start()` 幂等（`g_started`），成功安装后 `g_origin` 已先发布，末尾 `ESP_LOGI("applog", ...)` 经 hook 正常捕获且无递归。
- ISR/调度器守卫：在 `vsnprintf` 与 `xSemaphoreTake` 之前检查 `xPortInIsrContext() || xTaskGetSchedulerState() != taskSCHEDULER_RUNNING`，命中则仅保留 UART 输出并直接返回，避免互斥锁触发 FreeRTOS 断言。
- 行重组与解析：`CONFIG_LOG_VERSION=1`（`sdkconfig:1640`），`LOG_FORMAT` 形如 `E (1234) tag: msg\n`；hook 以 `\n` 切分并维护 `g_partial`，兼容无换行的 `esp_log_write()` 片段；调用 `adb_core` 的 `strip_ansi()`/`parse_log_header()` 剥离 ANSI 序列、仅按 `X (<digits>) ` 解析级别与毫秒时间戳（非该格式的行整行保留）、保留 `tag: msg` 文本。`vsnprintf` 截断丢 `\n`（`n >= sizeof(buf)`）时循环末尾立即 flush `g_partial`；残留片段遇新标准日志头时先 flush 旧片段再写新行，避免跨任务片段污染级别/时间戳。
- 锁策略：FreeRTOS mutex；hook 在**锁外**完成 UART 转发与 `vsnprintf`，取锁用 `xSemaphoreTake(g_mutex, 0)`（零超时、不可阻塞）；锁内只做定长栈扫描、原地拷贝和 `LogBuffer::push()`，无 `ESP_LOG*`、无动态分配。锁竞争时该行只丢应用内缓冲，UART 不丢。`app_log_generation()`/`app_log_count()` 读无锁原子供 UI 30 ms tick 使用；`app_log_get()`/`app_log_clear()` 取锁带 10 ms 超时。

### 1.3 UI 日志页（`firmware/components/ui/ui.cpp`）

- 入口：设置页容器底部新增 `make_row_button(cont, "系统日志", ...)`（`ui.cpp:2482`），沿用 `kSettingsRowW = 294`、`kBtnH = 48`，进入 `Screen::Logs`；返回按钮回设置页。
- 布局与圆屏弦宽核算（圆心 (240,240)、半径 240，弦宽 `2*sqrt(240²-dy²)`，要求 `宽 + 16 ≤ 区间最小弦宽`）：

| 元素 | y 区间 | 最大 \|dy\| | 最小弦宽 | 元素宽 + 16 | 结论 |
|---|---|---|---|---|---|
| 顶部标题「日志」 | 46..92 | 194 | 282.59 | 260+16=276 | ✅ |
| 数量行 `缓冲 N/64 条` | 336..350 | 110 | 426.61 | 310+16=326 | ✅ |
| 滚动列表容器 | 100..324 | 140 | 389.87 | 310+16=326 | ✅ |
| 底部「清空」+「返回」 | 396..448 | 208 | 239.47 | 106×2+8+16=236 | ✅ |

  底部两个按钮各 **106×52**（≥48×48），中心在 ±57，总跨度 220 px（x=130..350），y=448 处圆周为 x=120.27..359.73，每侧约 9.7 px 余量。未用 210 px 单返回按钮是因为并排「清空」触控需 ≥48 px，两者无法同时满足 239.47 px 弦宽约束（210+48+间距+16 ≫ 239.47），故改为等宽双按钮（简报允许「两个按钮并排各 ≥48 高」）。
- 常驻控件数量（与日志条数无关）：`screen` 1 + `header` 1 + `logs_count` 1 + `logs_list` 1 + `logs_spacer` 1 + `logs_empty` 1 + 9 个 `logs_row_lbls` + 2 个 `make_button`（各含 button + label 2 个对象，共 4 个）= **19 个 LVGL 对象**。视口仍为 `kLogsListH = 8 * kLogRowH = 224 px`；单行高 28 px = FONT_MONO 16 px + 12 px 行距，额外第 9 个回收 label 保证非 28 px 对齐滚动（一屏跨 9 行）时底部无 1–27 px 空白。
- 虚拟化与 `LV_EVENT_SCROLL` 重绑算法（`ui.cpp:3185`）：
  1. `total = app_log_count()`，`scroll_y = max(0, lv_obj_get_scroll_y(logs_list))`，`first = clamp(scroll_y / kLogRowH, 0, total - 1)`；
  2. `logs_spacer` 高度 = `total * kLogRowH` 提供滚动范围；
  3. `logs_scroll_cb` 先校验 `lv_event_get_target(e) == logs_list`；`logs_recycle_rows()` 缓存 `logs_bound_first`/`logs_bound_gen`，`first` 与 `app_log_generation()` 均未变时直接返回（每像素滚动不再 8 次加锁/重设文本），变化后才重绑；
  4. 对 `slot = 0..8`（`kLogRowSlots = 9`），`idx = first + slot`；若 `idx < total`，调 `app_log_get(idx, line)` 单次取一行（锁内只拷贝 136 B，无整表拷贝），格式化 `[%3u.%03u] <text>`，按级别设置颜色（ERROR→`COL_ERR`、WARN→`COL_WARN`、DEBUG/VERBOSE→`COL_MUTED`、其余→`COL_TEXT_SOFT`），`lv_obj_set_pos(l, 0, idx * kLogRowH)`；否则 `LV_OBJ_FLAG_HIDDEN`。
  5. `LV_LABEL_LONG_MODE_DOTS` 单行截断；`FONT_MONO` + `FONT_SMALL`/`FONT_BODY` 共既有 3 档字号，无新字体、无动画（滚动定位 `LV_ANIM_OFF`）。
- 刷新节奏：主循环 30 ms tick（`ui.cpp:3324`）仅当 `current_screen == Screen::Logs` 调 `update_logs_screen()`；先做一次 `app_log_generation()` 整数比较，未变化直接返回；变化时更新 spacer/数量/空态、进入或清空时 `lv_obj_scroll_to_y(..., LV_ANIM_OFF)` 滚到底部，再调 `logs_recycle_rows()`（因绑定状态自去重，`scroll_to_y` 同步派发的一次重绑与紧随其后的调用只实际执行一次）。读旧日志时新日志到达只更新 spacer 与计数，不强制跳回底部。
- 清空：`open_confirm(ConfirmAction::LogsClear, "清空全部设备日志？")` 二次确认后 `app_log_clear()` 并重置 `logs_shown_gen`/`logs_bound_first`/`logs_bound_gen`。

## 2. 改动清单（file:line）

| 文件 | 位置 | 内容 |
|---|---|---|
| `firmware/components/adb_core/include/adb_log_buffer.h` | :20-88 | `LogBuffer` 常量/结构/API、零分配 `push(const char*, size_t)`、纯 `strip_ansi`/`parse_log_header` 声明 |
| `firmware/components/adb_core/src/adb_log_buffer.cpp` | :1-206 | 原地净化、RFC 3629 UTF-8 校验、码点边界截断、 ANSI/头解析、环形回绕、取行/快照 |
| `firmware/components/adb_core/CMakeLists.txt` | :1 | `ADB_SOURCES` 新增 `src/adb_log_buffer.cpp` |
| `host_tests/log_tests.cpp` | :1-257 | 第 8 个主机测试套件（含修复轮新增边界与解析用例） |
| `host_tests/CMakeLists.txt` | :35-37 | 注册 `log_tests` |
| `firmware/main/app_log.h` | :1-31 | 内存预算（8704 + 16 = 8720 B）与锁策略注释、API |
| `firmware/main/app_log.cpp` | :1-187 | 原子 `g_origin` 发布/回滚、ISR 守卫、零分配 hook 与行重组、标准 `ESP_LOGW`/`ESP_LOGI` 启动提示 |
| `firmware/main/CMakeLists.txt` | :1 | `SRCS` 新增 `app_log.cpp` |
| `firmware/main/main.cpp` | :3, :23, :47 | `app_main()` 开头调用 `app_log_start()`；显示初始化失败日志 |
| `firmware/main/pairing_manager.cpp` | :30, :56, :85, :142 | QR 配对日志仅记 `session=`，绝不打明文 `P:`/payload |
| `firmware/main/app_state.cpp` | :898, :1106, :1248, :1464, :1550, :1642 | 连接/shell/action/文件传输失败日志；shell 日志移出锁、传输取消不记失败 |
| `firmware/components/ui/ui.cpp` | :93-105, :139, :173-179, :350-356, :635-643, :1003-1030, :2443, :2482, :2592-2616, :3122-3266, :3324 | 日志页 9 个回收槽/滚动重绑节流/目标校验、UI 错误日志去重与主循环 |

## 3. 核对过的错误路径清单

已有日志（核对确认）：

- NVS 打开/写入/默认值回退：`firmware/main/app_settings.cpp:35,44,67,76,82,87,118,125`；`firmware/main/key_store.cpp:78,83,96,99,112,124,138`。
- SoftAP 配置/重配失败：`firmware/components/adb_wifi/adb_wifi.cpp:74,94,103,106,112,127,134,138,148,165`；`firmware/main/app_settings.cpp:35,44`。
- USB host 初始化/接口失败：`firmware/components/adb_usb/adb_usb.cpp:155,178,204,212`。
- TF 卡挂载/PSRAM scratch 降级：`firmware/components/storage/storage.cpp:47,65`；`firmware/main/app_state.cpp:1550`。
- 设备管理器 model 查询失败：`firmware/main/app_state.cpp:1106`。
- 显示初始化失败：`firmware/main/main.cpp:47`。
- 配对任务分配失败：`firmware/main/pairing_manager.cpp:30`。

本轮补日志（原先只改 UI 状态、不记日志）：

- 连接/握手失败：`firmware/main/app_state.cpp:898`（`fail_device` 统一入口，`reason` 含 TLS 细节）。
- Shell 执行失败：`firmware/main/app_state.cpp:1248`（移至 `DeviceManager::lock` 之外）。
- 快捷操作失败：`firmware/main/app_state.cpp:1464`。
- 文件传输失败：`firmware/main/app_state.cpp:1642`（唯一一处；主动取消不计为失败，原 `firmware/components/ui/ui.cpp:2518` 重复日志已删除）。
- 传输前置拒绝（TF 未挂载/未连接）：`firmware/components/ui/ui.cpp:2592,2599,2609,2616`。
- AP 应用失败与 NVS 保存/回滚失败：`firmware/components/ui/ui.cpp:1003,1012`。
- 快捷命令恢复默认 NVS 失败：`firmware/components/ui/ui.cpp:2443`。

### 3.1 敏感信息审查（修复轮终审）

- 修复前 `firmware/main/pairing_manager.cpp:55` 的 `ESP_LOGI(TAG, "QR pairing: %s", payload.c_str())` 会把 `WIFI:T:ADB;S:...;P:<16位明文密码>;;` 写入全局日志捕获并在「系统日志」页明文展示；现改为仅记录 `QR pairing started (session=%s)`（非敏感的 mDNS 服务会话名），`firmware/main/pairing_manager.cpp:56`。
- 逐条审查 `pairing_manager.cpp`（:30/:56/:85/:142）与 `app_state.cpp`（:898/:1106/:1248/:1464/:1550/:1642）全部 `ESP_LOG*`：其余日志只输出 session 名、服务实例/IP/端口、TLS mbedTLS 错误码文案、`e.what()`、`seq` 与传输错误，均不含 `S:`/`P:` 字段、6 位配对码或明文密码；`adb_wifi.cpp:123` 仅打印 SSID 不打印 AP 密码。终审确认无其他配对码/密码泄漏。

## 4. 验收数据（软件/构建，非真机）

主机测试：`ctest` 8/8 全绿（原 7 套件断言未改；`log_tests` 在原有用例基础上新增 25 项 `check` 断言，覆盖 `push(const char*, size_t)` 等价性、串尾截断多字节与 2 字节边界、RFC 3629 过长/代理项/超范围、满环回绕后 `clear()` 再 `push()`、ANSI 剥离与 ESP_LOG_VERSION=1 头解析）；删除未使用的 `visible()`。

固件构建：`BUILD_EXIT=0`、`SIZE_EXIT=0`、`grep -c "warning:"` = 0。

| 指标 | M4f 基线 (`87dd7f3`) | M5a (`c8853f2`) | 修复轮（当前） | Δ vs M5a |
|---|---|---|---|---|
| bin 文件 | `0x1eb0c0` (2,011,328 B) | `0x1ec920` (2,017,568 B) | `0x1ec6c0` (2,016,960 B) | -608 B |
| Flash Code | 1,393,686 | 1,398,194 | 1,397,850 | -344 B |
| Flash Data | 484,160 | 485,740 | 485,468 | -272 B |
| DIRAM | 210,383 (61.56%) | 210,867 (61.71%，余 130,893) | 210,891 (61.71%，余 130,869) | +24 B |
| IRAM | 16,384 | 16,384 | 16,384 | 0 |

说明：修复轮去掉 `std::string`/`std::vector` 日志路径后 Flash Code/Data 反而略降；DIRAM 仅 +24 B（第 9 个回收 label 指针与 `logs_bound_first`/`logs_bound_gen`），**8720 B 的 `LogBuffer` 仍在 PSRAM**；IRAM 无变化。（M5a 旧报告将 `0x1ec920` 误写为 2,015,264 B，此处按十六进制换算为 2,017,568 B。）

静态审计：`grep -n "lv_anim\|LV_ANIM_ON" firmware/components/ui/ui.cpp` 为空；日志页常驻 19 个 LVGL 对象（9 行 label + 1 spacer + 1 容器 + 标题/计数/空态 + 2 按钮×2 对象）；触控 106×52、设置页入口 294×48，均 ≥48×48；字号沿用既有 3 档。

## 5. 冲突与取舍

1. **简报称 `ui.cpp` 约 3140 行**：HEAD `87dd7f3` 实测为 3133 行，行号按源码核实后使用。
2. **ESP-IDF 5.5.5 日志 API 核实**：`esp_log_set_vprintf` 在 `esp_log_write.h:33`，签名 `typedef int (*vprintf_like_t)(const char *, va_list)`；`esp_log_timestamp()` 在 `esp_log_timestamp.h:38`；`sdkconfig:1640` 为 `CONFIG_LOG_VERSION=1`，故 hook 收到的是完整 `E (ms) tag: msg\n` 行（而非 v2 的分片），仍实现 `\n` 行重组以兼容 `esp_log_write()` 片段。
3. **底部触控与弦宽冲突**：210 px 单返回按钮 + 48 px 清空按钮无法同时放进 y=448 处 239.47 px 弦宽，故选择 106×52 双按钮（简报允许的并排方案）。
4. **hook 只捕获应用启动后的日志**：bootloader/早期 ROM 日志不经过 `esp_log_set_vprintf`，日志页看不到；UART 仍完整输出。
5. **PSRAM 失败策略**：选择禁用应用内捕获而非内部 RAM 小容量降级，避免 >4 KiB 缓冲落进 DIRAM 或引入第二套容量模板；失败时 UART 不受影响并打 WARN。
6. **锁竞争丢行**：hook 取锁零超时，保证 UART 路径不被 UI/后台阻塞；高并发行下可能丢个别应用内日志行，但缓冲不会崩、不会递归死锁。
7. **未新增 `logs` console 命令**：遵照简报建议控制改动面。
8. **`esp_log_write()` 行为勘误**：原 1.2 节称 `esp_log_write()`「直接走原 vprintf」与 IDF 5.5.5 `components/log/src/log.c:37-40` 不符——`CONFIG_LOG_VERSION=1` 下它直接调用 `esp_log_vprint_func`（我们的 hook），且不拼 `W (ms) applog:` 前缀；现已改用标准 `ESP_LOGW`/`ESP_LOGI`，并更正 1.2 节与 `README.md` 口径。

## 6. 诚实边界（未上板验证）

- 日志页触摸滚动、`LV_EVENT_SCROLL` 重绑流畅度与显示效果**未上板验证**。
- 长时间运行下日志缓冲与 LVGL 堆的真实内存稳定性**未上板验证**。
- PSRAM 分配失败路径仅在代码中处理，**未上板注入验证**。
- vprintf hook 与多任务并发日志的真实竞争行为、UART 输出完整性**未上板验证**。
- 所有验收措辞以「软件/构建通过，真机待验证」为准，不代表真机验证。

## 7. 接板核对清单

1. 设置页底部「系统日志」可点击进入，触控命中正常，返回按钮回设置页。
2. 日志页能显示 `[  秒.毫秒] tag: 内容`，ERROR 红、WARN 橙、其余浅色/灰，长行以 `…` 单行截断。
3. 手指上下滑动列表时滚动流畅，9 个回收槽随非 28 px 对齐滚动正确重绑，底部不出现 1–27 px 空白，无错行/重影。
4. 触发一次失败操作（如断开的手机执行 shell、TF 未挂载时拉取、AP 应用失败），确认对应错误出现在日志页且 UART 日志未丢失。
5. 「清空」弹出二次确认，确认后显示「(暂无日志)」且计数归零，取消不清空。
6. 长跑后（数十分钟）日志缓冲计数 ≤64，DIRAM 与 LVGL 堆不随日志条数上涨。
7. 若串口出现 `PSRAM allocation failed` WARN，确认 UART 仍可用且 UI 不崩，WARN 带 `W (ms) applog:` 前缀。
8. **（修复轮增量）** 触发 QR 配对后在日志页确认仅出现 `QR pairing started (session=...)`，不含 `P:`、16 位明文密码或完整 payload。
9. **（修复轮增量）** 高频打印 ≥255 B 长行与并发日志，确认长行立即入缓冲、不与下一条拼接，UART 不静音、不崩板；低内存告警路径日志正常出现且不触发 OOM 崩溃。
10. **（修复轮增量）** 主动取消文件传输不出现 `file transfer failed`；真实传输失败仅出现一条失败日志。

## 8. 未做项

- 长跑稳定性实测/压力脚本（纯真机项，⏳待真机）。
- `logs` console 命令、Release/tag、字体/动画/键盘扩展、既有协议/设置/sync 代码改动。
