# M4a 实现说明

本轮实现快捷操作面板与结果展示、可主机测试的命令构造/输出解析层，以及 3 个 M3b 遗留 UI/状态修复。没有真机板子或手机，因此以下内容均为软件实现、主机测试与固件构建验证，**未做真机验证**。

## 实现范围

### 1. `adb_core` 纯函数层（无 ESP-IDF 依赖）

新增 `firmware/components/adb_core/include/adb_actions.h` 与 `src/adb_actions.cpp`：

- 严格白名单校验，不做 shell 引号转义：
  - 包名 `^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z0-9_]+)+$`，长度 ≤ 255。
  - settings namespace 仅 `system` / `secure` / `global`；key `^[A-Za-z0-9_.]+$`（≤ 64）；value `^[A-Za-z0-9_.:-]+$`（≤ 64）。
  - getprop key `^[A-Za-z0-9_.\[\]-]+$`（≤ 64）。
- 构造器 `build_force_stop` / `build_settings_get|put|delete` / `build_getprop`，校验失败返回 `false` 并清空输出，不产生半截命令。
- 解析器：
  - `parse_packages`：逐行 trim、去 `package:` 前缀、校验包名、保序去重，默认上限 512 条并置 `truncated`。
  - `parse_key_values`：按首个空白或 `=` 切分，跳过空行与无分隔符行。
  - `trim`、`parse_exit`（非负十进制，失败返回 -1）。
- `kDeviceInfoKeys` 固定 5 个设备信息 key（`ro.product.model`、`ro.product.manufacturer`、`ro.build.version.release`、`ro.build.version.sdk`、`ro.serialno`），DeviceManager 逐个执行 `getprop <key>`，不拉全量输出。
- 主机测试新增 `host_tests/actions_tests.cpp` 并接入 `ctest`，覆盖合法/非法包名、非法 namespace/key/value、命令字符串精确断言、解析器空行/前缀/重复/非法行/无分隔符/上限截断。

> 源码核对：参数名 `stdout` 在 ESP-IDF 的新头文件环境下会与标准流宏冲突，因此接口参数命名为 `text`；语义不变。

### 2. DeviceManager 统一异步操作

`firmware/main/app_state.{h,cpp}` 新增：

- `ActionKind` / `ActionRequest` / `ActionView`，`ActionView` 提供 `busy/done/failed/seq/title/kind/pairs/items/text/error/exit_code/truncated`。
- `submit_action` 在入队前做参数校验，要求当前有已连接会话且同一时刻只有一个 action 在飞；与 `ShellView` 状态独立，复用同一个 worker 线程、同一个 `AdbConnection` 与 shell v2 通道，不新建连接，UI 线程不阻塞。
- `wait_action` / `action_view` 按 seq 取结果；失败时带 `error` 与 `exit_code`，包列表带 `truncated`。
- `ActionKind` 覆盖设备信息（顺序 5 个 getprop）、包列表（`pm list packages`）、settings get/put/delete、force-stop。
- UART console 新增 `action info | packages | get <ns> <key> | put <ns> <key> <value> | del <ns> <key> | stop <pkg>`，`help` 同步更新。

### 3. UI（480×480 圆屏，LVGL 9）

- Device 页新增「快捷操作」入口 → `Screen::Actions`，分组卡片（设备信息 / 应用 / 设置项）。
- 设备信息结果页：`key: value` 行内两列式排版，可滚动，自动换行。
- 应用包列表页：`pm list packages` 结果去前缀并按字母序，分页展示；每页 5 行（每行触摸目标 48px 高，受 48px 硬约束限制，未采用 10–12 行方案），带上一页/下一页、总数、页码，`truncated` 时显示「已截断」；点击包进入包操作页，强制停止需二次确认，结果显示成功或错误+退出码。
- 设置项：5 个常用预设覆盖 system/secure/global（`screen_brightness`、`screen_off_timeout`、`font_scale`、`auto_time`、`mock_location`）；进入后读取当前值，可修改（复用数字键盘并新增 `SettingValue` 模式，支持小数点，不改变 Port/PairCode 行为）或删除（二次确认），结果区显示成功或 stderr/错误+退出码。
- 全局忙碌态：action 在飞时操作按钮禁用/显示「执行中...」，UI 主循环按 seq 轮询结果刷新。
- 设计约束：新页面按钮高度均为 48–56px；正文使用 14/16/20px（每页 ≤3 档字号）；错误与结果文本均使用 `LV_LABEL_LONG_MODE_WRAP`；包列表每页最多创建 5 个行按钮，不随包数量增长。
- 既有 Shell 页逻辑保持不变。

