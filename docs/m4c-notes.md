# M4c 实现说明（设备能力协商）

本轮实现 M4「设备能力协商」：解析设备 `A_CNXN` banner 的 `features=` 列表；设备不广告 `shell_v2` 时 shell 退回纯文本 `shell:` 模式（无独立 exit/stderr）；host banner 只广告本固件确实实现的特性。当前没有真机板子与手机，以下内容均为**软件实现 + 主机测试 + 固件构建验证**，未做真机验证。

明确未做（留给下一刀）：CNXN `maxdata` 放大到 64 KiB、sync DATA 分块放大；不改 TLS/配对流程；不重构 UI 页面。

## 实现范围

### 1. `adb_core` banner / features 纯函数层

新增 `firmware/components/adb_core/include/adb_features.h` 与 `src/adb_features.cpp`（无 ESP-IDF 依赖，加入 `adb_core/CMakeLists.txt`）：

- `kMaxBannerLen = 4096`（对齐参考源码 `adb.cpp:338-343` 的 `MAX_PAYLOAD_V1` 上限）、`kMaxFeatures = 64`；头文件显式 `#include <cstddef>`。
- `BannerInfo parse_banner(const std::string &banner)`：按参考源码 `adb.cpp` 的 `parse_banner` 语义解析 `<type>::<key>=<value>;...`，仅保留 `features` 键的逗号分隔 token；token 做去空白、去空 token、去重（保序）。防御性地先把输入截断到 `kMaxBannerLen`，用下标切片代替三次整段 `split`，`parse_features` 在 `kMaxFeatures` 处停止，避免不可信输入把小内部 DRAM 耗尽或触发 $O(N^2)$ 扫描。
- `bool has_feature(const BannerInfo &, const char *name)`；`kFeatureShellV2 = "shell_v2"`（大小写敏感）。
- `std::string host_banner()`：由 `kHostFeatures[]` 生成 host banner，当前返回 `host::features=shell_v2;`。

### 2. `AdbConnection` 与 `run_shell`

- `adb_connection.h` / `src/adb_connection.cpp`：`connect()` 开头清空、收到设备 `A_CNXN` 时用 `parse_banner` 记录设备 banner（先截断到首个 NUL 兼容有/无结尾 NUL 的 banner，再截断到 `kMaxBannerLen`）。`device_banner` 生命周期不变式为「`!ready` 时必为空」：`disconnect()`、`ConnectGuard` 失败回滚、`transfer()` 断连置 `ready = false` 处及授权取消/拒绝分支均同步清空；复用同一 `AdbConnection` 也不会串台。新增只读查询 `device_info()`、`device_has_feature()`、`device_shell_v2()`；仅由持有连接的 worker 线程访问，features 数量很小且有上限，无新堆分配热点与泄漏。
- host banner 由 `host_banner()` 生成；`A_CNXN` 的 `maxdata` 协商与切片未改。
- `ShellResult` 新增 `bool exit_known = false;`（保持既有字段与调用点兼容）。
- `run_shell()`：
  - `device_shell_v2() == true` → `open_stream("shell,v2,raw:" + cmd, ...)` + `decode_shell` 帧解析；收到 `id == 3` 的 1 字节 exit 帧时置 `exit_code` 与 `exit_known = true`；保留 `pending` 非空 / 未收到 exit 帧的 `truncated shell response` 检查与输出上限。
  - `device_shell_v2() == false` → `open_stream("shell:" + cmd, ...)`，收到的原始字节全部累积到 `stdout_text`（PTY 合并 stdout/stderr），不做帧解析；`stderr_text` 为空，`exit_code = -1`，`exit_known = false`。不把退出码伪造成 0。
  - 超时、取消、关闭流与错误文案保持既有语义；`sync:` 通道未动。

### 3. 上层诚实呈现

