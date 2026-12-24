# M2 实现说明

本轮将 Wi-Fi 明文 TCP 路径做成端到端实现：NVS 密钥持久化 → SoftAP 客户端发现 → TCP 连接 → CNXN/AUTH（RSA 签名 / 公钥授权）→ shell v2 → 真实 LVGL 界面与 UART 控制台。USB 枚举回调与 `UsbAdbTransport` 也接入同一 `DeviceManager` 状态机；SPAKE2/TLS 配对仍属于 M3。

## 源码核对与取舍

- **DHCP/租约 API**：ESP-IDF 5.5.5 头文件中不存在 `esp_netif_dhcps_get_clients()`。实际可用的是 `esp_netif_dhcps_get_clients_by_mac()`（需要输入 MAC）以及 `esp_wifi_ap_get_sta_list()` + `esp_wifi_ap_get_sta_list_with_ip()`（后者对默认 SoftAP 接口查询已关联 station 并从 DHCP 租约/ARP 填充 IP）。`adb_wifi` 采用 station 列表 + `get_sta_list_with_ip`，并注册 `WIFI_EVENT_AP_STACONNECTED/STADISCONNECTED` 与 `IP_EVENT_AP_STAIPASSIGNED` 仅做日志/观测。
- **AUTH 重试**：核对 AOSP `client/auth.cpp` / `adb.cpp`：首个 `A_AUTH(TOKEN)` 回 `SIGNATURE`；后续 `TOKEN` 回 `RSAPUBLICKEY`，若继续收到 `TOKEN` 则再次发送公钥。既有 `AdbConnection` 逻辑与此一致；本轮增加握手事件回调，并补充"连续两次公钥重试"与超时/断开测试。
- **shell 服务名**：AOSP `daemon/services.cpp` 解析 `shell[,arg...]:<cmd>`，`v2` 与 `raw` 均为合法参数；保留既有 `shell,v2,raw:<cmd>`。
- **公钥指纹**：对 ADB 公钥文本中空格前的 base64 公钥做 SHA-256，取前 8 字节输出 16 位小写十六进制（`Crypto::public_key_fingerprint()`），`adb_core` 仍无 ESP-IDF 依赖。
- **Wi-Fi 设备名与端口**：新发现条目名为 `Wi-Fi <ip>`、端点 `<ip>:5555`；端口按设备保存，连接/认证中不允许改端口；`wifi <ip> <port>` 添加的条目标记 `manual`，不会因 DHCP 租约扫描被清理。
- **lost 语义**：租约消失时普通条目移除；连接中/已连接条目保留并标记 `lost`，已连接者置 `disconnected` 并通知 worker 清理会话。USB 拔出时已连接条目同样保留为 `lost`，未连接条目直接移除。设备重新出现后清除 `lost` 并回到 `discovered`。
- **超时**：TCP 连接 5s（`TcpTransport`），ADB 握手 10s（`AdbConnection::connect`），连接后 `getprop ro.product.model` 5s，shell 15s。失败原因保存在 `Device::reason` 并显示在 UI。
- **USB 降级**：`usb_start()` 初始化/注册失败只记录 warning 并返回；`usb_create_transport()` 在无设备/拔出/占用时返回空指针，连接失败走错误状态，不影响 Wi-Fi、控制台与 UI。
- **USB transport 生命周期**：USB 上下文用 `shared_ptr` 管理设备句柄与 `gone/in_use/closed` 状态；拔出时若 transport 正在使用则延迟到 `close()` 释放接口与设备句柄，避免事件回调与传输任务竞争。该路径尚未真机验证。
- **密钥存储**：`main/key_store` 在独立任务（栈 12KB，优先级 1）读取/生成 RSA-2048；PEM 存 NVS 命名空间 `adb_host` 的 `key` 项；`key regen` 清空内存密钥后在后台重新生成。生成/加载期间 `DeviceManager` 连接流程最多等待 20s 密钥就绪。
- **并发**：`DeviceManager` 用一个 worker 任务串行执行连接/断开/shell；状态由 mutex 保护，工作队列由单独 mutex 保护。UI 只在自己的 LVGL 任务内轮询 `snapshot()/generation()/shell_view()` 并更新控件，其他任务不触碰 LVGL。
- **UI**：新增 `ScreenList`（真实数据、状态点、空态、刷新）、`ScreenDevice`（状态/失败原因、连接/断开、Shell、返回、Wi-Fi 端口数字键盘弹层、公钥指纹）、`ScreenShell`（可滚动等宽输出、5 个预设命令、执行中禁用、自动滚到底）。圆屏内容尽量收敛在中心安全圆内，触控目标 ≥48px，数字键盘按键 64×56px。Shell 输出使用启用后的 `unscii_16` 等宽字体（`CONFIG_LV_FONT_UNSCII_16=y` 已写入 `sdkconfig.defaults`），中文回退 `simsun_16_cjk`；输出日志在 UI 侧上限 12KB。
- **控制台**：`devices` / `scan` / `wifi <ip> [port]` / `connect <n>` / `shell <cmd>` / `disconnect` / `key info` / `key regen`，全部走真实 `DeviceManager`；保留 `list` 作为 `devices` 别名。

