# M4f 实现说明（应用设置页：SoftAP 凭据 + Shell 快捷命令）

本轮完成 ROADMAP M4 最后一项「设置页（AP SSID/密码、快捷命令编辑）」。校验/序列化进入无 ESP-IDF 依赖的 `adb_core`（可主机测试），持久化进入应用层的独立 NVS 命名空间，SoftAP 运行时重配不停止 WiFi，UI 复用 M4e 设计 token/helper 与唯一的字符键盘。当前没有真机板子/手机，以下均为**软件实现 + 主机测试 + 固件构建验证**，未做任何真机、视觉、触摸或掉电保持验证。

## 1. 实现范围与关键决策

### 1.1 纯逻辑（`adb_core`）

- `adb_user_settings.h/.cpp` 定义校验上限：`kApSsidMaxLen=32`、`kApPasswordMinLen=8`、`kApPasswordMaxLen=63`、`kQuickCommandSlots=5`、`kQuickCommandMaxLen=64`。
- `is_valid_ap_ssid`：1..32 字节，全部可打印 ASCII（0x20..0x7E）， trim 后非空且无首尾空白（全空格自然被拒）；拒绝控制字符、非 ASCII、超长。
- `is_valid_ap_password`：8..63 字节可打印 ASCII，拒绝全空格与控制字符/非 ASCII。
- `is_valid_quick_command`：trim 后非空、≤64 字节可打印 ASCII，拒绝 `\n`/`\r`/`\t`/NUL/0x7F/非 ASCII；**允许 `-` 开头**（发给手机端 `adb shell`，不经本地 shell 解释，不套用 `is_valid_settings_value` 的禁前导 `-` 规则）。
- 默认值：`kDefaultApSsid="esp32-adb"`、`kDefaultApPassword="12345678"`（仅开发默认，与 `Kconfig.projbuild` 一致），`kDefaultQuickCommands[]` 5 条与旧 `kPresets` 逐字等价，避免升级后快捷命令消失。
- `format_quick_commands` 换行连接、跳过非法项、上限 5 条；`parse_quick_commands` 按行切分、trim、丢弃空行/非法/超长/重复行、截断到 `max_count`（默认 5）。最大编码长度 `5*64+4=324` 字节，远小于 NVS 4000 字节上限。

### 1.2 NVS 持久化（`firmware/main/app_settings.cpp`）

- 独立命名空间 `appcfg`，与 `key_store.cpp` 的 `adb_host` 不冲突；键名 `ap_ssid`、`ap_pass`、`quick_cmds`。
- `load()` 在 `app_main()` 中位于 `nvs_flash_init()` 之后、`wifi_start()` 之前（`main.cpp:35-37`）。缺键、NVS 打开失败或值非法时回退默认值并记日志，不崩溃。
- 所有 setter 先经 `adb::is_valid_*` 校验，再 `nvs_open(NVS_READWRITE)` → `nvs_set_str` → `nvs_commit` → `nvs_close`，仅在 ESP_OK 后更新内存缓存；`std::mutex` 保护，读取接口返回 `std::string` / `std::vector<std::string>` 值拷贝，不暴露内部引用。
- `quick_commands()` 恒定返回 5 项；空槽仅来自外部/旧版 NVS 行数不足，UI 对空槽显示 `(未设置)` 并禁用。

### 1.3 SoftAP 运行时重配（`firmware/components/adb_wifi`）

- `wifi_set_boot_ap_config(ssid, password)` 设置 `wifi_start()` 使用的启动凭据；未调用或值非法时回退 `CONFIG_ADB_AP_SSID`/`CONFIG_ADB_AP_PASSWORD`。
- `wifi_apply_ap_config(ssid, password)` 运行时重配：
  1. `ap_running` 与 `adb::is_valid_ap_ssid`/`is_valid_ap_password` 校验；
  2. `esp_wifi_get_config(WIFI_IF_AP, &cfg)` 读取当前活跃配置（保留 channel 等驱动字段），失败则用默认字段（channel 6 / max_connection 4 / WPA2_PSK）重建；
  3. 覆写 `ssid`/`ssid_len`/`password` 后调用 `esp_wifi_set_config(WIFI_IF_AP, &cfg)`；失败记日志、返回 false，**不调用 `esp_wifi_stop()`**，正在运行的旧 AP 不受影响。
