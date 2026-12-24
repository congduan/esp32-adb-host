# M3 首次授权提示 UI 实现说明

本轮在 `c3a897f` 之上实现 M3 未完成项「首次授权提示 UI」：授权等待窗口、可取消握手、DeviceManager 授权状态与圆屏授权提示页。**没有板子与手机，本轮仅做软件实现、主机测试与固件构建验证；以下真机相关项均未验证。**

## 1. 授权等待窗口（`adb_core`）

- `AdbConnection::connect(int timeout_ms = 10000, int auth_wait_ms = 0)`：
  - `timeout_ms` 仍覆盖普通握手阶段（TCP/TLS 升级、CNXN、首轮 AUTH 签名）。
  - 第二次收到 `A_AUTH/AUTH_TOKEN` 后发送一次 `A_AUTH/AUTH_RSAPUBLICKEY`，随后把 deadline **重置**为 `now + auth_wait_ms`；`auth_wait_ms <= 0` 使用头文件常量 `adb::kAuthWaitMs = 60000`。因此总等待窗口 = 常规握手超时 + 用户授权窗口，用户在手机上点「允许」的时间不再被压进原来的 10s。
  - 发出公钥后设备若发 `A_CNXN`，正常进入 `Connected`。
  - 授权阶段超时抛出 `ADB authorization timeout: 等待手机确认授权超时`（含「授权」），与普通 `ADB timeout` 区分。
  - 发出公钥后再次收到 `A_AUTH/AUTH_TOKEN` 视为拒绝/未确认，抛出 `ADB authorization denied: 手机端拒绝或未确认授权`；公钥发送次数上限为 1，不再无限重发。按 AOSP `adbd` 语义，用户在手机弹窗点「拒绝」通常表现为静默直至授权超时或对端断开，不一定再发第三个 `AUTH_TOKEN`；该分支作为防无限重发与异常设备保护。
  - 发出公钥后再收到 `A_STLS` 按协议错误拒绝（`A_STLS` 只允许出现在未签名、未发公钥之前）。发出公钥后任何异常退出路径都由 `connect()` 内的 RAII guard 复位授权状态并关闭 transport。
  - 新增 `HandshakeEvent::AwaitingAuthorization`（在 `PublicKeySent` 之后、`Connected` 之前发出），并暴露只读 `awaiting_authorization()` 与 `auth_wait_remaining_ms()`。
- 取消：
  - `set_cancel_check(bool (*cb)(void *), void *ctx)`（无宿主依赖，仅函数指针 + 上下文）。
  - 授权等待期间 `transfer()` 以 `kAuthSliceMs = 250ms` 分片调用 `ITransport::read`（仅读路径分片，写路径不受影响），每片前后检查取消回调与 deadline。真实 TCP/TLS transport 的 `read` 会按传入的毫秒数阻塞（≤250ms），因此取消后 `connect()` 最迟约 250ms 返回并抛出 `ADB authorization cancelled: 已取消等待授权`（含「取消」/`cancel`）。
  - **普通阶段语义不变**：非授权等待期间 `transfer()` 仍以完整剩余 deadline 调用 transport，超时/关闭仍抛 `ADB transport timeout/closed`；`shell`/`sync` 流读写路径未改动。
  - 说明：`UsbAdbTransport::io` 目前在单次读超时时会把自身标记为断开并返回 0，因此分片读对 USB 路径会在首片（约 250ms）超时后表现为传输断开；USB-OTG 完整接入仍为 ROADMAP 未完成项，接板验证时需一并调整 USB transport 的超时语义。TCP/TLS 路径不受此限制。
  - `connect(timeout_ms)` 单参数旧调用保持兼容。

## 2. DeviceManager 授权状态与取消

- 新增轻量结构 `AuthPrompt { bool pending; uint32_t seq; int device_id; int seconds_left; }` 与 `auth_prompt() const`；不含 `string`/`vector`，供 UI 每 30ms 轮询。`seconds_left` 由 worker 记录的授权 deadline 向上取整计算。
- `handle_adb_event`：
  - `PublicKeySent` → `DeviceState::authenticating`，reason `"请在手机上允许 USB 调试"`（列表/详情页原状态文字保留）。
  - `AwaitingAuthorization` → 同上并置 `auth_prompt_.pending = true`、`device_id = connecting_id`、`++seq`、记录 deadline（`adb::kAuthWaitMs`）。
  - `Connected` → 清 pending 并进入 `connected`。
