# ESP32 ADB Host

在 ESP32-S3 上实现的**独立 ADB Host**：不依赖 PC、不依赖手机上的 App，直接通过 **USB-OTG** 或 **Wi-Fi** 连接 Android 设备，在圆形 AMOLED 触摸屏上列出可连接的手机，点选即可建立 ADB 会话、执行 shell 命令。

- **纯 C++17 实现**（ESP-IDF 5.5 / FreeRTOS），ADB 协议层移植自 AOSP `packages/modules/adb`
- **LVGL 9 触摸界面**：设备列表（USB / Wi-Fi 分组）、设备详情、操作面板与输出视图
- **双传输**：
  - **USB-OTG Host** — ESP32-S3 原生 USB peripheral 作为 host，枚举 Android ADB 接口，RSA-2048 认证后走 shell / sync
  - **Wi-Fi** — SoftAP（手机连上即可，无需路由器）或 STA；TCP 直连 adbd；支持 Android 11+ 无线调试的 **SPAKE2 配对 + TLS**
- **目标板**：Waveshare ESP32-S3-Touch-AMOLED-2.16（480×480 CO5300 QSPI AMOLED + CST9220 触摸 + AXP2101 PMIC），板级层独立可替换

> 状态：早期开发中（见 [ROADMAP.md](ROADMAP.md)）。M1 目标为可构建固件骨架 + 可主机测试的 `adb_core` + 触摸设备列表界面。

## 目录结构

```
esp32-adb-host/
├── firmware/                ESP-IDF 工程（esp32s3）
│   ├── main/                应用入口：控制器、控制台、Kconfig
│   └── components/
│       ├── adb_core/        纯 C++17 ADB 协议层（无 ESP-IDF 依赖，可主机单测）
│       ├── adb_usb/         USB-OTG Host 传输（esp_host 组件 / usb_host）
│       ├── adb_wifi/        Wi-Fi（SoftAP/STA）+ TCP/TLS 传输 + SPAKE2 配对
│       ├── board/           显示 / 触摸 / PMIC 板级支持（CO5300 + CST9220 + AXP2101）
│       └── ui/              LVGL 界面
├── host_tests/              Linux 主机单元测试（g++ / CMake，mbedTLS）
├── docs/                    硬件引脚、AOSP 移植对照、设计记录
├── tools/                   fetch-aosp-ref.sh 等
└── ARCHITECTURE.md          架构与协议设计
```

## 构建

环境：ESP-IDF v5.5.5（`/opt/esp/esp-idf`），目标 `esp32s3`。

```bash
env -u VIRTUAL_ENV \
  IDF_PYTHON_ENV_PATH=~/.espressif/python_env/idf5.5_py3.12_env \
  bash -c '. /opt/esp/esp-idf/export.sh >/dev/null 2>&1; cd firmware && idf.py -j2 build'
```

主机单元测试（`adb_core`）：

```bash
cmake -S host_tests -B host_tests/build
cmake --build host_tests/build -j2
ctest --test-dir host_tests/build --output-on-failure
```

## 硬件

见 [docs/hardware.md](docs/hardware.md)。特别注意 USB-OTG 模式需要外部给手机提供 5V VBUS（详见文档中的接线说明）。

## ADB 实现来源与许可

本项目为 **Apache License 2.0**。ADB 协议层（帧格式、命令字、认证签名、shell v2、sync、SPAKE2 配对流程）参考并移植自 AOSP `packages/modules/adb`（同样为 Apache 2.0），移植文件保留原版权头。抓取参考源码：

```bash
tools/fetch-aosp-ref.sh          # 下载到 reference/aosp-adb/（已 gitignore）
```

对照表见 [docs/aosp-port-map.md](docs/aosp-port-map.md)。