- **AP 重启策略与 mDNS**：ESP-IDF 5.5 `esp_wifi.h:1008-1028` 说明 `esp_wifi_set_config()` 仅在指定接口已启用时可用且会写入 NVS；参考 `esp-idf/examples/bluetooth/blufi/main/blufi_example_main.c:428,438`（`esp_wifi_start()` 后运行时直接改 SoftAP），本实现**不 stop/start WiFi**，因此 `ap_netif` 与 mDNS（`wifi_start()` 中 `mdns_init()` → `mdns_netif_action(MDNS_EVENT_ENABLE_IP4)` 顺序，见 `adb_wifi.cpp:68-113`）保持原状，避免 mDNS 丢失与失败后停在 stop 态。已连接手机会因凭据/热点变更而断开，需重新连接（UI 明示）。
- **失败回滚语义**：UI 在确认后先写 `app_settings`，再调用 `wifi_apply_ap_config()`；若应用失败，UI 用旧值回写 `app_settings` 并展示 `COL_ERR`「热点应用失败，已保留原配置」（回写也失败时展示「热点应用失败，回滚未成功」），保证运行 AP 与 NVS 一致。

### 1.4 设置页布局与几何核算（`firmware/components/ui/ui.cpp`）

480×480 圆屏，圆心 (240,240)、半径 240；纵向区间 `[y0,y1]` 的最小弦宽 `2*sqrt(240² - max(|y0-240|,|y1-240|)²)`，条件「内容宽 + 16 ≤ 最小弦宽」；径向余量按带 `kRadiusCard=12` 圆角口径核算。

| 控件 | 宽×高 | y 区间 | 最小弦宽 | 宽+16 | 径向余量 | 结论 |
|---|---|---|---|---|---|---|
| List 顶部行（配对 200 + 8 + 设置 150） | 358×48 | 96..144 | 384.0 | 374 | 10.3 | OK |
| List 列表容器 | 280×164 | 152..316 | 446.6 | 296 | 74.6 | OK |
| List 刷新 | 180×48 | 326..374 | 398.2 | 196 | 83.2 | OK |
| AppSettings 统一标题 | 260×24 | 46..70 | 282.6 | 276 | 6.5（沿用 M4e） | OK |
| AppSettings 滚动容器 | 310×308 | 80..388 | 357.8 | 326 | 17.2 | OK |
| AppSettings 行/按钮（含「修改」72×48） | 294×48 | 80..388 | 357.8 | 310 | 27.7 | OK |
| AppSettings 统一返回 | 210×52 | 396..448 | 239.5 | 226 | 11.1（沿用 M4e） | OK |
| NamePad 网格（字母 4 行 / 设置符号 3 行 / 文件符号 2 行） | 374×204 / 152 / 100 | 118..322 | 413.4 | 390 | 16.7 | OK |
| NamePad 底行 | 320×48 | 330..378 | 392.7 | 336 | 28.7 | OK |

- 设置页滚动容器 `y=80..388`，与 `kBackY=396` 间留 `kGapMd=8`；`static_assert` 校验容器不压返回按钮、行内「修改」按钮 ≥48 宽、顶部行按钮 ≥48 宽。
- 「热点」区块：SSID 行显示 `SSID: <当前值>` + `修改`（72×48）；密码行固定掩码 `密码: ••••••••` + `修改`（不展示明文，输入时输入框短暂明文以便核对）；一行小字「修改后将重启热点，已连接的手机需要重新连接」；状态文案行按 `COL_SUCCESS`/`COL_ERR`/`COL_MUTED` 着色。
- 「Shell 快捷命令」区块：固定 5 行（`kQuickCommandSlots`）294×48 行按钮，单行 `LV_LABEL_LONG_MODE_DOTS` 省略超长命令（沿用 `FONT_SMALL` 14px），点击进入键盘编辑对应槽位；`恢复默认` 按钮恢复 `kDefaultQuickCommands`。
- 应用/取消语义：SSID/密码在键盘「确认」时先校验，非法直接在输入框显示 `COL_ERR` 错误文案、不落盘不重启；合法经 `open_confirm()` 二次确认「修改热点将断开已连接设备」后保存并应用；键盘「取消」或确认弹层「取消」均不改动配置。
- **常驻控件数量固定**：设置页为 1 屏幕 + 1 标题 + 1 滚动容器 + 2 区块标题 + 2×(行容器+值标签+修改按钮+按钮标签)=8 + 提示标签 + 状态标签 + 5×行按钮(按钮+标签)=10 + 恢复默认按钮(按钮+标签)=2 + 返回按钮(按钮+标签)=2，共 **29 个 LVGL 对象**，与命令内容/长度无关，适配 64KB LVGL 堆。

