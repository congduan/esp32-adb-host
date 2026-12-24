# M4b 实现说明

本轮实现 M4b：sync v1 文件传输（手机 ↔ TF 卡）、TF 卡 SPI3 FATFS 存储组件、DeviceManager 文件传输任务与 console 命令、以及圆屏 Files 页与字符键盘。当前没有真机板子与手机，以下内容均为**软件实现 + 主机测试 + 固件构建验证**，未做真机验证。设置页（AP SSID/密码、快捷命令编辑）本轮未包含。

## 实现范围

### 1. `adb_core` sync v1 传输（无 ESP-IDF 依赖）

`firmware/components/adb_core/include/sync_protocol.h` 与 `src/sync_protocol.cpp`：

- 保留并核对 sync v1 帧常量与编解码：`STAT`/`SEND`/`RECV`/`DATA`/`DONE`/`OKAY`/`FAIL`，8 字节 `[id][value]` + 数据；`DATA`/`FAIL`/`SEND`/`RECV`/`STAT` 的 `value` 为负载长度，上限 `kSyncDataMax = 64 KiB`（对应 AOSP `SYNC_DATA_MAX`）；`DONE` 的 `value` 为 mtime（push）或 0（pull 成功）。
- 新增 `decode_sync_stat` 解析 16 字节 `STAT` 响应 `[id][mode][size][mtime]`；`mode == 0` 表示远端不存在。
- 新增流式状态机：
  - `sync_push`：`SEND "<path>,<mode>"` → 分块 `DATA`（固定 `kSyncChunkSize = 8 KiB`，远小于 64 KiB 上限）→ `DONE(mtime)` → 读取 `OKAY`/`FAIL`（FAIL 读取原因字符串并回传）。
  - `sync_pull`：`RECV <path>` → 循环读取 `DATA` 并逐块写入 sink（不整文件入内存）→ `DONE(0)` 成功 / `DONE(非 0)` 失败 → `sink.commit()`；`FAIL` 读取原因并 `sink.abort()`；提前 EOF/超时/取消均 abort。
  - `sync_stat`：`STAT <path>` → 解析 16 字节响应；`FAIL` 也支持。
- IO 抽象：`SyncChannel`（`read`/`write`）与 `SyncSource`/`SyncSink`，便于主机内存管道测试；`AdbSyncChannel` 适配现有 `AdbConnection` 的 `"sync:"` stream 读写（处理 `read_stream` 分包与剩余字节缓冲、超时/断开异常）。
- 文件名与路径：
  - `sanitize_sync_name` 放 `adb_core`：只允许单层文件名，拒绝空名、`/`、`\`、`:`、`*`、`?`、`"`、`<`、`>`、`|`、NUL、控制字符、`..`、`"."`/`".."`、首尾空格、末尾点、非法 UTF-8、超过 96 字节（`kSyncNameMax`）。
  - 远端目录常量 `kRemoteDir = "/sdcard/esp32-adb/"`，TF 卡根 `kLocalDir = "/sdcard/"`；`build_remote_path`/`build_local_path` 在清洗后拼接并校验。
  - 远端路径校验 `validate_sync_path`：非空、以 `/` 开头、无 NUL、长度 ≤ 1024。
- 主机测试新增 `host_tests/sync_tests.cpp` 并接入 `ctest`（第 6 组）：帧编解码往返与上限/非法帧、STAT 解析、内存管道下 push/pull 成功、FAIL 原因、提前 EOF、超时、取消、sink 写失败、`DONE` 非 0、大文件（150,000 B）双向多块（校验每块 ≤ 64 KiB 且 ≤ 8 KiB）、文件名清洗拒绝表、路径构造断言、以及基于假 ADB stream transport 的 `AdbSyncChannel` 端到端测试。

### 2. TF 卡存储组件 `firmware/components/storage`

- 后台任务挂载，不阻塞启动：`storage_start()` 创建低优先级任务，在 SPI3 上按 `docs/hardware.md` 引脚（MOSI 1 / CLK 2 / MISO 3 / CS 41）初始化总线并调用 `esp_vfs_fat_sdspi_mount("/sdcard", ...)`；`format_if_mount_failed = false`，绝不自动格式化用户卡。
- 无卡/挂载失败：记录错误文本，状态置 `Error`，不 abort、不阻塞；UI 显示「未检测到 TF 卡」及原因。
- API：`storage_start()`、`storage_mounted()`、`storage_state()`、`storage_status_text()`、`storage_error()`、`storage_list(dir, max=64)`（单层、只列普通文件、按名排序、条数有界）、`storage_free_bytes()`（`esp_vfs_fat_info`）。
- `sdkconfig.defaults` 新增 `CONFIG_FATFS_LFN_HEAP=y`、`CONFIG_FATFS_API_ENCODING_UTF_8=y`（长文件名与 UTF-8 文件名；`firmware/sdkconfig` 为本地生成文件，已同步更新，不入库）。SPI3 与 LCD 的 SPI2 QSPI 不冲突。

