# 架构设计

## 1. 产品形态

ESP32-S3 设备作为一个**便携 ADB Host**：

1. 上电后自动扫描：USB 口是否有 Android 设备接入（OTG）；Wi-Fi 侧（SoftAP）是否有手机连入并开放了无线调试端口。
2. 圆屏（480×480）显示**可连接设备列表**：每项显示设备标识（序列号/机型名/IP:端口）、传输方式图标（USB / Wi-Fi）、状态（未连接/认证中/已连接）。
3. 触摸点选 → 建立传输 → ADB 握手（`CNXN` → `A_AUTH` RSA 认证或无线调试 TLS）→ 进入**设备操作页**：一键 shell 命令、自由命令输入（预设按钮）、输出滚动显示。
4. 支持的操作面向「随身调试/运维」：`getprop`、`pm list packages`、`settings put/delete`、`am force-stop`、文件 push/pull（sync），以及常用快捷动作。

## 2. 分层

```
┌────────────────────────────────────────────────────────────┐
│ app  (main/)                                               │
│   DeviceManager  设备发现/状态机/操作队列                     │
│   Console        UART 调试命令行（与 UI 共享 DeviceManager）  │
├────────────────────────────────────────────────────────────┤
│ ui  (LVGL 9)                                               │
│   ScreenList → ScreenDevice → ScreenShell / ScreenResult   │
├────────────────────────────────────────────────────────────┤
│ adb_core  (纯 C++17，无 RTOS / ESP-IDF 依赖，可主机单测)       │
│   adb_protocol   帧头 24B、命令字、payload、checksum         │
│   adb_crypto     RSA-2048 签名（PKCS#1 v1.5/SHA-1 token）、   │
│                  Android 公钥格式（base64 + " user@host"）    │
│   adb_connection 状态机：CNXN → AUTH → OPEN → stream         │
│   shell_stream   shell v2 协议（stdin/stdout/stderr/exit）   │
│   sync_client    sync v1 协议（SEND/RECV/STAT/DONE）         │
│   pairing        SPAKE2 + AES-GCM（Android 11+ 无线调试配对）  │
├──────────────────────────┬─────────────────────────────────┤
│ adb_usb                  │ adb_wifi                        │
│  USB-OTG host 枚举        │  SoftAP / STA 管理               │
│  ADB 接口 ff/42/01 查找   │  TCP 客户端（adbd 端口）          │
│  bulk IN/OUT 传输         │  TLS（无线调试）                 │
├──────────────────────────┴─────────────────────────────────┤
│ board  (CO5300 QSPI AMOLED / CST9220 I2C 触摸 / AXP2101)    │
│ ESP-IDF: esp_lcd, esp_lvgl_port, 驱动, NVS, WiFi, USB Host   │
└────────────────────────────────────────────────────────────┘
```

### 依赖方向

`ui → app → adb_core`；`adb_usb / adb_wifi → adb_core`（实现 `ITransport`）；`board` 只被 `ui`/app 使用；`adb_core` 不 include 任何 ESP-IDF 头文件。主机单测只编 `adb_core`（+ mbedTLS）。

## 3. ADB 协议要点（移植口径）

详见 `docs/aosp-port-map.md`，此处只列工程约定：