### 1.5 字符键盘复用

- 单一 `open_name_pad(NamePadMode, initial, slot)`（`ui.cpp:2246`）替代原无参 `open_name_pad()`，模式：`RemoteFile` / `ApSsid` / `ApPassword` / `QuickCommand`；对应标题、初始值与长度上限（64 / `kApSsidMaxLen=32` / `kApPasswordMaxLen=63` / `kQuickCommandMaxLen=64`）。
- `name_build_keys()` 按模式调整符号页：文件名保持原 `1234567` + `890._-` + 删除（14 键、2 行 100px）；其余模式新增 `=/:@#` 与 `空格` 键（20 键、3 行 152px），网格高度按按键数动态计算。字母页不变（28 键、4 行 204px）。**未复制第二套键盘，也未改数字键盘**。
- `name_key_cb` 限制可打印 ASCII 与模式长度上限；`name_confirm` 按模式分派：文件名沿用 `adb::sanitize_sync_name`，命令写 `app_settings.set_quick_command`，SSID/密码进入二次确认与应用流程。

## 2. 改动清单（file:line）

- `firmware/components/adb_core/include/adb_user_settings.h:19-46`：上限、默认常量、校验与编解码声明。
- `firmware/components/adb_core/src/adb_user_settings.cpp:27-85`：校验、`format_quick_commands`、`parse_quick_commands` 实现（`adb::trim` 复用 `adb_actions.cpp`）。
- `firmware/components/adb_core/CMakeLists.txt:1`：显式源文件列表追加 `src/adb_user_settings.cpp`。
- `firmware/main/app_settings.h:1-29` / `firmware/main/app_settings.cpp:8-152`：`AppSettings` 与全局 `app_settings`、`appcfg` NVS 读写与校验。
- `firmware/main/CMakeLists.txt:1`：SRCS 追加 `app_settings.cpp`。
- `firmware/main/main.cpp:3,35-36`：`app_settings.load()` + `wifi_set_boot_ap_config()` 在 `wifi_start()` 前。
- `firmware/components/adb_wifi/include/adb_wifi.h:17-26` / `adb_wifi.cpp:23-45,62-113,117-155`：启动凭据与运行时重配接口。
- `firmware/components/ui/ui.cpp`：
  - `:3-5` include `adb_wifi.h`/`app_settings.h`；`:63-84` 新几何 token 与 `static_assert`；`:120` `Screen::AppSettings`；`:152-176` 确认动作与设置页状态；`:266-276` `NamePadMode`；`:535-548,599-603` 清理；`:617-619` 前向声明；`:640,647-660,667-669` List 入口与空态提示动态 SSID。
  - `:902-908,950-975` `confirm_yes_cb` 的 AP 应用与失败回滚；`:2114-2152` `name_build_keys` 模式符号页；`:2157-2219` `name_confirm` 分派；`:2212-2219` `name_key_cb` 字符集/长度；`:2246-2294` 参数化 `open_name_pad`。
  - `:2297-2419` 设置页 helper 与 `show_app_settings`；`:2746-2758` `preset_clicked` 按索引取命令；`:2825-2835` 空槽禁用保持；`:2874-2887` Shell 屏按 `app_settings` 重建 5 按钮。
- `host_tests/CMakeLists.txt:32-34` / `host_tests/settings_tests.cpp:1-118`：第 7 个主机测试套件。
- `docs/m4f-notes.md`、`ROADMAP.md:48-57`、`CHANGELOG.md`。

## 3. 验证结果（软件/构建，原始输出摘录）

- 主机测试 `ctest` 7/7 全绿（原 6 个 + `settings_tests`）；新增断言覆盖 SSID/密码/命令边界（空、全空格、首尾空白、控制字符 `\n`/`\t`/`\r`/NUL/0x7F、非 ASCII `é`/中文、1/8/32/63/64/65 长度）、`-` 开头命令、format/parse 往返（空行、非法项、超长、>5 截断、去重）、NVS 长度上限与默认值等价性。
- 固件构建 `BUILD_EXIT=0`、`SIZE_EXIT=0`、`grep -c "warning:"` = `0`；`esp32_adb_host.bin binary size 0x1eaaf0`（52% 分区空闲）。
- `idf.py size`：Flash Code `1,392,734`、Flash Data `483,628`、DIRAM `210,383 / 341,760`（61.56%，余 `131,377`）、IRAM `16,384`。相对 M4e 基线（bin `0x1e7fa0`、Flash Code `1,384,894`、Flash Data `480,376`、DIRAM `210,159`）增长 +11,760 / +7,840 / +3,252 / +224 字节，DIRAM 仅 +0.07 个百分点，无逼近上限。
- 静态审计：`grep -n "lv_anim\|LV_ANIM_ON" firmware/components/ui/ui.cpp` 为空；全部 `make_button` 调用宽高 ≥48×48（最小 NamePad 按键 50×48、设置页「修改」72×48）；逐屏弦宽/径向余量见第 1.4 节。