- `app_state.{h,cpp}`：`ShellView`/`ShellStatus`/`ActionView`/`ActionStatus` 增加 `exit_known`；`do_shell` 透传 `res.exit_known`；`do_action` 仅在 `exit_known` 为真时用 `exit_code != 0` 判失败与生成 `exit N` 文案，纯文本模式按输出内容解析（getprop / pm list packages / settings），不伪造失败或成功退出码；DeviceInfo 聚合多个 `getprop` 时要求全部已知才认定 `exit_known`。
- `ui.cpp`：所有显示退出码的位置按 `exit_known` 分支，未知时不显示数字；`action_error_text()` 在 `!exit_known` 且 `error` 非空时直接返回该错误（超时/断线/参数错误不再拼接「设备不支持 shell_v2」），仅 `error` 为空时返回 `"操作失败"`；纯文本模式下 `ForceStop`/`SettingsPut`/`SettingsDelete` 改用 `COL_WARN` 中性文案「命令已发送（退出码未知）」，把 `av.text` 截断到 120 字节并在状态区展示，且不把 `set_current_value` 乐观改写成新值或 `(已删除)`（显示「当前值: 待确认（请重新读取）」），仅 `exit_known == true` 时才显示绿色成功文案。
- `ui.cpp` 文本更新：`update_shell_screen()` 的 `shell_status` 缓存上次文案 `shell_status_text`，仅在文案变化时调用 `lv_label_set_text`（真正的边沿更新，不新增控件、不每 tick 重建控件）；其他状态区沿用既有 30 ms 轮询。
- `console.cpp`：`shell` 与 `action` 结果均先判断 `!error.empty()` 打印 `error: ...`，否则再按 `exit_known` 输出 `exit=%d` 或 `exit unknown (device does not support shell_v2)`；无新命令，`help` 不变。
- 设备详情页未新增能力标签行（非必需，避免增加控件数量与快照字段）。

### 4. 主机测试

`host_tests/connection_tests.cpp`：扩展 `FakeTransport` 记录首包 host banner、设备 `A_CNXN` banner（`cnxn_banner`，默认 `device::features=shell_v2;`）与 `A_OPEN` 服务串（`opened_service`），并支持返回纯文本 shell 字节；新增：

1. v2 路径精确断言 `opened_service == "shell,v2,raw:id"`、`device_shell_v2()`、`exit_known == true`、stdout/stderr/exit_code 与既有语义一致。
2. 纯文本退回遍历 `features=cmd;` / 无 `features=` 键 / 空 banner / `features=;` 四种设备 banner，断言 `opened_service == "shell:id"`、原始字节作为 stdout、`exit_known == false`、`exit_code == -1`（不是 0）。
3. `parse_banner` 表驱动用例：多 features、多段 `features=`、尾随 `;`、空 token、带空格、重复项、无 `features=` 键、空串、值里含 `=`、props 中含 `:`。
4. host banner 精确断言 `host::features=shell_v2;`，并解析断言 features 集合只有 `shell_v2`。
5. 既有 `shell:id` 超时用例仍用 `open_stream("shell:id", 0)` 直接测超时，不依赖 features 协商，保持原样。
6. v2 模式无 `id==3` exit 帧/残留半帧抛 `truncated shell response`；纯文本模式空输出或以类 v2 帧头字节 `{1,5,0,0,0}` 结尾均正常返回 `exit_known == false` 不抛异常。
7. `device_banner` 生命周期：带 `shell_v2` 连接 → `disconnect()` → `device_shell_v2() == false` → 再连无 `shell_v2` 设备退回 `shell:`；`emit(Connected)` 回调抛异常时 `ConnectGuard` 回滚清空 banner。
8. `A_CNXN` banner 带 NUL 结尾 + NUL 后脏字节仅解析 NUL 之前内容；超长 banner / 超 64 token 在 `connect()` 与 `parse_banner()` 中触发上限保护（不崩、行为确定）。
9. `parse_banner` 边界：`SHELL_V2` 大小写敏感不匹配、`features=shell_v2;features=;` → 空集、`features=a=b;` → 空集、`info.type` 断言。

## AOSP 对照结论（以参考源码为准）

