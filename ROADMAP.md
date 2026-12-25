# ROADMAP

状态图例：✅ 完成 / 🟡 进行中 / ⬜ 未开始

## M1 — 可构建骨架 + 协议层 + 触摸列表 UI

目标：一个能构建、能上板点亮、协议层可主机测试的**可运行骨架**。

- ✅ `firmware/` ESP-IDF 5.5 工程：目标 `esp32s3`，`idf.py build` 绿；`sdkconfig.defaults` 固化 PSRAM（Octal 8MB）、LVGL、WiFi、USB host 配置
- ✅ `adb_core`：帧编解码、命令字、`A_CNXN`/`A_AUTH`（RSA-2048 签名 + Android 公钥编码）、shell v2、sync v1；**无 ESP-IDF 依赖**
- ✅ `host_tests/`：CMake + g++ + 系统 mbedTLS；覆盖帧往返、checksum、签名向量、公钥格式、shell/sync 编解码；`ctest` 全绿
- ✅ `board`：CO5300 480×480 QSPI AMOLED  + CST9220 触摸 驱动，背光/PMIC 最小初始化
- ✅ `ui`：LVGL 9 设备列表页（mock 设备 2–3 条，触摸点选高亮 + 进入详情占位页）、空态、刷新按钮
- ✅ `adb_usb`：USB host 初始化 + 枚举 + 查找 ADB 接口/bulk 端点（不要求真机验证，代码编译通过 + 日志打印）
- ✅ `adb_wifi`：SoftAP 启动 + TCP 客户端骨架（未接配对）
- ✅ `main`：UART 命令行 `scan` / `list` / `connect <id>` / `shell <cmd>`（mock 状态机），以及 Kconfig 配置
- ✅ 提交一次可构建基线，`idf.py size` 留存

实现范围与待真机验证项见 [M1 实现说明](docs/m1-notes.md)。勾选表示软件实现/构建通过，不代表已经上板验证；USB transport 与设备管理器尚未串接，sync 为请求入口骨架。

验收：`idf.py build` 通过；`ctest` 全绿；`firmware/build/*.bin` 产出；仓库干净。

## M2 — 无线路径端到端（明文/TLS）（当前）

- ✅ SoftAP + DHCP 租约 → 发现手机 IP
- ✅ Wi-Fi 已配对/已开 `tcpip 5555` 场景下：TCP 连接 → CNXN → AUTH → shell 实机执行
- ✅ 设备列表真实数据源（Wi-Fi 设备）、点击连接、详情页、shell 输出页
- ✅ 重连/超时/断线状态机

实现范围、API 取舍与待真机验证项见 [M2 实现说明](docs/m2-notes.md)。勾选表示软件实现/构建通过，不代表已上板验证；USB 路径已接入状态机但尚未真机验证。

## M3 — Android 11+ 无线调试配对 + USB-OTG 真机（🟡 M3a/M3b 软件与构建通过，真机待验证）

- ✅ **二维码配对界面（M3a）**：圆屏显示 `WIFI:T:ADB;S:studio-<10位随机>;P:<16位随机>;;` 二维码（vendor qrcodegen + LVGL canvas），`PairingManager` 生成 S/P/payload 并轮询 mDNS；实际 TLS+SPAKE2 连接串接留给 M3b
- ✅ 6 位配对码兜底（M3a：复用 M2 数字键盘输入，`start_code` 等待 `adb-*` mDNS 配对服务）
- ✅ SPAKE2 配对协议层（M3a：`ed25519_group`/`spake2`/`pairing_auth`/`pairing_connection` 移植，AES-128-GCM、HKDF、主机测试全绿；TLS exporter 64B 由调用方传入，M3b 接 TLS 1.3 `"adb-label"`）
- ✅ mDNS 浏览器（M3a：`_adb-tls-pairing._tcp` 匹配 `S`/`adb-*`，`_adb-tls-connect._tcp` 发现结果以 `wifi_tls` 加入设备列表）
- ✅ TLS 连接（客户端自签证书、TLS 1.3 exporter）→ SPAKE2 配对端到端 → CNXN/AUTH → shell（M3b：软件/构建通过，真机待验证）
- ⬜ USB-OTG host 传输完整接入（bulk 收发 + AUTH）——需外部 5V VBUS 与真机验证 ⏳待真机
- ✅ 首次授权提示 UI（公钥 NVS 持久化已在 M2 完成；M3c：授权等待窗口 + 可取消 + 指纹提示页，软件/构建通过，真机待验证）