- **帧**：24 字节小端头 `{command, arg0, arg1, data_length, data_check, magic}`，`magic = command ^ 0xffffffff`，`data_check` 为 payload 字节和。payload 上限 `MAX_PAYLOAD` 1 MiB（AOSP），发送端保守按 4 KiB 切片。
- **握手**：host 发 `A_CNXN`（version 0x01000001、maxdata、`host::features=...;` banner），设备回 `A_CNXN` 或 `A_AUTH`。
- **认证**：设备发 `A_AUTH(TOKEN)`（20 字节）；host 回 `A_AUTH(SIGNATURE)` = RSA PKCS#1 v1.5/SHA-1 签名（`RSA_sign(NID_sha1, token, 20)`，256 字节）；设备不认则回第二个 `A_AUTH(TOKEN)`，host 回 `A_AUTH(RSAPUBLICKEY)` = Android 自定义公钥（base64 的 `RSAPublicKey` 结构 + space + `user@host`）。手机端会弹出「允许 USB 调试」确认。
- **服务**：`A_OPEN("shell:<cmd>")` → `A_OKAY`；数据 `A_WRTE`（每包 24B 头 + data 要回 `A_OKAY` 流控），结束 `A_CLSE`。
- **shell v2**：服务名 `shell,v2,TERM=xterm,RAW:<cmd>`；包 = 1B id + 4B LE len + data；id：0 stdin/1 stdout/2 stderr/3 exit/4 closeStdin/5 winsize。
- **sync**：`SEND`/`RECV` + `DATA`/`DONE`/`OKAY`/`FAIL` + `STAT`。
- **无线调试（Android 11+）**：`adbd` 的无线调试端口为 **TLS**，需要先用 6 位配对码做 SPAKE2 配对（`pairing_connection` 流程）拿到客户端证书并获信任，之后 TCP+TLS 上跑普通 ADB 帧；旧的 `tcpip 5555` 明文端口仅当设备曾开启过。

### 无线调试二维码配对（M3 首选 UX，AOSP `docs/dev/adb_wifi.md`）

手机「无线调试 → 使用二维码配对设备」是**扫 host 显示的二维码**，ESP32 有屏正好当显示端。二维码内容（WIFI: 格式的 ADB 特化）：

```
WIFI:T:ADB;S:studio-<10位随机串>;P:<配对口令>;;
```

- `T:ADB`：手机相机 QR 处理器识别为 ADB 配对；
- `S:`：请求的 `_adb-tls-pairing._tcp` 服务实例名（`studio-` + 10 位随机，便于识别是哪台 host）；
- `P:`：SPAKE2 共享密钥（口令），host 随机生成；只用字母数字避免 `; \ , : "` 转义问题。

流程：ESP32 生成 `S`/`P` 并显示二维码 → 手机扫码 → 手机起配对服务并 mDNS 广播 `_adb-tls-pairing._tcp`（实例名 = `S`）→ ESP32 mDNS 发现并连接配对端口 → SPAKE2 + TLS exporter 交换/信任客户端证书 → 之后再经 `_adb-tls-connect._tcp` 做 TLS ADB 会话。QR 编码用单文件 C 库（如 qrcodegen，MIT），LVGL canvas/image 绘制（480 圆屏约 380px 足够）。

## 4. 传输抽象

```cpp
class ITransport {
 public:
  virtual bool open();                  // USB: 打开 bulk 通道；WiFi: TCP(+TLS) 连接
  virtual void close();
  virtual int  read(uint8_t* buf, size_t len, int timeout_ms);   // >0 字节数; 0 超时; <0 错误
  virtual int  write(const uint8_t* buf, size_t len, int timeout_ms);
  virtual bool is_connected() const;
};
```

`AdbConnection` 只依赖 `ITransport`，USB / TCP / TLS 共用同一套握手与 stream 代码。

## 5. USB-OTG Host

- ESP32-S3 原生 USB（GPIO19 D- / GPIO20 D+）配置为 **USB OTG host**（`usb_host_install` + `usb_host_client`）。**启用 host 时不能用 USB-Serial/JTAG 控制台**（同一物理外设），调试输出走 UART0 或改用另一块板。
- **VBUS**：板子自身不能给手机供电；需要外部 5V 接到 USB VBUS（带供电的 OTG 转接或飞线），否则手机不会进入 USB 设备模式。
- 枚举流程：监听 `NEW_DEV` → 取配置描述符 → 找 interface `bInterfaceClass=0xff, bInterfaceSubClass=0x42, bInterfaceProtocol=0x01` → 取两个 bulk endpoint（IN/OUT）→ 声明接口 → 用 `usb_host_transfer_submit` 收发。
- 认证：USB 上同样跑 `A_AUTH` RSA 流程（与 Wi-Fi 明文一致，仅传输层不同）。
- 首次连接手机会弹「允许 USB 调试」——需要用户点一次（或预先授权公钥）。

