# M4d 实现说明（64 KiB 传输包长与 sync DATA 分块放大）

本轮实现 M4「传输包长：`A_CNXN` `maxdata` 4 KiB → 64 KiB（有 `shell_v2` 才放大，老设备保持 4 KiB），sync DATA 分块同步放大，缓冲走 PSRAM」。当前没有真机板子与手机，以下内容均为**软件实现 + 主机测试 + 固件构建验证**，未做真机验证。

## 1. 改动清单

| 文件 | 位置 | 内容 |
|---|---|---|
| `firmware/components/adb_core/include/adb_connection.h` | `:27-37`、`:49`、`:99-102` | 新增 `kMaxDataV1 = 4096`、`kMaxDataV2 = 64 * 1024` 与双轨规则注释；`maxdata` 默认 `kMaxDataV1`；新增只读访问器 `effective_maxdata()` |
| `firmware/components/adb_core/src/adb_connection.cpp` | `:128`、`:140-159`、`:208-210`、`:259`、`:41/:55/:76`、`:102-106` | host `A_CNXN` `arg1 = kMaxDataV2`（65536）；banner 长度仍校验 `<= kMaxBannerLen`（4096）；收到设备 `A_CNXN` 后按双轨规则计算 `maxdata`；`connect()` 开头、`ConnectGuard` 回滚、`disconnect()` 与 `transfer()` 各失败分支均复位 `maxdata = kMaxDataV1`；`receive()` 头校验收紧到 `kMaxDataV2`（对齐 AOSP `check_header()`） |
| `firmware/components/adb_core/include/sync_protocol.h` | `:26-33`、`:94-111`、`:122-131` | `kSyncChunkSize = 8192` 保留为默认值，新增 `kSyncChunkMax = kSyncDataMax`（64 KiB）、`SyncBuffer`、`sync_chunk_size()`、`SyncTransferOptions::for_maxdata()`；`sync_push`/`sync_pull` 追加可选 `options` 参数（旧调用不变） |
| `firmware/components/adb_core/src/sync_protocol.cpp` | `:167-193`、`:363-395`、`:435-455` | 分块钳到 `[1, 64 KiB]`（`for_maxdata(0)` 取保守 4 KiB）；`SyncScratch` 优先使用外部缓冲，否则分配有界 `std::vector`；push 源读 / pull 落盘缓冲均按该 chunk 分配；`sync_push` 校验 `src.read()` 不超返 |
| `firmware/main/app_state.cpp` | `:8`、`:24-44`、`:1534-1548`、`:1568-1569`、`:1596-1599` | ESP-IDF 边界新增 RAII `PsramScratch`（`heap_caps_malloc(n, MALLOC_CAP_SPIRAM)`，仅 `n > 4096`）；按 `conn->effective_maxdata()` 派生 `SyncTransferOptions` 并传给 `sync_pull`/`sync_push`；PSRAM 分配失败时把 chunk 降回 4 KiB 并打 warning（不回落 64 KiB 内部堆向量） |
| `host_tests/connection_tests.cpp` | `:61-67`、`:123-138`、`:150-155`、`:754-960` | `FakeTransport` 记录 host `arg1`、支持配置设备 `arg1` 与记录每包 `A_WRTE`；新增 CNXN 广告、双轨协商、64K `write_stream` 切片、`open_stream` 边界、`arg1=0` 拒绝、`arg1=0xffffffff` 钳位、非 v2 保持 4 KiB、重连不残留放大值、传输失败复位 `maxdata`、>64 KiB 收包拒绝测试 |
| `host_tests/sync_tests.cpp` | `:550-663` | 新增 chunk 钳位/派生（含 `sync_chunk_size(1)` 与 `for_maxdata(0)`）、64 KiB / 64 KiB+1 / >64 KiB 往返逐字节一致、超限钳到 64 KiB、外部 scratch 实际写入与过小缓冲哨兵不被越界写、4 KiB 传统路径测试 |
| `ROADMAP.md` / `CHANGELOG.md` | — | 勾选 M4d 并标注「软件/构建通过，真机待验证」；Unreleased 补条目 |

`sdkconfig.defaults` 未改：已有 `CONFIG_SPIRAM=y`、`CONFIG_SPIRAM_MODE_OCT=y`、`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096`（`:3-5`、`:27`）。

## 2. AOSP 对照与双轨依据（已读源码复核）