M3b 配置、接线与验证边界见 [M3b 实现说明](docs/m3b-notes.md)。

M3a 实现范围、源码核对与待真机验证项见 [M3a 实现说明](docs/m3a-notes.md)。

M3 首次授权提示 UI 实现范围、取消收口与验证边界见 [M3 首次授权提示 UI 实现说明](docs/m3-auth-notes.md)。

## M4 — 操作面板与文件（🟡 M4a/M4b/M4c/M4d/M4e/M4f 软件与构建通过，真机待验证）

- ✅ 快捷命令（`getprop`、`pm list packages`、`settings get/put/delete`、`am force-stop`）与结果展示（M4a 含审查修复轮：软件/构建通过，真机待验证）
- ✅ sync 文件 push/pull（TF 卡选择）（M4b：sync v1 流式传输、TF 卡 SPI3 FATFS 挂载与降级、文件传输任务/进度/取消、Files 页与字符键盘、console `pull/push/files`；主机测试与固件构建通过，真机待验证）
- ✅ 设备能力协商：解析设备 CNXN banner 的 `features=` 列表；无 `shell_v2` 时 shell 退回 `shell:`（纯文本模式，无独立 exit/stderr）；host banner 只广告确实支持的特性（M4c：软件/构建通过，真机待验证）
- ✅ 传输包长：CNXN `maxdata` 4KiB → 64KiB（有 `shell_v2` 才放大，老设备保持 4KiB），sync DATA 分块同步放大（受协商 maxdata 约束），缓冲走 PSRAM（M4d：软件/构建通过，真机待验证，未做真机验证）
- ✅ 视觉打磨（圆屏设计规范，触控 ≥48dp，动效克制）（M4e：软件/构建通过，真机待验证）
- ✅ 设置页（AP SSID/密码、快捷命令编辑）（M4f：软件/构建通过，真机待验证）

M4f 实现范围、NVS 命名空间、SoftAP 重配/回滚语义、几何核算与接板核对项见 [M4f 实现说明](docs/m4f-notes.md)；勾选仅表示主机测试与固件构建通过，未做真机验证。

M4e 设计 token、逐屏圆屏几何/触控/字号审计与接板核对项见 [M4e 实现说明](docs/m4e-notes.md)；勾选仅表示主机测试与固件构建通过，未做真机验证。

M4d 实现范围、AOSP 对照、双轨规则与 PSRAM 缓冲路径见 [M4d 实现说明](docs/m4d-notes.md)；勾选仅表示主机测试与固件构建通过，未做真机验证。

M4c 实现范围、参考源码对照、纯文本退回语义与验证边界见 [M4c 实现说明](docs/m4c-notes.md)；勾选仅表示主机测试与固件构建通过，未做真机验证。

M4b 实现范围、协议决策、TF 卡挂载事实与验证边界见 [M4b 实现说明](docs/m4b-notes.md)；勾选仅表示主机测试与固件构建通过，未做真机验证。

M4a 实现范围、API 取舍与验证边界见 [M4a 实现说明](docs/m4a-notes.md)；勾选仅表示主机测试与固件构建通过，未做真机验证。

## M5 — 稳定性与交付（🟡 日志页/错误可观测性、CI、文档与 Release 软件/构建通过，长跑稳定性待真机）

- ✅ 日志页 + 错误可观测性（M5a：`adb_core::LogBuffer` 环形缓冲、PSRAM vprintf hook 捕获、设置页入口与 8 行虚拟化日志页、关键错误路径补 `ESP_LOGW/E`；8/8 主机测试与固件构建通过，真机待验证）
- ⏳ 长跑稳定性（纯真机项，待上板实测）
- ✅ CI（GitHub Actions：`.github/workflows/ci.yml` 等，host_tests + `idf.py build` 全绿）
- ✅ README 补硬件接法与刷机说明、Release 固件（`docs/hardware.md`、`docs/flashing.md`、README 刷机段；`v0.1.0` 与 `v0.2.0` Release 均已发布，资产 `SHA256SUMS.txt` 校验通过；两者均为软件/构建/CI 通过、真机待验证）

M5a 实现范围、内存预算/弦宽核算、错误路径清单与接板核对项见 [M5a 实现说明](docs/m5a-notes.md)；勾选仅表示主机测试与固件构建通过，未做真机验证。
