# M4a 实现说明

本轮实现快捷操作面板与结果展示、可主机测试的命令构造/输出解析层，以及 M3b 遗留 UI/状态修复，并在代码审查后完成一轮 P1/P2/P3 修复。没有真机板子或手机，因此以下内容均为软件实现、主机测试与固件构建验证，**未做真机验证**。

## 实现范围

### 1. `adb_core` 纯函数层（无 ESP-IDF 依赖）

新增 `firmware/components/adb_core/include/adb_actions.h` 与 `src/adb_actions.cpp`：

- 严格白名单校验，不做 shell 引号转义；字符判断全部使用显式 ASCII 辅助函数，不依赖 `std::ctype` locale：
  - 包名 `^[A-Za-z][A-Za-z0-9_]*(\.[A-Za-z0-9_]+)+$`，长度 ≤ 255。
  - settings namespace 仅 `system` / `secure` / `global`；key `^[A-Za-z0-9_.]+$`（≤ 64，拒绝 `-`）；value `^[A-Za-z0-9_.:-]+$`（≤ 64）。
  - getprop key 首字符限定 ASCII 字母/数字/下划线，后续仅允许 `[A-Za-z0-9_.-]`（≤ 64）；不再放行 `[` `]` 与前导 `-`。
- 构造器 `build_force_stop` / `build_settings_get|put|delete` / `build_getprop`，校验失败返回 `false` 并清空输出，不产生半截命令。
- 解析器：
  - `parse_packages`：按索引扫描 `\n`（不再把整份 `pm list packages` 文本复制进 `istringstream`），逐行 trim、去 `package:` 前缀、校验包名、保序去重，默认上限 512 条并置 `truncated`。
  - `parse_key_values`：按首个空白或 `=` 切分，跳过空行与无分隔符行。
  - `trim`、`parse_exit`（非负十进制，失败返回 -1）。
- `kDeviceInfoKeys` 固定 5 个设备信息 key（`ro.product.model`、`ro.product.manufacturer`、`ro.build.version.release`、`ro.build.version.sdk`、`ro.serialno`），DeviceManager 逐个执行 `getprop <key>`，不拉全量输出。
- 主机测试新增 `host_tests/actions_tests.cpp` 并接入 `ctest`，覆盖合法/非法包名、非法 namespace/key/value、内嵌 NUL、非 ASCII/UTF-8、`\r`/`\t`、反引号、`|`、`&`、重定向、glob、方括号、前导 `-` 等绕过输入、命令字符串精确断言、解析器空行/前缀/重复/非法行/无分隔符/上限截断。

> 源码核对：参数名 `stdout` 在 ESP-IDF 的新头文件环境下会与标准流宏冲突，因此接口参数命名为 `text`；语义不变。

### 2. DeviceManager 统一异步操作

`firmware/main/app_state.{h,cpp}` 新增/调整：

- `ActionKind` / `ActionRequest` / `ActionView`，以及无容器/无字符串的轻量 `ActionStatus`（`busy/done/failed/seq/exit_code/kind`）；UI 30ms 轮询只调用 `action_status()`，仅在 `seq` 匹配且 `done` 时调用一次 `action_view()` 取结果。
- `submit_action` 在入队前做参数校验，要求当前有已连接会话且同一时刻只有一个 action 在飞；与 `ShellView` 状态独立，复用同一个 worker 线程、同一个 `AdbConnection` 与 shell v2 通道，不新建连接，UI 线程不阻塞。
- `WorkItem` 携带 `seq`；`do_disconnect()` 在 `lock` → `work_lock` 锁序下移除队列中未执行的 Shell/Action 项，把处于 busy 的 shell/action 收口为 `busy=false, done=true, failed=true, error="已断开"`，并释放 `action.pairs/items/text` 占用的堆内存（`seq` 保持单调）。
- `do_action`/`do_shell` 写回前校验 `seq` 一致，不一致丢弃旧结果；`wait_action` 发现 `seq` 被新操作覆盖立即返回 false 并给出「结果已被新操作覆盖」，超时分支仅在 `seq` 匹配时拷贝结果。
- `DeviceInfo` 记录首个非 0 退出码（不被后续 0 覆盖）；整体 15s 总 deadline，每次 `run_shell` 只传剩余时间，循环中检查 `pending_disconnect_id`；console 的 `wait_action` 20s 超时覆盖该 15s 总 deadline。
- `ActionKind` 覆盖设备信息（顺序 5 个 getprop）、包列表（`pm list packages`）、settings get/put/delete、force-stop。
- UART console 新增 `action info | packages | get <ns> <key> | put <ns> <key> <value> | del <ns> <key> | stop <pkg>`，`help` 同步更新；参数后存在多余 token 时提示 usage。