## 验证

主机测试（`host_tests`）：

```bash
cmake --build host_tests/build -j2
ctest --test-dir host_tests/build --output-on-failure
```

结果：3/3 通过（新增握手事件序列、双次 TOKEN/公钥重试、超时失败、disconnect、公钥指纹一致性断言）。

固件构建（本机 shell 的 `HOME` 被覆盖为 `.cb-intl-home`，因此显式指定 `HOME=/home/ubuntu` 与 Python 环境路径；仍使用仓库的 `tools/make-j2` 包装）：

```bash
env -u VIRTUAL_ENV HOME=/home/ubuntu IDF_PYTHON_ENV_PATH=/home/ubuntu/.espressif/python_env/idf5.5_py3.12_env \
  bash -c '. /opt/esp/esp-idf/export.sh >/dev/null 2>&1; export PATH="/home/ubuntu/esp32-adb-host/tools/make-j2:$PATH"; cd /home/ubuntu/esp32-adb-host/firmware && idf.py build && idf.py size'
```

结果：`esp32_adb_host.bin` 1,680,272 bytes（分区 4MiB，余 60%）；Flash Code 1,093,162 bytes，Flash Data 454,056 bytes；DIRAM 203,819 / 341,760 bytes（59.64%），IRAM 16,384 / 16,384 bytes。仅保留既有 SimSun 字体弃用警告。

## 待真机验证

- 屏幕/触摸：新布局（列表、详情、Shell、数字键盘）在 480×480 圆屏上的边距、字体回退、滚动与点击命中。
- SoftAP 下手机获取 DHCP 租约后自动出现 `Wi-Fi <ip>`；手机离开热点后的移除/`lost` 显示与重连。
- 手机开启 `adb tcpip 5555`（或明文无线调试端口）后：TCP → CNXN → AUTH → `getprop ro.product.model` → shell 实机输出；首次授权弹窗与超时。
- 首次启动 RSA 生成期间 UI 不卡顿、重启后 NVS 加载同一指纹、`key regen` 后指纹变化与手机重新授权。
- USB-OTG：枚举 ff/42/01、bulk IN/OUT、`UsbAdbTransport` 握手、拔出清理（需要外部 5V VBUS）。
- 无 USB 设备/USB host 初始化失败时 Wi-Fi、控制台、UI 仍正常工作。

## 遗留 / 给 M3 的建议

- 明文 TCP 仅适用于已授权/已开 `tcpip 5555` 的设备；Android 11+ 无线调试需要 M3 的 SPAKE2 配对 + TLS 客户端证书。
- 端口发现仍依赖手动输入/默认 5555；建议 M3 加 mDNS `_adb-tls-connect._tcp` 或端口探测。
- 首次授权等待窗口当前受 10s 握手超时约束；若真机体验不足，可在后续把"已发公钥后等待用户确认"的超时独立放宽并支持取消。
- shell 输出在 `adb_core` 限制 1MiB，UI 侧仅保留尾部 12KB；后续可加日志页/分页。
- sync 文件传输、快捷 `settings put` 等仍按 ROADMAP 留在 M4；USB 真机与重连竞态需在 M3 专项验证。