### 3. DeviceManager 文件传输任务

`firmware/main/app_state.{h,cpp}`：

- 新增 `FileKind`/`FileRequest`/`FileView`/`FileStatus`；`WorkItem::Type::File` 复用现有单 worker 队列与 `AdbConnection`，与 Shell/Action 串行执行，不并发抢 stream。
- `submit_file` 在入队前校验文件名、当前已连接会话与 TF 卡已挂载，同一时刻只允许一个文件任务在飞；`FileStatus file_status()` 只含布尔/数字/枚举，供 UI 30ms 轮询；`file_view()` 仅在完成时取一次。
- `Pull(remote_name)`：`/sdcard/esp32-adb/<name>` → TF 临时文件 `/sdcard/<name>.part`，成功 `rename` 到 `/sdcard/<name>`（目标已存在时先删除再 rename），失败/取消 `abort` 删除临时文件，不留半截文件。拉取前先 `STAT` 获取远端大小作为进度总量，远端不存在则失败。
- `Push(local_name, remote_name)`：`/sdcard/<local_name>` → `/sdcard/esp32-adb/<remote_name>`，本地大小作为进度总量，mode 0644，mtime 取本地文件 mtime。
- 进度：每个数据块回调在锁内更新 `file.bytes`/`file.bytes_total`；单块 IO 超时 5s（`AdbSyncChannel`），总超时 300s（取消回调检查），取消标志 `file_cancel` 由 `cancel_file()`/`disconnect()` 置位并在块间检查。
- 断开/丢失：`disconnect()` 置取消标志；`do_disconnect()` 移除队列中的 File 项、把在飞任务收口为 `busy=false, done=true, failed=true` 并释放结果字符串；设备丢失（`pending_disconnect_id`）在取消回调中检查并收口。
- console 新增：`pull <remote_name>`、`push <local_name> [remote_name]`、`files`（列出 TF 卡文件与剩余空间），`help` 同步更新。

### 4. UI（480×480 圆屏，LVGL 9）

- Device 页调整为两列按钮布局，新增「文件传输」入口 → `Screen::Files`（未连接时禁用）。
- `Screen::Files`：顶部 TF 卡状态（已挂载/剩余空间、挂载中、未检测到及原因）；进度条 `lv_bar` + 已传字节/百分比；状态/结果文本框自动换行可滚动；「从手机拉取」「推送到手机」「取消传输」「返回」按钮均为 48px 高。TF 卡未挂载时禁用拉取/推送，返回可点；传输中禁用拉取/推送/返回，仅取消可用；完成后显示保存路径或失败/取消原因。
- 拉取文件名使用字符键盘覆盖层（不依赖手机目录浏览）：7 列 × 4 行字母键（`a-z`，Shift 切换大小写）+ 底行 `123`/`确认`/`取消`；`123` 页切换为数字 `0-9` 与 `. _ -`、删除键；按键 50×48px，控件数量有界（最多 28 键 + 3 底键）。确认时调用 `adb_core` 文件名清洗校验。
- 推送使用本地文件列表页 `Screen::PushList`：`storage_list("/sdcard")` 结果，沿用 M4a 的 8 槽位虚拟滚动（固定 8 个行按钮 + 占位对象），点击行提交 `Push` 后返回 Files 页显示进度/结果。
- 设计约束：按键 ≥48px、正文 14/16/20px（每页 ≤3 档字号）、长文本换行、控件数有界；返回/取消路径在传输中禁用返回，取消后由 worker 清理临时文件。

## 协议决策与源码核对