| 议题 | 参考源码位置与结论 | 本实现 |
|---|---|---|
| host `A_CNXN` `arg1` | `adb.cpp:327-349` `send_connect()`：`cp->msg.arg1 = t->get_max_payload()`；`transport.h:284` 默认 `max_payload = MAX_PAYLOAD`（`adb.h:34` = 1 MiB） | `arg1 = kMaxDataV2 = 65536`；不再把 host 能力压到 4096 |
| banner 文本上限 | `adb.h:33` `MAX_PAYLOAD_V1 = 4*1024`；`adb.cpp:338-343` 仅限制 `connection_str.length() > MAX_PAYLOAD_V1`（**是 banner 文本上限，不是 arg1 上限**），因对端容量未知 | `host_banner()` = `host::features=shell_v2;`（23 B + NUL = 24 B）；`connect()` 显式校验 `b.size() <= kMaxBannerLen`（4096） |
| 设备侧收敛 | `adb.cpp:407-412` `handle_new_connection()` 调 `t->update_version(p->msg.arg0, p->msg.arg1)`；`transport.cpp:1172-1175` `max_payload = std::min(payload, MAX_PAYLOAD)`；`transport.cpp:1692-1706` `check_header()` 拒绝 `data_length > get_max_payload()`；`transport.cpp:1185-1187` `get_max_payload()` | 设备按 `min(65536, 设备自身 MAX_PAYLOAD)` 收敛；对 AOSP `adbd`（MAX_PAYLOAD = 1 MiB）即 65536；对旧 `adbd`（若其上限为 4096）即 4096 |
| 老设备服务串长度 | `client/commandline.cpp:628-633` 只限制 CLI 侧 `shell` 服务串长度，并不控制 `atransport::max_payload`；本实现**主动**把整个连接的 `maxdata` 按 `shell_v2` 双轨收紧，语义上更保守，出处仅作参照 | 无 `shell_v2` 时 `maxdata` 锁 4096，`open_stream` 的 `s.size() + 1 > maxdata` 保留 4096 上限，纯文本 `shell:` 不受影响 |
| 我们的 peer 上限 | 本实现 `kMaxDataV2 = 64 KiB` 低于 AOSP `MAX_PAYLOAD = 1 MiB` | 收到设备 `A_CNXN` 后 `peer_max = min(p.arg1, 65536)`；广告 1 MiB 的设备也钳到 65536 |
| sync DATA 上限 | `sync_protocol.h:27` `kSyncDataMax = 64 * 1024`（AOSP `SYNC_DATA_MAX`）；`sync_protocol.cpp:28-37` `encode_sync()` 与 `:38-50` `decode_sync()` 均拒绝 >64 KiB | chunk 上限 `kSyncChunkMax = kSyncDataMax`，DATA 帧不会超过 AOSP 固定上限 |

### 为何对老设备也安全（以及相反的证据边界）

1. `A_CNXN` 握手包本身只有 24 B payload，远小于任何版本 adbd 的 4096 B 接收上限；把 `arg1` 提升到 65536 **不会**让握手包本身变大，也不会在收到设备 `A_CNXN` 之前发送大于 4096 B 的包。
2. AOSP `transport.cpp:1174` 与 `1699-1703` 证实现代 adbd 收到 `arg1` 后按 `min(payload, MAX_PAYLOAD)` 收敛并用该值做 `check_header()`；即 adbd 绝不会被迫接收超过自身上限的包。
3. 对真正只支持 `MAX_PAYLOAD_V1 = 4096` 的旧 adbd，其回发的 `A_CNXN arg1` 也为 4096；本实现双轨规则把 `maxdata` 锁在 4096，后续 `A_OPEN` / `A_WRTE` 均不超过 4096 B。
4. **相反的证据 / 未覆盖边界（如实记录）**：参考源码中没有旧版 adbd 对 `A_CNXN.arg1 > 4096` 直接报错或断连的逻辑，但 `reference/` 只含当前 AOSP 树，无法覆盖所有历史厂商 ROM 与定制 adbd；本实现没有真机验证，因此「老设备也安全」是基于 AOSP `min` 收敛语义与握手时序的推断，不是真机实测结论。若某定制 adbd 把 `arg1` 当硬上限校验，会在握手阶段暴露，届时可回退为按 banner `shell_v2` 条件广告（先发 4096 再升档不可行，因为 `A_CNXN` 只发一次）。