| 议题 | 源码位置与结论 | 本实现 |
|---|---|---|
| banner 解析 | `adb.cpp:351-405`：按 `:` 切分取 `pieces[2]` 作为属性段；按 `;` 切分并跳过空段；每段按 `=` 切分且**必须恰好 2 段**，否则整段忽略；`key == "features"` 时调用 `SetFeatures(value)` | 一致 |
| 多段 `features=` | `adb.cpp:379-381` + `transport.cpp:1268-1271`：`SetFeatures` 直接覆盖，**后段覆盖前段，不合并**；无 `features=` 键或空 banner 时特性集为空 | 一致（表驱动用例断言 `features=shell_v2;features=cmd;` → 仅 `cmd`） |
| 尾随 `;` / 空段 | `adb.cpp:366-367`：`prop.empty()` 时空属性段跳过 | 一致 |
| 值里含 `=` | `adb.cpp:368-369`：`Split(prop, "=").size() != 2` 时 `continue`，**整段被忽略**（例如 `ro.product.name=a=b;` 不设置 product；同一 banner 中另一段 `features=shell_v2;` 仍生效） | 一致 |
| 属性段含 `:` | `adb.cpp:356,363`：只取 `pieces[2]`，其后 `:` 之后的内容被截断 | 一致（记录为行为边界） |
| `features` token 切分 | `transport.cpp:1247-1253`：`StringToFeatureSet` 直接 `Split(value, ",")`，**不 trim、不去空、不去重** | 与简报要求一致做 trim/去空/去重；对合法 AOSP banner 是向下兼容的超集，差异见下节 |
| shell 服务串选择 | `commandline.cpp:696-795`：`use_shell_protocol = CanUseFeature(*features, kFeatureShell2)`；`!use_shell_protocol` 时 `shell_type_arg` 强制为空，服务串为 `shell:<cmd>`；`commandline.cpp:774-784` 明确 raw 模式只在 shell_v2 下可用，**不存在 `shell,raw:` 的纯文本退回** | 一致：`shell,v2,raw:<cmd>` / `shell:<cmd>` |
| 纯文本输出与退出码 | `commandline.cpp:326-350`：`use_shell_protocol == false` 时只 `adb_read` 并写到 stdout，`exit_code` 保持默认 0（仅为 CLI 返回值，非设备真实退出码）；v2 时 `id == 3` 帧给出 `uint8_t` 退出码（`commandline.cpp:297-324`）；`shell_protocol.h:44-58` 定义帧 id 1/2/3 | 本实现不伪造 0，改以 `exit_known = false` 与 `exit_code = -1` 表示未知，上层如实标注 |
| host banner 特性集 | `adb.cpp:294-316` 用 `Join(connection_properties, ';')` 生成 `<type>::features=<逗号分隔>`，**不带尾分号**；`transport.cpp:1197-1241` 列出 client 支持特性 | 仅广告 `shell_v2`，但**带尾分号** `host::features=shell_v2;`；见下节说明（尾分号用于隔离追加的 `\0`） |
| banner 长度上限 | `adb.cpp:337-343`：`send_connect()` 限制连接 banner 不超过 `MAX_PAYLOAD_V1`（4096 B），超限直接 `LOG(FATAL)` | `kMaxBannerLen = 4096`；`connect()` 先取 NUL 再截断到 4096，`parse_banner()` 内部同样截断（超限行为：截断而非拒绝），`kMaxFeatures = 64` |

## 纯文本退回语义

- 服务串：`shell:<cmd>`（PTY，非 `shell,raw:<cmd>`）。设备端 stdout 与 stderr 在 PTY 中合并，均进入 `stdout_text`；`stderr_text` 为空。
- `exit_known = false`、`exit_code = -1`。上层不得把 `-1` 当成「命令失败」或把 0 当成「命令成功」，只按输出内容判断并以「退出码未知」文案呈现；写操作（`ForceStop`/`SettingsPut`/`SettingsDelete`）只用中性「命令已发送（退出码未知）」+ `COL_WARN`，不宣称「已停止/修改成功/已删除」，不乐观改写本地当前值，并在状态区展示截断后的设备输出以防吞掉合并进 stdout 的错误。
- 原始字节不做 `decode_shell` 帧解析（避免把普通数字输出误判为 v2 帧头）。
- PTY 可能带来 `\r\n` 换行与命令回显，纯文本模式下的输出清洗依赖上层 `trim`/`parse_packages`；真机行为未验证。

## host banner 广告清单与理由

当前 `kHostFeatures = {"shell_v2"}`，host banner 为 `host::features=shell_v2;`：