- `do_connect` 调用 `connect(10000, adb::kAuthWaitMs)` 并注册取消回调（检查 `connect_cancel` 原子标志、`pending_disconnect_id` 与授权等待期间设备丢失时写入的 `lost_connect_id`）。`handle_adb_event` 在取消/待断开/丢失期间忽略正向状态推进，避免已取消连接重新置回 `auth_prompt_.pending` 或误入 `connected`；`AdbConnection::connect()` 收到 `A_CNXN` 返回前与 `do_connect` 成功返回后也会复查取消标志，已取消时统一走取消收口，不设置 `session_id`、不执行 `getprop`。
- `disconnect()`：置 `connect_cancel`（及既有 `file_cancel`），立即清 `auth_prompt_.pending`，并入队 Disconnect。授权等待中的 `connect` 在 ≤250ms 内抛出取消错误，worker 将设备收口为 `disconnected`、reason `"已取消等待授权"`；随后执行的 `do_disconnect()` 通过 `cancelled_connect_id/cancelled_connect_reason` 保留该状态与文字（不会被重置成无 reason 的 discovered），并复位 `connect_cancel` 与 `lost_connect_id`。取消后设备回到可再次 `connect()` 的状态（`is_active` 不再成立）；`connect()` 仅在持锁并通过全部校验、确定入队新 `Connect` 时才清掉取消标志与保留文字，并在 `session_id == 0` 时丢弃队列中尚未消费的旧 `Disconnect`，`do_connect()` 入口也会把非 lost 设备显式置回 `connecting`，避免旧 `Disconnect` 抹掉新连接的连接中状态。
- 超时/拒绝走 `fail_device` → `error` + `"握手失败: ADB authorization timeout/denied: ..."`，同时清 `auth_prompt_.pending`。

## 3. UI 页面流转（480×480 圆屏，LVGL 9）

- 新增 `Screen::AuthPrompt`，在 `task()` 轮询分发中补齐分支。
- 进入：`Screen::Device` 每 30ms 调用 `auth_prompt()`，当 `pending && device_id == current_id` 时 `show_auth_prompt(current_id)`；边沿由 `pending` 状态驱动，不会每 tick 重建页面。
- 页面共创建 10 个 LVGL 对象（根屏 + 5 个标签 + 失败原因文本框容器及其子标签 + 按钮及其子标签；不含根屏为 9 个）：标题「等待手机授权」、设备名（单行省略号截断，固定高度）、主机公钥指纹（`key_info().fingerprint`，16 位十六进制按 2 行显示，14px）、两行指引文案、倒计时 `剩余 Ns`、失败原因文本框（可换行/滚动）、底部单个按钮（含子标签）。
  - 按钮在等待时为「取消」（180×52px，高/宽均 ≥48px）；点击 → `manager->disconnect()` 并立即回 Device 页（Device 页保留状态文字，取消收口后显示「已取消等待授权」，连接按钮恢复可用）。
  - 倒计时只在秒数变化时 `lv_label_set_text`；其余标签仅在文本变化/边沿更新，不重建控件、不调用 `lv_obj_delete_async` 清理轮询页（仅页面切换沿用既有 `replace()` 异步删除旧屏）。
  - 缓存 `AuthPrompt::seq`；`seq` 变化时重置倒计时秒数缓存、失败态并刷新设备名/公钥指纹，避免上一轮失败态残留。
- 离开：
  - 设备进入 `connected` → 自动回 Device 详情页（与 Shell/Actions/Files 等页面返回 Device 的导航一致）。
  - `error`/`disconnected`（授权超时或手机拒绝）或 `d->lost` → 隐藏倒计时，显示失败原因（`lost` 显示「设备已丢失」），底部按钮切换为「返回」且始终可点，点击回 Device 详情页。
  - `d->state == discovered`：尚未进入失败态时直接回 Device 详情页；已处于失败态时保持「返回」按钮可点（不禁用），避免页面死锁。
  - 若 `pending` 已清但状态仍在 `connecting/authenticating`（失败收口前的短暂窗口），按钮临时禁用，等待下一次轮询确定结果，避免页面抖动；仅在 `connecting/authenticating` 状态禁用按钮。