### 双轨规则

收到设备 `A_CNXN` 后：

```
peer_max = min(device_arg1, 65536)
effective_maxdata = device_banner 含 shell_v2 ? peer_max : min(peer_max, 4096)
```

- `device_shell_v2()`（M4c 已实现）实时查询 `device_banner` 的 `features=`，故为唯一判定来源。
- `connect()` 开头、`ConnectGuard` 失败回滚、`disconnect()` 以及 `transfer()` 的各失败分支（授权取消/超时/传输断开）都把 `maxdata` 复位为 4096；`!ready` 时不保留放大值。
- `effective_maxdata()` 仅限持有连接的 worker 线程访问，与 `device_info()` 等既有访问器一致。
- 非对称提示：host 无条件广告 `65536`，因此「无 `shell_v2` 但 `adbd` 支持 >4 KiB」的设备仍可能向 host 发 64 KiB 包（host 方向收包上限跟随我们广告的 65536），而 host → 设备方向被锁在 4096；双轨只约束发送方向，收包方向靠 `receive()` 的 64 KiB 头校验兜底。

## 3. 缓冲 / PSRAM 落位与内存影响

- **协议层无 ESP-IDF 依赖**：`adb_core` 只使用 `std::vector<uint8_t>` / `SyncBuffer`。
- **显式 PSRAM 提供者（ESP-IDF 边界）**：`firmware/main/app_state.cpp` 的 `PsramScratch` 在 `do_file()` 中对 `chunk_size > 4096` 调用 `heap_caps_malloc(n, MALLOC_CAP_SPIRAM)`，通过 `SyncTransferOptions::scratch` 传入 `sync_push`/`sync_pull`；传输结束由 RAII 释放。chunk ≤ 4096 时无需 PSRAM 显式分配。
- **降级路径（不向内部堆回落 64 KiB）**：`do_file()` 在 `chunk_size > 4 KiB` 且 `PsramScratch` 失败（`heap_caps_malloc(MALLOC_CAP_SPIRAM)` 返回 NULL）时，**主动把 chunk 降回 4096 并打 warning**，不保持 64 KiB chunk。原因：`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096` 只是「>4 KiB 优先 PSRAM、首选失败自动回落内部 DRAM」（`components/esp_psram/Kconfig.spiram.common:97-107`），而内部 DIRAM 仅剩 ~131 KiB；PSRAM 已拿不出 64 KiB 时再走 `std::vector(65536)` 回落内部堆会瞬间吃光 DIRAM。`SyncScratch` 本身仍保留 `std::vector(chunk)` 兜底（协议层无 IDF 依赖），但上层保证传入的外部缓冲要么够大、要么 chunk 已被降到 4 KiB。
- **chunk 与 maxdata 的关系**：`SyncTransferOptions::for_maxdata(conn->effective_maxdata())` 使 chunk ≤ 协商 maxdata 且 ≤ `kSyncDataMax`（64 KiB）；`for_maxdata(0)` 取保守 4096。`sync_chunk_size()` 对 0 返回默认 8192，对 >64 KiB 钳到 64 KiB，绝不分配 >64 KiB 的常驻缓冲。
- **每帧 DATA 的包数（如实更正）**：`sync_push` 对每帧 DATA **分两次** 调 `AdbSyncChannel::write()`：先 8 B 帧头、再 `n` B 负载（`sync_protocol.cpp:392-404`）。两次 `write_stream()` 各自成包，因此每帧 DATA = **2 个 `A_WRTE` + 2 次 `A_OKAY` RTT**（只有当 `n = 65536` 时单帧合计 8 + 65536 = 65544 B 也装不进一个 65536 B 包）。放大 chunk 的收益是减少每帧的固定头/RTT 次数（4 KiB→64 KiB 时每 64 KiB 从 17 帧降到 2 帧），而不是「一帧一包」。后续若想进一步省 RTT，可把帧头与负载合并成一次 write（此时 chunk 需为 `maxdata - 8`）。
- **最坏情况估算（并发）**：`DeviceManager::file.busy` 保证同一时刻只有 1 个 `do_file()`（文件任务串行），因此 PSRAM 常驻 scratch 最坏为 `1 × 64 KiB`。瞬态堆峰值（均在同一次同步调用内、随调用返回释放）：
  - push：`64 KiB` scratch + `AdbSyncChannel::write()` 的 `Bytes` 拷贝 ≤64 KiB + `write_stream()` 构造 `Packet.data` 的拷贝 ≤64 KiB + `send()->encode()` 输出缓冲 ≤64 KiB+24 ≈ **256 KiB + 24 B**（4 份 64 KiB）；
  - pull：`64 KiB` scratch + `AdbSyncChannel::pending` 保留的 capacity ≤64 KiB（`pending.clear()` 不释放容量） + `receive()` 原始收包缓冲 `24 + n` ≤64 KiB+24 + `decode()` 内部 `Packet.data` 拷贝 ≤64 KiB ≈ **256 KiB + 24 B**；
  - `receive()` 头校验已收紧到 `kMaxDataV2`（64 KiB，对齐 AOSP `check_header()` 的 `data_length > max_payload` 语义），异常对端不再能触发单包 1 MiB 分配（此前 1 MiB 硬上限会带来 ~2 MiB 峰值）；`incoming` 收队列总量上限仍为 `MAX_PAYLOAD`（1 MiB）。
  - 这些瞬态分配由 ESP-IDF `malloc` 走 PSRAM 优先策略（>4 KiB），不占 LVGL 的 64 KiB 内部堆；固件 `idf.py size` 的 DIRAM 与上轮基线一致（210,199 B），未增加静态内部 RAM。