- **Pull 结束后不发送 `OKAY`**：任务简报要求 pull 在 `DONE` 后「应答 OKAY」，但核对参考源码 `file_sync_client.cpp` 的 `sync_recv_v1` 与 daemon 的 `recv_impl` / `handle_sync_command` 后确认：sync v1 的 `RECV` 以 daemon 发送 `DONE(0)` 结束，客户端不回复 `OKAY`；若主机额外发送 8 字节 `OKAY`，daemon 会把它当作下一条 `SyncRequest`（id=OKAY、path_length=0）并报未知命令。因此实现按源码语义：读取 `DONE` 后直接成功并关闭 stream（`DONE` 非 0 仍按失败处理）。该差异在此记录。
- **Push 的目录创建**：`/sdcard/esp32-adb/` 不显式执行 `mkdir` shell 命令；核对 daemon `handle_send_file` 在目标父目录不存在（`ENOENT`）时会调用 `secure_mkdirs` 自动创建。Pull 前不创建远端目录，远端文件不存在时由 `STAT`/`FAIL` 返回失败。
- **远端目录与本地目录**：按任务详细约定，远端固定 `/sdcard/esp32-adb/<name>`，TF 卡固定 `/sdcard/<name>`（`kRemoteDir`/`kLocalDir` 常量可配）。
- **分块大小**：协议上限 `SYNC_DATA_MAX = 64 KiB`，实现取 8 KiB 固定块缓冲（堆分配，ESP-IDF 下超过 4 KiB 自动走 PSRAM），避免大文件整体入内存。
- **超时语义**：`AdbConnection` 单次 stream 读写超时会把连接标记断开（既有行为）；因此单块 5s 超时会同时导致会话失败并提示连接断开，取消/总超时在块间检查可尽快退出，但若恰好阻塞在一次 5s IO 中，最坏等待约 5s。

## 验证结果

- 主机测试：`protocol_tests`、`crypto_tests`、`connection_tests`、`pairing_tests`、`actions_tests`、`sync_tests` 共 6 组全部通过（`ctest` 100%）。
- 固件构建：`idf.py build` 通过（增量编译，未 fullclean，同一时间仅一个编译进程）。
- `idf.py size`（相对 `2e887d2`；该提交仅改 `host_tests/actions_tests.cpp`，固件产物与 M4a 基线一致）：
  - bin `0x1ed6a0`（2,021,024 B），较基线 `0x1d7690`（1,930,896 B）增加 90,128 B；
  - Flash Code 1,376,274 B（+71,796）；
  - Flash Data 511,272 B（+18,068）；
  - DIRAM 210,031 / 341,760 B（61.46%，+936，余量 131,729 B）；
  - IRAM 16,384 / 16,384 B（不变）。
- `sdkconfig.defaults` 新增：`CONFIG_FATFS_LFN_HEAP=y`、`CONFIG_FATFS_API_ENCODING_UTF_8=y`。

## 诚实边界

- 未在真实 ESP32-S3 硬件或 Android 手机上验证：触摸布局/圆屏可读性、字符键盘输入手感、虚拟列表滚动、SPI3 TF 卡实际挂载与读写速率、真实 `adbd` sync v1 互通（`STAT`/`SEND`/`RECV`/`FAIL` 语义与权限/SELinux 限制）。
- **无卡时的挂载失败路径只通过代码与构建验证，未在板子上运行过**；挂载失败后 SPI3 总线未做显式释放/重试，需重启或后续改进。
- 主机测试只覆盖 sync 状态机（内存管道 + 假 ADB stream transport）、文件名清洗/路径构造与 `AdbSyncChannel` 适配，不覆盖真实 TF 卡文件系统（FATFS/rename/长文件名）与 Android 端文件权限行为。
- 取消/总超时若发生在阻塞的 `AdbConnection` 读写中，需等待单块 5s 超时，且既有 `AdbConnection` 超时处理会关闭连接。
- 设置页（AP SSID/密码、快捷命令编辑）未在本轮实现；M4 视觉打磨与真机验证仍待后续。

## M4b 修复轮（独立审查后）

- **传输状态与进度**：`do_disconnect()` 在空闲时复位 `file.done/failed/cancelled/bytes`；Files 页引入 `files_target_seq`，从设备页重新进入不再重放上一次的完成状态与进度，仅在提交新任务或正在传输时跟踪对应 `seq`。
- **sync SEND mode**：统一规范化为 `S_IFREG | perm`（`kSyncModeReg | 0644`，线上值 `33188`），并拒绝符号链接等非普通文件类型位（`unsupported file mode`）。
- **取消契约**：`sync_pull` 在路径校验失败与 `RECV` 写入失败/提前取消时也会调用 `sink.abort()`；`sync_stat` 增加取消回调参数，`do_file()` 在打开 `sync:` 流之前先检查取消，排队中已取消的任务不再发起流与阻塞 STAT。
- **TF 卡**：`storage_error()` 仅在 `Error` 状态返回错误文本（避免与挂载任务写 `g_error` 竞争）；挂载失败释放 SPI3 总线。
- **界面**：Files/PushList 顶部状态标签收窄到圆屏安全区（256/288 px）；PushList 纳入主循环的设备消失检查。
- **测试补充**：mode 规范化/拒绝符号链接、0 字节 push/pull、pull 取消触发 `sink.abort()`。
- 修复后主机测试 6 组全绿；`idf.py build` 通过，bin `0x1ed890`（+496 B），DIRAM 210,039 B（61.46%），Flash Code 1,376,782 B。真机边界同前（未验证）。