## 4. 与简报的冲突与取舍

- 简报述 List 屏「配对新设备」为 210×48 y=96：实测如此。本轮把 `配对新设备` 调整为 200×48，与新增 `设置` 150×48 并排于 y=96（组合 358 宽，弦宽 384，宽+16=374，圆角径向余量 10.3px），保留刷新按钮行不动；配对按钮缩小 10px 但仍 ≥48×48。
- 简报提及数字键盘 `KeypadMode::{Port,PairCode,SettingValue}`：字符输入实际上由 `name_pad` 承担（原唯一调用点 `files_pull_clicked`），本轮按「复用/扩展字符键盘，不新造第三套键盘」扩展 `open_name_pad`，未改数字键盘。
- 简报允许 `wifi_set_boot_ap_config()` 与 `wifi_apply_ap_config()` 二选一：本轮两者都实现，职责明确分离（启动凭据注入 vs 运行时重配），并在 `main.cpp` 用前者衔接 NVS。
- `format_quick_commands` 额外裁剪到 5 条（与 parse 对称），`parse_quick_commands` 实现可选去重；`AppSettings::set_quick_command` 不接受空命令（UI 校验亦拒绝空输入），空槽仅可能来自外部/旧版 NVS 少行；此时编辑空槽会因编码跳过空行导致后续命令左移。
- 字符键盘设置符号页提供数字、`.`、`_`、`-`、`=`、`/`、`:`、 `@`、`#`、空格；`adb_core` 允许全部可打印 ASCII，故已存 NVS/测试中的 `$`、`|` 等字符仍可执行，但键盘无法直接键入这些字符。
- 空态提示原硬编码 `esp32-adb`，现改为读取 `app_settings.ap_ssid()`，避免修改 SSID 后提示过期。

## 5. 诚实边界与遗留风险

- **无真机板子/手机，无截图**：AP 运行时重配是否真正广播新 SSID、旧连接断开与手机重连、mDNS 是否不受影响、触摸命中与圆屏裁切、键盘输入手感、NVS 掉电保持均**未上板验证**。
- `esp_wifi_set_config(WIFI_IF_AP, ...)` 在 ESP-IDF 5.5 下按接口文档与 blufi 示例推断为运行期生效且不断开 netif；不同手机对 SSID/密码变更的重连行为需实机确认。
- 设置页滚动容器内容总高约 588px > 308px，需要滚动查看下方命令与恢复默认按钮；滚动手感与 64KB LVGL 堆余量需接板观察。
- `LV_LABEL_LONG_MODE_DOTS` 单行省略 64 字节命令，设置页无法查看被省略部分（可进编辑键盘查看完整命令）。
- `name_pad` 密码输入框为明文显示（便于核对），仅用途为编辑时短暂可见，设置页常驻显示固定掩码。

## 6. 接板核对清单

1. 设备列表 `设置` 按钮命中与顶部行圆角不裁切；进入/返回设置页正常。
2. 修改 SSID：非法输入（空、首尾空格、控制字符、>32）显示红字且不落盘；合法输入经二次确认后手机能否看到新热点、旧连接断开后能否用新凭据重连；取消/弹层取消不生效。
3. 修改密码：7 位或全空格显示红字且不落盘；8/63 位合法生效；设置页始终只显示固定掩码；手机重连结果。
4. 重启设备后 SSID/密码是否从 `appcfg` NVS 恢复（含非法 NVS 值回退默认）。
5. 快捷命令 5 行显示、滚动、编辑（含 `-` 开头参数、空格、符号页）、`恢复默认`；进入 Shell 屏后按索引点按每条是否正确执行，无悬空指针/错乱。
6. 修改热点失败（若发生）时页面红色提示、旧 AP 仍可连接、NVS 回滚一致。
7. 修改热点后 mDNS（配对服务发现）是否仍可用；64KB LVGL 堆在设置页/键盘/确认弹层叠加时是否稳定。