- 若未来放宽 `file.busy` 允许 N 路并发文件传输，则 scratch 上界线性增长为 `N × 64 KiB`（瞬态堆约 `N × 256 KiB`），需重新评估 PSRAM 预算。

## 4. 超限与错误路径

- `write_stream()`（`adb_connection.cpp:279`）：按 `size_t(maxdata)` 切片（`:284`）；64 KiB 分支已由 `connection_tests` 的 70,000 B 载荷切成 65,536 + 4,464 两包验证（数量、每包 ≤ maxdata、总长与逐字节拼接一致）。
- `receive()`（`adb_connection.cpp:102-109`）：`n > kMaxDataV2`（64 KiB，与我们 `A_CNXN` 广告的接收预算一致）或 magic 错直接抛 `ADB invalid header`；`b.resize(24 + n)` 因此上限为 64 KiB+24，不会无界分配。
- `open_stream()`（`adb_connection.cpp:264-266`）：`s.size() + 1 > maxdata` 对 64 KiB 允许 65,535 B 服务串、对 4 KiB 允许 4,095 B，均已有边界用例。
- `encode_sync()` / `decode_sync()`：`kSyncDataMax` 校验不变；`sync_push` 每次 `src.read()` 最多取 chunk 字节，并对返回值做 `size_t(n) > buf.size()` 防御性检查（不符合则报 `local read failed`），不会构造超限 DATA 帧或越界读。
- 传统 8 KiB 默认 chunk 与旧测试调用点完全兼容（所有 `options` 参数默认 `{}`）。

## 5. 验证结果

- 主机测试（`ctest` 6/6 全绿，以下为 review 修复轮后主控独立复测的原始尾 12 行）：

```
    Start 3: connection_tests
3/6 Test #3: connection_tests .................   Passed    1.17 sec
    Start 4: pairing_tests
4/6 Test #4: pairing_tests ....................   Passed    0.50 sec
    Start 5: actions_tests
5/6 Test #5: actions_tests ....................   Passed    0.00 sec
    Start 6: sync_tests
6/6 Test #6: sync_tests .......................   Passed    0.03 sec

100% tests passed, 0 tests failed out of 6

Total Test time (real) =   2.04 sec
```

- 固件构建（review 修复轮后复测）：`BUILD_EXIT=0`；`esp32_adb_host.bin binary size 0x1f0400 bytes`（2,032,640 B，分区余 52%）；Flash Code 1,386,002 B，Flash Data 513,148 B，DIRAM 210,199 / 341,760 B（61.5%），IRAM 16,384 / 16,384 B（100%）。编译警告 0 条；未 fullclean，同一时间只跑一个编译（本轮以默认 `make -j4` 跑完，内存可用 1.4 GB、未触发 OOM；`tools/make-j2` 包装本轮未见生效）。

## 6. 诚实边界与接板核对项