### 4. M3b 遗留修复

- 长错误/状态文本换行：Device 页状态与公钥放入可滚动 flex 容器并换行；配对页状态标签宽度 330px 自动换行，二维码目标尺寸调整为 240px 并下移按钮行以留出文本空间；其余新页面错误/结果均自动换行。
- 配对取消尽快收敛：`TcpTransport` 的 connect/read/write 与 `TlsTransport` 的 TLS 握手/读写增加原子取消标志，select 以 100ms 切片检查；`start_qr` / `start_code` 启动新会话时置位旧任务的取消标志，使在飞网络操作约 100ms 内退出，不重构配对流程。
- mDNS 过期设备：核对原逻辑发现 `wifi_tls` 设备加入后永不清理（`add_wifi_tls` 只新增/更新，`scan` 的裁剪不覆盖 `manual` 的 TLS 条目）。新增 `DeviceManager::prune_wifi_tls`，由配对任务每轮 mDNS 查询后传入当前 connect 服务集合：活跃设备先标记 `lost` 并触发断开，非活跃设备连续 3 轮缺失后删除；服务重新出现时清除 `lost` 与缺失计数。
- 顺带修正端口键盘打开顺序：先构建键盘再写入 `keypad_device_id`，避免 `close_keypad` 把设备 id 重置为 -1。

## API 决策与取舍

- `parse_packages` 保留输入顺序并去重，排序交给 UI；上限 512 与 `truncated` 标志在纯函数层完成，便于主机测试。
- `parse_key_values` 对无空白/`=` 的行直接跳过，避免把无效行伪装成空值键值。
- Action 失败判定：shell 异常/未连接、`exit_code != 0` 或 stderr 非空均置 `failed`，同时保留 `error` 与 `exit_code` 供 UI/console 展示。
- 包列表分页采用每页 5 行而非简报建议的 10–12 行，原因是硬约束要求触摸目标 ≥48px，圆屏高度无法同时容纳 10–12 个 48px 行与翻页/返回按钮。

## 验证结果

- 主机测试：新增 `actions_tests` + 原有 4 组共 5 组全部通过（`ctest` 100%）。
- 固件构建：`idf.py build` 通过（仅增量编译，未 fullclean）。
- `idf.py size`：
  - bin `0x1d6a50`（1,927,760 B），较 M3b 基线 `0x1cd640`（1,889,856 B）增加 37,904 B；
  - Flash Code 1,301,486 B（+28,804）；
  - Flash Data 493,056 B（+7,312）；
  - DIRAM 208,999 / 341,760 B（61.15%，+504）；
  - IRAM 16,384 / 16,384 B（不变）。
- 未修改 `firmware/sdkconfig`、`reference/`、`firmware/build/` 源文件。

## 诚实边界

- 主机测试只验证命令构造/输出解析纯函数，不覆盖真机 Android `getprop` / `pm list packages` / `settings` / `am force-stop` 的实际输出格式差异、权限差异与 SELinux 限制。
- 未在真实 ESP32-S3 硬件或 Android 手机上验证触摸布局、圆屏可读性、网络取消时延、mDNS 过期回收和配对流程；上述均只通过代码审查、主机测试与编译验证。
- mDNS 过期阈值为连续 3 轮查询缺失，实际收敛时间受每轮 mDNS 查询耗时影响，需真机确认不会因偶发丢包误删设备。
- 设置项数字键盘仅提供数字与小数点，适合当前 5 个数值型预设；其他任意字符串设置值需后续扩展输入方式。