### 3. UI（480×480 圆屏，LVGL 9）

- Device 页新增「快捷操作」入口 → `Screen::Actions`，分组卡片（设备信息 / 应用 / 设置项）；卡片内按钮使用独立底色与描边，与卡片背景区分。
- 设备信息结果页：`key: value` 行内两列式排版，可滚动，自动换行。
- 应用包列表页：`pm list packages` 结果去前缀并按字母序，使用**拖动滚动的虚拟列表**替代每页 5 行翻页：
  - 列表容器 300×256、`LV_OBJ_FLAG_SCROLLABLE`、纵向滚动、隐藏滚动条；固定创建 8 个行按钮（可见约 5 行 + overscan），不随最多 512 个包增长控件数。
  - 用透明不可点击的占位子对象撑出内容高度 `总包数 × 52px`（行高 48 + 间距 4）；监听容器 `LV_EVENT_SCROLL`，按 `lv_obj_get_scroll_y()/52` 重算首行索引并复用行按钮，仅更新 `y` 坐标、文字与当前索引映射。
  - 点击回调通过 `lv_obj_get_user_data` 取行槽位，再查当前 `pkg_row_idx[slot]` 并做越界检查，不依赖创建时捕获的旧索引。
  - 顶部保留总数/已截断提示，保留「返回」按钮（y=406 与圆屏安全区一致）；从包操作页返回时复用已缓存的 `pkg_items` 与滚动位置，不重新拉取，也不会在 ForceStop 忙碌时误报「无法读取」。
- 设置项：5 个常用预设覆盖 system/secure/global（`screen_brightness`、`screen_off_timeout`、`font_scale`、`auto_time`、`mock_location`）；进入后读取当前值，可修改（复用数字键盘并新增 `SettingValue` 模式）或删除（二次确认），结果区显示成功或 stderr/错误+退出码。
  - `SettingPreset::decimal` 生效：整型预设不显示/不允许 `.`，提交前校验全数字；小数预设至少含一位数字、不能只有 `.` 或以 `.` 结尾（允许 `.5` 这类写法），且最多一个 `.`。
- 布局边界：`pair_status`、`pd_name`、`pd_status`、`set_value`、`set_status` 均放入固定高度的纵向可滚动自动换行容器，长文本不压底部按钮；配对页底部按钮行宽 260px、按钮 84px、y=384，下角距圆心约 232px（< 238px 余量）。
- 全局忙碌态：action 在飞时操作按钮禁用/显示「执行中...」，UI 主循环只轮询轻量状态。
- 设计约束：新页面按钮高度均为 48–56px；正文使用 14/16/20px（每页 ≤3 档字号）；错误与结果文本均使用 `LV_LABEL_LONG_MODE_WRAP`。
- 既有 Shell 页逻辑保持不变。

### 4. M3b 遗留修复