- 设备从列表消失时回 `Screen::List`（沿用现有页面处理）。
- Device 页原有 reason/状态显示保持不变，授权中在列表/详情仍可见「请在手机上允许 USB 调试」。

## 4. 主机测试

`host_tests/connection_tests.cpp` 新增 `AuthScriptTransport`（可脚本化延迟 CNXN / 静默 / 拒绝 / 非预期包 / 公钥后 STLS）与 6 组用例：

1. 延迟授权：`connect(200, 2000)`，公钥后 300ms 才发 CNXN → 成功；事件序列为 `Token, SignatureSent, Token, PublicKeySent, AwaitingAuthorization, Connected`；总耗时 > 200ms（证明确实延长了窗口）；`AwaitingAuthorization` 回调内 `awaiting_authorization()==true` 且剩余毫秒 >0；断言公钥发出后传给 `read` 的最大毫秒数 ≤250（证明 250ms 分片生效）。
2. 授权超时：公钥后静默，`connect(100, 150)` → 抛错含「授权」与 `authorization timeout`，耗时 ≥120ms 且 <2s，且 `awaiting_authorization()==false`、`auth_wait_remaining_ms()==0`、transport 已关闭。
3. 拒绝：公钥后再发 `AUTH_TOKEN` → 抛错含 `denied`/「授权」，`AUTH_RSAPUBLICKEY` 写包计数 == 1，授权状态复位且 transport 已关闭。
4. 非预期包/公钥后 `A_STLS`：授权等待中收到 `A_AUTH`（arg0 非 `AUTH_TOKEN`）或 `A_STLS` → 抛错且 `awaiting_authorization()==false`、`auth_wait_remaining_ms()==0`、transport 已关闭（覆盖异常路径复位与关传输）。
5. 取消：公钥后静默，独立线程约 50ms 后置原子取消标志，`connect(1000, 5000)` → 抛错含 `cancel`/「取消」，总耗时 <600ms，授权状态复位且 transport 已关闭。
6. 既有 6 组 ctest 全部通过；`connection_tests` 中原 `double_fallback` 断言（期望重发公钥并连接成功）对应本轮要修复的旧无限重发行为，已改为断言拒绝错误且公钥只发一次；fallback 事件期望补入 `AwaitingAuthorization`；删除了 `FakeTransport` 中不可达的 `step == 5` 分支。

## 5. 验证边界（无真机，未验证）

以下必须在真机确认，当前**均未验证**：

1. 手机端首次连接时是否真实弹出「允许 USB 调试」弹窗，以及 Android 版本/ROM 差异。
2. 点「允许」后设备是否在 60s 窗口内发送 `A_CNXN`，连接是否进入 connected 并回 Device 页。
3. 手机弹窗显示的 RSA 指纹/密钥信息与页面显示的 16 位主机公钥指纹能否人工比对（当前指纹为 ADB base64 公钥 SHA-256 前 16 位十六进制，手机弹窗格式可能不同）。
4. 点「拒绝」或取消勾选后再次收到 `AUTH_TOKEN` 的错误提示与状态收口（注意 AOSP `adbd` 点拒绝通常表现为静默直至超时或断开，不一定再发第三个 `AUTH_TOKEN`，真机大概率走授权超时/断连分支）。
5. 授权等待期间点「取消」的实际时序（目标 ≤1s 回到 Device 页并可重新连接），以及真实 TCP/TLS/USB transport 的 250ms 分片读行为；USB 路径受 `UsbAdbTransport` 单次读超时即断开语义影响，会在首片约 250ms 后表现为断开，需接板时处理。
6. 圆屏上标题/设备名/指纹/两行指引/倒计时/长错误原因的实际可读性、换行与触摸命中区域（≥48px），以及 LVGL 堆占用是否仍有余量。
