<div align="center">

<img src="docs/assets/banner.svg" alt="ESP32 ADB Host" width="100%">

# ESP32 ADB Host

**装在口袋里的 ADB Host —— ESP32-S3 圆屏触摸设备，支持 USB-OTG 与 Wi-Fi。**

[![CI](https://github.com/congduan/esp32-adb-host/actions/workflows/ci.yml/badge.svg)](https://github.com/congduan/esp32-adb-host/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/congduan/esp32-adb-host?include_prereleases&sort=semver)](https://github.com/congduan/esp32-adb-host/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5.5-orange.svg)](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/)
[![Website](https://img.shields.io/badge/website-congduan.github.io%2Fesp32--adb--host-4c8dff.svg)](https://congduan.github.io/esp32-adb-host/)

[English](README.md) · **简体中文**

</div>

---

## 这是什么

**ESP32 ADB Host** 把一块带圆形 AMOLED 触摸屏的 ESP32-S3 开发板变成**独立的 Android Debug Bridge（ADB）主机**——不需要 PC，也不需要在手机上装任何 App。

设备列表直接显示在触摸屏上，点一下即可连接，从板子上跑 ADB 会话（shell、sync、无线调试配对）。ADB 协议层是 AOSP `adb` 的纯 C++17 移植，脱离硬件即可在 Linux 上单元测试。

```text
┌──────────────────────────────┐
│  ESP32-S3 圆屏 AMOLED 480²   │   点选设备 →
│  ADB 设备                    │   连接 · Shell · 配对
│  ● Wi-Fi 10.0.0.5  :5555     │
│  ○ USB-OTG  Pixel 8          │   随身 ADB，无需电脑
└──────────────────────────────┘
```

## 特性

- **双传输**
  - **USB-OTG Host** — ESP32-S3 原生 USB 枚举手机的 ADB 接口（`class ff / subclass 42 / protocol 01`），bulk IN/OUT + RSA-2048 认证。
  - **Wi-Fi** — 内置 SoftAP（手机连 `esp32-adb`，不需要路由器）或 STA；DHCP 租约发现设备；TCP 传输；mDNS 浏览 Android 无线调试服务（`_adb-tls-pairing._tcp`、`_adb-tls-connect._tcp`）。
- **忠实于 AOSP 的协议核心（`adb_core`）**
  - 24 字节 ADB 帧、`CNXN` / `A_AUTH` / `OPEN` / `OKAY` / `WRTE` / `CLSE` 状态机
  - RSA-2048 `A_AUTH` 签名、Android 公钥格式、密钥生成
  - shell v2（`shell,v2,raw:`，含 stdout/stderr/退出码）
  - sync v1 编解码 + push/pull 入口
  - **SPAKE2 配对**（移植自 BoringSSL `spake25519.cc`）、AES-128-GCM + HKDF-SHA256、`pairing_connection` 协议（`SPAKE2_MSG` ⇄ `PEER_INFO`）
- **触摸界面（LVGL 9）** — 设备列表、设备详情（端口数字键盘、公钥指纹）、Shell 输出页（预设命令）、二维码配对页。
- **二维码无线配对** — 屏幕显示 `WIFI:T:ADB;S:studio-xxxxxxxxxx;P:<口令>;;`，手机「无线调试 → 使用二维码配对设备」扫码即可；另有 6 位配对码兜底。
- **UART0 控制台** — `help`、`devices`、`scan`、`wifi <ip> [port]`、`connect`、`shell <cmd>`、`disconnect`、`key info|regen`、`pair`、`paircode`、`mdns`、`pairstatus`。
- **Linux 主机测试** — `host_tests/`（CMake + mbedTLS）覆盖协议、加密、连接状态机与配对全流程。

## 项目状态

| 里程碑 | 内容 | 状态 |
|---|---|---|
| **M1** | ESP-IDF 工程骨架 · `adb_core` 协议 + RSA 认证 · 板级/UI · USB/Wi-Fi 骨架 | ✅ |
| **M2** | NVS 密钥 · SoftAP 发现 · 真实 TCP → `CNXN`/`A_AUTH` → shell · 真实 UI | ✅ |
| **M3a** | SPAKE2 + 配对协议（主机可测）· 二维码配对界面 · mDNS 浏览 | ✅ |
| **M3b** | TLS 1.3 传输、客户端证书、端到端无线配对 + TLS 连接 | 🟡 软件/构建通过；真机待验证 |
| **M4** | 快捷操作、sync 文件收发、视觉打磨、设置页 | 🟡 软件/构建通过；真机待验证 |
| **M5** | 稳定性、日志、CI/发布完善 | 🟡 日志/CI/文档/Release 完成；长跑稳定性待真机 |

完整清单见 [ROADMAP.md](ROADMAP.md)；软件已验与待真机验证项如实记录在 `docs/m*-notes.md`。

> **`v0.2.0` 是开发者预览版**：明文 TCP ADB 适用于已开启 `adb tcpip 5555` 的设备；Android 11+ 无线调试走 M3b 的 TLS 1.3 + SPAKE2 配对路径（软件/构建通过，真机待验证）；USB-OTG 需要外部 5V VBUS（见下）。

## 硬件

目标板：**Waveshare ESP32-S3-Touch-AMOLED-2.16**

| 部件 | 型号 |
|---|---|
| MCU | ESP32-S3，16MB Flash，8MB Octal PSRAM |
| 屏幕 | 2.16″ 480×480 圆形 AMOLED，CO5300，QSPI |
| 触摸 | CST9220，I²C（0x5A） |
| PMIC | AXP2101，I²C（0x34） |

- 引脚与面板初始化参数：[docs/hardware.md](docs/hardware.md)
- **USB-OTG 接线**：板载 USB-C 为 device 接线，无法给手机供电；USB-OTG 模式需要带外部 5V 供电的 OTG 转接（VBUS 接 5V，D+/D− 接 GPIO19/20，共地）。Wi-Fi 模式无需额外接线。
- 更换板卡：板级代码隔离在 `firmware/components/board/`，见 [docs/faq.md](docs/faq.md)。

## 刷机

从 [Releases](https://github.com/congduan/esp32-adb-host/releases) 下载固件：

- `esp32-adb-host-merged.bin` → 烧到 **`0x0`**（单文件，最省事），或
- `bootloader.bin` + `partition-table.bin` + `esp32_adb_host.bin` 配合 `flash_args`。

```bash
# 方式 A — 网页烧录：https://espressif.github.io/esptool-js/ （地址填 0x0）
# 方式 B — 命令行：
python -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  write_flash 0x0 esp32-adb-host-merged.bin
```

**进入下载模式需按住 BOOT 再按 RESET**：本固件把原生 USB 口用作 USB-OTG Host，正常启动时 USB-C 不会出现串口。完整说明：[docs/flashing.md](docs/flashing.md)。

启动后：SoftAP `esp32-adb` / `12345678`，UART0 控制台 115200 波特率。

## 从源码构建

### 主机测试（Linux，无需硬件）

依赖：`cmake`、C++17 编译器、`pkg-config`、`libmbedtls-dev`。

```bash
cmake -S host_tests -B host_tests/build -DCMAKE_BUILD_TYPE=Release
cmake --build host_tests/build -j
ctest --test-dir host_tests/build --output-on-failure
```

### 固件（ESP-IDF v5.5.5，目标 `esp32s3`）

```bash
. $IDF_PATH/export.sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py size
```

首次构建会自动拉取托管组件（LVGL 9、`espressif/mdns`）。固件结构：`firmware/main/`（应用、控制台、NVS 密钥、配对管理）与 `firmware/components/`（`adb_core`、`adb_usb`、`adb_wifi`、`board`、`ui`、`qr`）。

## 使用流程

1. **连接手机** — Wi-Fi 模式：手机连上 `esp32-adb` 热点；USB 模式：接 OTG（需外部 5V VBUS）。
2. 设备列表点选手机 → **设备详情**。
3. 需要时点端口修改（默认 `5555`，弹出数字键盘），点 **连接**；USB 模式下在手机上点「允许 USB 调试」（屏幕上会显示公钥指纹）。
4. 点 **Shell** → 运行预设命令（`getprop`、`pm list packages`、`settings get secure authentication_state` 等）查看输出。
5. **配对新手机（Android 11+）** — 点「配对新设备」显示二维码；手机「开发者选项 → 无线调试 → 使用二维码配对设备」扫码。mDNS 配对/连接服务发现已接好，TLS 握手在 M3b 完成。

UART0 控制台与界面功能一致（`help` 查看全部命令）。

## 架构

<img src="docs/assets/architecture.svg" alt="Architecture" width="100%">

- `adb_core` — 可移植 C++17 协议层，无 ESP-IDF 依赖，主机测试全覆盖。
- `adb_usb` / `adb_wifi` — `ITransport` 实现（USB-OTG bulk、TCP/TLS）。
- `board` — CO5300 QSPI AMOLED + CST9220 触摸 + AXP2101 PMIC。
- `ui` — LVGL 9 界面，快照轮询模型（不跨任务调用 LVGL）。
- `main` — `DeviceManager` 状态机、NVS 密钥、配对管理、UART0 控制台、FreeRTOS worker。

设计细节：[ARCHITECTURE.md](ARCHITECTURE.md) · 协议与 AOSP 对照：[docs/aosp-port-map.md](docs/aosp-port-map.md) · 常见问题：[docs/faq.md](docs/faq.md)。

## AOSP 移植与许可

ADB 协议语义（帧、认证签名、shell v2、sync、配对流程）移植自 AOSP `packages/modules/adb`（Apache-2.0），移植文件保留原始版权头。SPAKE2 依 BoringSSL `spake25519.cc`（Apache-2.0），Ed25519 群运算参考 TweetNaCl（public domain），QR 编码使用 Nayuki `qrcodegen`（MIT）。完整归属声明：[docs/THIRD_PARTY.md](docs/THIRD_PARTY.md)。

```bash
tools/fetch-aosp-ref.sh   # 抓取全部上游参考源码到 reference/（已 gitignore）
```

## 参与贡献

欢迎贡献 — 见 [CONTRIBUTING.md](CONTRIBUTING.md) 与 [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md)；安全问题见 [SECURITY.md](SECURITY.md)；问题与硬件测试回报走 [Discussions](https://github.com/congduan/esp32-adb-host/discussions) 或 issue 模板。

## 许可证

[Apache License 2.0](LICENSE) © congduan