- `shell_v2`：本固件实现完整的 v2 帧解析（`id=1` stdout、`id=2` stderr、`id=3` 1 字节 exit）、输出上限、截断检测，并在 `read_stream` 收到 `A_CLSE` 时回 `A_CLSE` 关闭流，与 `AOSP` 的 `ShellProtocol` 帧格式一致，故保留广告。
- 不广告 `cmd`、`stat_v2`、`ls_v2`、`fixed_push_mkdir`、`sendrecv_v2`、`abb` 等：本固件未实现这些服务或协议扩展；sync 仍为 v1，push 目录依赖设备端自动创建。
- 若未来本端 v2 路径收敛（例如 close 时序/交互输入不完整），应同步从 `kHostFeatures` 移除并让 `run_shell` 门控，但本轮核对后无需回退。
- **尾分号的事实与理由**：参考源码 `adb.cpp:294-316` 用 `Join(connection_properties, ';')`，实际**不带**尾分号（AOSP 自己也不追加 `\0`，`adb.cpp:409-412` 按 payload 长度构造 `std::string`）；本实现 `host_banner()` 返回 `host::features=shell_v2;` 带尾分号，是因为 `adb_connection.cpp:153` 在 banner 后追加 `\0`。若无尾分号，最后一个属性段会是 `features=shell_v2\0`，使 `\0` 污染最后一个 feature token；有尾分号时 `\0` 被切成独立的下一属性段（长度为 1，**非空**，所以不是被 `prop.empty()` 跳过），而是被 `adb.cpp:368-369` 的 `key_value.size() != 2`（`"\0"` 无 `=`）跳过，解析结果仍为 `{"shell_v2"}`。

## 与简报的冲突与取舍

1. **纯文本前缀**：简报要求读源码确定 `shell:` vs `shell,raw:`。源码 `commandline.cpp:774-784` 明确 `!use_shell_protocol` 时只能用空 type 参数（PTY），即 `shell:<cmd>`；`shell,raw:` 依赖 shell_v2。故采用 `shell:`。
2. **token 规范化**：简报要求「去空白、去空 token、去重」，而参考源码 `StringToFeatureSet` 直接按逗号切分不 trim/去重。按简报实现规范化，并在表驱动测试中同时覆盖带空格、空 token、重复项；对符合 AOSP 格式的 banner 语义一致。
3. **host banner 保持 `shell_v2`**：先核对 `run_shell`/`shell_protocol.*` 的 v2 帧、exit 码、stderr、close 时序均齐备，故未走「不广告 + 门控本地 v2」的备选路径，维持既有 host banner 内容但改为由特性清单生成并加精确断言。
4. **既有 `shell:id` 用例**：`connection_tests.cpp` 中的 `c.open_stream("shell:id", 0)` 是 `open_stream` 层的超时用例，不经过 `run_shell` 与 features 协商，保持原样；`run_shell` 的既有 v2 用例随 FakeTransport 默认 banner 显式广告 `shell_v2` 继续覆盖 v2 语义。
5. **host banner 尾分号**：与参考源码 `adb.cpp:314-316` 的无尾分号格式不同，本实现保留尾分号以隔离追加的 `\0`（见上节），并在精确断言中固定为 `host::features=shell_v2;`。
6. **超长 banner 行为**：参考源码 `adb.cpp:340-343` 对超 4096 B 连接 banner 直接 `LOG(FATAL)`；本实现选择**截断**到 `kMaxBannerLen = 4096`（先取 NUL）并限制 features 至 `kMaxFeatures = 64`，不对等端异常输入主动终止本端，避免内部 DRAM 耗尽与 $O(N^2)$ 卡死。

## 验证结果

- 主机测试（6 组全绿，尾 15 行原始输出）：

```
    Start 1: protocol_tests
1/6 Test #1: protocol_tests ...................   Passed    0.01 sec
    Start 2: crypto_tests
2/6 Test #2: crypto_tests .....................   Passed    0.07 sec
    Start 3: connection_tests
3/6 Test #3: connection_tests .................   Passed    1.02 sec
    Start 4: pairing_tests
4/6 Test #4: pairing_tests ....................   Passed    0.49 sec
    Start 5: actions_tests
5/6 Test #5: actions_tests ....................   Passed    0.00 sec
    Start 6: sync_tests
6/6 Test #6: sync_tests .......................   Passed    0.01 sec

100% tests passed, 0 tests failed out of 6

Total Test time (real) =   1.62 sec
```

- 固件构建（含本轮审查修复）：`BUILD_EXIT=0`；`esp32_adb_host.bin` `0x1f00a0`（2,031,776 B，分区余 52%）；Flash Code 1,385,386 B，Flash Data 512,912 B，DIRAM 210,199 / 341,760 B（61.5%），IRAM 16,384 / 16,384 B（100%）。构建无新增警告；未 fullclean，同一时间仅一个编译进程。

## 第二轮只读审查修复（2026-12-25）

第二轮异引擎只读审查（针对修复轮 `854f3b0..700fb82`）提出 1 个 P1 与 2 个 P2，均已处理：