- 长错误/状态文本换行：Device 页状态与公钥、配对页状态、包操作与设置页状态均放入有界可滚动容器并换行；二维码目标尺寸 240px，配对按钮行收窄并上移以留出圆屏弧边余量。
- 配对取消尽快收敛：`TcpTransport` 的 connect/read/write 与 `TlsTransport` 的 TLS 握手/读写增加原子取消标志，select 以 100ms 切片检查；`TcpTransport::open` 中 `select < 0` 仅在 `errno == EINTR` 时重试，其他错误立即失败；`start_qr` / `start_code` 启动新会话时置位旧任务的取消标志，使在飞网络操作约 100ms 内退出，不重构配对流程。
- mDNS 过期设备：`wifi_mdns_ready()` 为 false 时不调用 `prune_wifi_tls`，也不累计缺失轮次；`wifi_tls` 设备无论活跃（connecting/authenticating/connected）还是非活跃，均需连续 3 轮 mDNS 缺失才置 `lost`/触发断开（活跃连接以传输层 I/O 断开为准，避免单次 UDP 漏报误踢）；`prune_wifi_tls` 的 `seen` 分支与 `add_wifi_tls` 命中已有条目时同步清 `stale_misses` 与 `lost`；非活跃设备从 lost 恢复时复位为 `discovered` 并清空 `reason`。
- 顺带修正端口键盘打开顺序：先构建键盘再写入 `keypad_device_id`，避免 `close_keypad` 把设备 id 重置为 -1。

## API 决策与取舍

- `parse_packages` 保留输入顺序并去重，排序交给 UI；上限 512 与 `truncated` 标志在纯函数层完成，便于主机测试。
- `parse_key_values` 对无空白/`=` 的行直接跳过，避免把无效行伪装成空值键值。
- Action 失败判定：shell 异常/未连接、`exit_code != 0` 或 stderr 非空均置 `failed`，同时保留 `error` 与 `exit_code` 供 UI/console 展示；`action_error_text` 避免拼出 `exit 1 (exit=1)` 这类重复退出码。
- 包列表采用固定 8 个行按钮的虚拟列表：内容高度由透明占位对象精确撑到 `N × 52px`，滚动事件中按滚动偏移回收行槽位，因此控件数量有界且支持手指拖动滚动，不再需要上一页/下一页。
- `SettingValue` 小数输入允许 `.5`（至少一位数字、不以 `.` 结尾、最多一个 `.`），但禁止孤立 `.`。

## 验证结果

- 主机测试：`protocol_tests`、`crypto_tests`、`connection_tests`、`pairing_tests`、`actions_tests` 共 5 组全部通过（`ctest` 100%）。
- 固件构建：`idf.py build` 通过（增量编译，未 fullclean）。
- `idf.py size`（本轮修复提交相对 `8ae263d`）：
  - bin `0x1d7690`（1,930,896 B），较 `8ae263d` 的 `0x1d6a50`（1,927,760 B）增加 3,136 B；
  - Flash Code 1,304,478 B（+2,992）；
  - Flash Data 493,204 B（+148）；
  - DIRAM 209,095 / 341,760 B（61.18%，+96）；
  - IRAM 16,384 / 16,384 B（不变）。
- 未修改 `firmware/sdkconfig`、`reference/`、`firmware/build/` 源文件。

## 诚实边界

- 主机测试只验证命令构造/输出解析纯函数，不覆盖真机 Android `getprop` / `pm list packages` / `settings` / `am force-stop` 的实际输出格式差异、权限差异与 SELinux 限制。
- 未在真实 ESP32-S3 硬件或 Android 手机上验证触摸布局、圆屏可读性、虚拟列表拖动滚动手感与回收刷新、网络取消时延、mDNS 过期回收和配对流程；上述均只通过代码审查、LVGL 9 源码核对、主机测试与编译验证。
- 虚拟列表的滚动机制已对照 `lv_obj_scroll.c` / `lv_obj_pos.c` 核实：`lv_obj_scroll_by_raw` 会更新滚动偏移、平移子对象坐标并发送 `LV_EVENT_SCROLL`；内容尺寸由子对象 extents 决定，`lv_obj_move_to` 会把滚动偏移计入绝对坐标，因此在滚动回调中 `lv_obj_set_pos` 设置的是内容坐标系坐标。真机触控滚动与点击冲突仍需实机确认。
- mDNS 活跃/非活跃过期阈值均为连续 3 轮查询缺失，实际收敛时间受每轮 mDNS 查询耗时影响，需真机确认不会因偶发丢包误删/误断设备。
- 设置项数字键盘仅提供数字与小数点，适合当前 5 个数值型预设；其他任意字符串设置值需后续扩展输入方式。