## 6. Wi-Fi 路径

两种拓扑：

| 模式 | 用途 | 说明 |
|---|---|---|
| **SoftAP（默认）** | 无路由器/无 Wi-Fi 时让手机能开无线调试 | 板子自身开热点（DHCP server 随 ESP-IDF softAP 自带），手机连上热点后即可打开「无线调试」；板子从 DHCP 租约里发现手机 IP，扫描端口 |
| **STA** | 手机与板子在同一路由器下 | 配置 SSID/密码（Kconfig 或 UI 设置） |

- **端口发现**：Android 11+ 无线调试端口是动态的（配对端口与连接端口不同）；用户可在 UI 输入端口，或 M3 后做常见端口探测（`adbd` TLS 端口对非 TLS 握手无响应，需按 mDNS `_adb-tls-connect._tcp` 或扫描）。Android 无线调试会通过 mDNS 广告 `_adb-tls-connect._tcp`，可作为发现入口（M3）。
- **TLS**：Android 11+ 的连接端口要求 TLS；板子需用配对时生成的证书/密钥作为客户端证书连接（`TLS 1.3` + 自定义 ALPN? AOSP `adb` 用标准 TLS，客户端证书由 adb key 转 X.509）。M1/M2 先打通明文/TLS 参数化接口；SPAKE2 配对在 M3 完成。
- Wi-Fi 与 USB 传输可并存（同时列出两类设备）。

## 7. 存储与密钥

- RSA-2048 密钥（PEM）存 NVS（`adb_host/key`），首次启动生成；公钥（`adb_host/pubkey`）用于 `A_AUTH` RSAPUBLICKEY 与配对。
- 应用配置（AP SSID/密码、快捷命令列表）存 NVS。

## 8. UI（LVGL 9，480×480 圆屏）

- **设计 token**：暗色背景 `#000000`，主色 `#4C8DFF`，成功 `#34C759`，警告 `#FF9F0A`，错误 `#FF453A`；字号 14/16/20/26/34；圆角 12/18；触控目标 ≥ 48px；内容集中在直径 360px 的安全圆内（圆屏边缘不放假信息）。
- **ScreenList**：标题「ADB 设备」+ 传输 filter（全部/USB/Wi-Fi）+ 设备卡片列表（图标、名称、端点、状态点）；空态显示提示与「扫描」按钮；下拉/按钮刷新。
- **ScreenDevice**：设备信息（型号/Android 版本/序列号，来自 `getprop`）、状态、操作按钮：`连接`、`Shell`、`快捷动作`、`断开`。
- **ScreenShell**：输出区（可滚动、等宽小字号）、预设命令按钮行（`getprop`、`pm list packages`、`settings get secure authentication_state`、自定义）、输入通过预设/数字键盘完成（屏幕上不做完整软键盘，M4 再评估）。
- **ScreenSettings**：SoftAP 名/密码、快捷命令配置、关于。
- 所有界面 `lv_screen` 切换；触摸事件驱动，长按无效。

## 9. 并发模型

- 单 `app` 任务驱动 `DeviceManager` 状态机；USB host 回调在 USB 客户端任务里只投递事件到队列；Wi-Fi/TCP 与 ADB 会话在独立任务（栈 8–12 KB）；UI 由 LVGL 任务（esp_lvgl_port）通过消息/状态快照更新。
- `adb_core` 为同步阻塞 API（带超时），上层负责调度与取消。

## 10. 非目标（明确不做）

- 不做 adbd / 设备端实现；不做完整 `adb` 命令行克隆（只做子集：shell、sync、少数查询）。
- 不做屏幕软键盘全键盘（M4 前用预设命令 + 数字键盘）。
- 不实现 root / 提权类功能；不改动设备的系统安全设置除非用户显式触发（如快捷动作中的 `settings put`，属于用户操作，UI 上明确标注）。