1. **P1 `action_unknown_text()` UTF-8 截断**（`ui.cpp`）：原实现无条件弹出尾部续字节，会截毁完整多字节字符并留下悬空 UTF-8 首字节。改为按 UTF-8 码点前向拷贝（ASCII=1 / 2–4 字节按首字节判定，校验续字节，超 `kMaxExcerpt = 120` 即停在字符边界，截断尾部与非法字节丢弃不输出）。替换字节仍按 CR/LF→空格归一。用独立主机程序验证：短中文原样保留、恰好 120 字节、121 字节截断、119 ASCII+3 字节字符丢弃、CRLF 与非法字节处理均产出合法 UTF-8。
2. **P2 纯文本 `Packages` 空列表静默显示「共 0 个」**：纯文本 `shell:` 模式无退出码、stderr 并入 stdout，命令报错文本会被 `parse_packages()` 过滤，因此 `pkg_error` 为空并显示「共 0 个 / (无应用)」。现新增 `pkg_exit_known`（跟随 `ActionView.exit_known`，切换/覆盖时复位），未知退出码时计数文案追加「（退出码未知）」、空态显示「(无应用，退出码未知)」。仍无法恢复被过滤的命令错误文本（无 `shell_v2` 时设备不提供退出码与 stderr 分离），此限制如实记录。
3. **P2 三处回归测试未命中目标分支**（`host_tests/connection_tests.cpp`）：`v2 残留半帧` 改为「有效 exit 帧 + 尾部不完整字节 `{1,5,0}`」以命中 `pending` 非空分支；NUL 测试改为 `device::features=shell_v2\0;features=cmd;`（若去掉 NUL 截断，`\0` 会污染 token 且后段 `features=cmd` 覆盖，用例必败）；超长 banner 用例改为精确断言截断后的 feature 长度（`kMaxBannerLen - 26`）并新增「`shell_v2` 位于 4096 之后不被解析」用例；另补 `features=shell_v2;features=a=b;` 保留前值的表驱动用例。
4. **P3** `adb_connection.cpp` 的 NUL 查找范围收口到前 `kMaxBannerLen` 字节，不再线性扫描整个 `A_CNXN` payload；本文档尾分号说明的 AOSP 行号与跳过原因（`key_value.size() != 2` 而非 `prop.empty()`）已更正。

验证（软件/构建层面）：`ctest` 6/6 通过；`idf.py build` `BUILD_EXIT=0`，`esp32_adb_host.bin` `0x1f0190`，Flash Code 1,385,578 B，Flash Data 512,960 B，DIRAM 210,199 B，无编译警告。仍**无真机验证**。

## 诚实边界

- **无真机板子/手机**：以上仅为软件实现、主机测试与固件构建验证，未做任何真机验证。
- 真实手机（Android 各版本 / 各厂商）是否在 `A_CNXN` banner 中广告 `shell_v2`、广告的具体 features 字符串形态、以及纯文本 `shell:` 退回在真机上的 PTY 输出（`\r\n`、回显、stderr 合并）与命令失败表现，均**未验证**。
- UI 文案在 480×480 圆屏上的换行与可读性、触摸目标实际手感、长错误文本显示均未上板验证。
- 主机测试使用脚本化假 transport，不覆盖真实 `adbd` 的 banner 与 shell 服务行为。

## 留给主控的接板核对项

1. 明文 Wi-Fi / TLS 无线调试 / USB 分别连接真机，抓取设备 `A_CNXN` banner，确认 `features=` 列表与 `shell_v2` 是否存在。
2. 有 `shell_v2` 的设备：执行 `getprop`、`pm list packages`、`settings get/put/delete`、`am force-stop`、带非零退出的 shell 命令，核对 stdout/stderr/exit 分离及 UI 数字退出码。
3. 无 `shell_v2` 的设备（或构造无 `shell_v2` banner 的假设备）：核对 host 发出 `shell:<cmd>`，纯文本输出是否含 `\r\n`/回显，UI/console 是否显示「退出码未知（设备不支持 shell_v2）」且未把退出码当 0 成功；检查 `parse_packages`/`trim` 对 PTY 输出的清洗效果。
4. 核对 host 首包 banner 仍为 `host::features=shell_v2;`，且真实 `adbd` 接受；确认未因额外特性广告导致兼容问题。
5. 圆屏检查 Shell 页、DeviceInfo/Packages/Setting/FORCE STOP 结果页在长文本与「退出码未知」文案下的换行、可读性与触控区域。
