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

## M3 — Android 11+ 无线调试配对 + USB-OTG 真机

- ⬜ **二维码配对（首选 UX）**：圆屏显示 `WIFI:T:ADB;S:studio-<10位随机>;P:<口令>;;` 二维码（单文件 QR 编码库 + LVGL canvas），手机「无线调试 → 使用二维码配对设备」扫码；手机按 `S` 起 `_adb-tls-pairing._tcp` 配对服务（格式见 ARCHITECTURE §6）
- ⬜ 6 位配对码兜底（屏幕数字键盘输入，复用 M2 数字键盘组件）
- ⬜ SPAKE2 配对（`pairing_connection` / `pairing_auth` 移植，AES-128-GCM、TLS exporter）→ 生成/信任客户端证书
- ⬜ mDNS 浏览器：`_adb-tls-pairing._tcp`（配对）与 `_adb-tls-connect._tcp`（连接），替代手动端口输入
- ⬜ TLS 连接（客户端证书）→ CNXN/AUTH → shell
- ⬜ USB-OTG host 传输完整接入（bulk 收发 + AUTH）——需外部 5V VBUS 与真机验证
- ⬜ 首次授权提示 UI（公钥 NVS 持久化已在 M2 完成）

## M4 — 操作面板与文件

- ⬜ 快捷命令（`getprop`、`pm list packages`、`settings get/put/delete`、`am force-stop`）与结果展示
- ⬜ sync 文件 push/pull（TF 卡选择）
- ⬜ 视觉打磨（圆屏设计规范，触控 ≥48dp，动效克制）
- ⬜ 设置页（AP SSID/密码、快捷命令编辑）

## M5 — 稳定性与交付

- ⬜ 长跑稳定性、日志页、错误提示
- ⬜ CI（GitHub Actions：host_tests + idf.py build）
- ⬜ README 补硬件接法与刷机说明、Release 固件