- **无真机板子/手机**：以上仅为软件实现、主机测试与固件构建验证，**未做任何真机验证**；不得据此宣称真机 64 KiB 传输通过。
- 主机测试使用脚本化假 transport，不覆盖真实 `adbd` 的 `A_CNXN.arg1`、banner 形态、USB bulk 分包/TLS record 分片以及 PSRAM 实际分配行为。
- **USB 传输层隐患（M4d 引入的放大效应，未修，接板前注意）**：`firmware/components/adb_usb/adb_usb.cpp:289-302` 每次写都被切成 4096 B 并**每片无条件带 `USB_TRANSFER_FLAG_ZERO_PACK`**。放大到 64 KiB 后，发送一个 64 KiB `A_WRTE` 会在负载中间插 16 个 ZLP（AOSP USB 协议只在整包末尾且长度对齐 MPS 时才发 1 个 ZLP）。现代 AOSP `UsbFfsConnection` 会忽略空块，旧式 USB adbd 可能把中间 ZLP 当短包导致失步。USB-OTG 路径 M3 尚未真机验证，此项留待 USB 实机开发时修（只在末尾补 ZLP）；Wi-Fi/TLS 路径不受影响。
- 接板需核对：抓真实设备 `A_CNXN.arg1` 与 `features=`；确认 host 首包 `arg1 = 65536` 被接受；对有/无 `shell_v2` 设备分别核对协商 `maxdata`、大于 4 KiB 的 shell 输出与 >64 KiB 文件 push/pull 的吞吐与完整性；观察 PSRAM 余量与传输期间堆峰值；有无线/有线两种传输下各跑一次 >64 KiB push/pull。

## 7. 只读 review 修复轮（异引擎）

M4d 实施完成后由另一只读引擎（报告 `/home/ubuntu/esp32-adb-cad-review-m4d.md`）审查 `2588efc..a772f39`，结论 `CHANGES REQUIRED`（0 P0 / 4 P1 / 4 P2 / 4 P3）。逐条核实后主控直接修复的项：

- **P1-1** `transfer()` 三个失败分支补 `maxdata = kMaxDataV1`；新增「64 KiB 会话中 transport 断开 → `!ready` 且 `effective_maxdata() == 4096`」回归测试。
- **P1-2** `app_state.cpp`：`chunk_size > 4096` 且 `PsramScratch` 分配失败时降级到 4096 chunk + warning，不再让 64 KiB 向量落到内部 DIRAM；本文件第 3 节同步更正。
- **P1-3** 本文件第 3 节更正：每帧 DATA 是 2 个 `A_WRTE`（8 B 头 + n B 负载各一次 write），瞬态堆峰值是 ~256 KiB+24 B（4 × 64 KiB），不是 192 KiB。
- **P1-4** `sync_tests.cpp`：外部 scratch 断言真正被写入（哨兵字节被覆盖为预期数据），过小缓冲用独立哨兵并断言传输后未被改动。
- **P2-1** `receive()` 头校验由 `MAX_PAYLOAD`（1 MiB）收紧到 `kMaxDataV2`（64 KiB），对齐 AOSP `check_header()`；新增「>64 KiB 收包被拒」测试。
- **P2-2** `sync_push()` 增加 `size_t(n) > buf.size()` 检查。
- **P2-3** USB ZLP 问题写入第 6 节接板注意项（未改 USB 驱动）。
- **P2-4** `connection_tests.cpp` 补：`arg1=0` 拒绝、`arg1=0xffffffff` 钳位、非 v2 `arg1=2048` 保持 2048、同对象重连 64 KiB→非 v2 复位 4096、非 v2 设备 write_stream 按 4096 切片、>64 KiB 收包拒绝；`sync_tests.cpp` 补 `sync_chunk_size(1)`、`for_maxdata(0)`。
- **P3-1/P3-2/P3-4** 行号与 `commandline.cpp` 语义说明已更正；`for_maxdata(0)` 返回 4096。
- **未采纳/未做**：P3-3（把 `PsramScratch` 分配延后到 `stat/fopen` 之后）因改动涉及 `do_file()` 控制流、收益仅为文件不存在时省一次 64 KiB 分配，留待后续；`sync_push` 帧头与负载合并为单次 write（少一次 RTT）属性能优化，留待后续；P2-4 中「经真实 `AdbConnection` + `AdbSyncChannel` 的 64 KiB 端到端用例」与「`sync_pull` 收到 0 长度 `DATA(0)` 后接 `DONE`」两条测试也未补，留待后续（当前 64 KiB 新增用例走 `MemChannel`，`AdbConnection` 一侧在 `connection_tests.cpp` 覆盖）。
