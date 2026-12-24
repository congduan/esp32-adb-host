# M1 实现说明

协议层为 C++17，独立于 ESP-IDF；AOSP 对应文件及原 Apache-2.0 版权头保留在文件顶部。固件使用 ESP-IDF 5.5.5、托管 LVGL 9.3.0、UART0 console、Octal PSRAM 与 4MiB factory 分区。

## 源码核对与取舍

- `file_sync_protocol.h` 的 sync 请求/数据帧是 **id 在前，长度在后**。既有移植对照文档写反；STAT 响应另有 16 字节结构，不能当作通用长度帧。本轮 codec 覆盖请求、DATA、DONE、OKAY、FAIL，提供 `begin_push`/`begin_pull` 服务入口，未实现完整文件传输。
- `client/auth.cpp` 使用 SHA-1 DigestInfo 包装原始 20 字节 token，不再次 SHA-1。通过 mbedTLS PKCS#1 v1.5 实现，并由独立公钥验证及解出的编码块测试验证。
- 当前 AOSP 公钥封装入口还位于 `crypto/rsa_2048_key.cpp`，调用外部 `android_pubkey_encode`。本实现生成 524 字节 Android 结构及固定主机标识。
- shell 服务使用 AOSP 小写 `shell,v2,raw:`。不支持旧 shell 自动回退；输出上限 1MiB，单连接单 stream。
- AOSP `transport.cpp` 对版本 `0x01000001` 允许零 checksum。连接接收兼容零 checksum，非零值严格检查；独立帧 codec 默认始终严格验证，发送仍携带字节和。
- 为控制线程归属及直接使用 QSPI 完成回调，本轮使用托管 LVGL + 自有单任务适配，未引入 esp_lvgl_port。中文采用内置 16px 字体回退；英文正文/详情标题/主标题为 16/20/26px，14px 字体也已启用。中文字体有上游弃用警告，待替换为 Source Han Sans。
- 所有设备及连接状态均为 mock。Console 与 UI 共享带 mutex 的 DeviceManager；连接状态经过 connecting 后进入 connected。设备列表、刷新、详情、返回及 Shell 占位可用。未接真实发现/ADB 操作。
- USB 枚举与 transport 类均已提供，但二者尚未由应用会话管理器串接。transport 由调用方保证已 claim 的设备及事件任务生命周期，单线程使用；超时后 close 会 flush 并等待取消回调完成。断开竞争/取消完成时序必须真机验证。
- TCP 当前接受 IPv4 字面量，connect 超时固定 5 秒，读写可传超时；没有 DNS、TLS、SPAKE2。
- 密钥生成/PEM 导入导出 API 已实现；应用尚未接 NVS 密钥持久化。

## 构建兼容性

该安装的 `idf.py -j2 build` 实际返回 `Error: No such option: -j`。进一步核对发现 `IDF_PY_BUILD_JOBS=2` 仅对 Ninja 有效；本机没有 Ninja，Make generator 硬编码 `-j4`。前几次构建实际用了四路（可用内存始终超过 500MB），与任务资源纪律不符。最终通过仓库中的 Make 包装脚本追加 `-j2` 覆盖并重新验收：

```bash
env -u VIRTUAL_ENV IDF_PYTHON_ENV_PATH=~/.espressif/python_env/idf5.5_py3.12_env \
  bash -c '. /opt/esp/esp-idf/export.sh >/dev/null 2>&1; export PATH="/home/ubuntu/esp32-adb-host/tools/make-j2:$PATH"; cd /home/ubuntu/esp32-adb-host/firmware && idf.py build && idf.py size'
```

仅使用一个固件 build 目录，主机测试与固件构建串行运行。不提交 sdkconfig、managed_components、build 或二进制。

## 真机验收与下一步

1. 上电测 AXP2101 默认电压、CO5300 色序/旋转/亮度，检查中文缺字、480×480 安全区域及触摸边缘映射。
2. 无 USB 手机和 USB 初始化失败时，确认屏幕、UART 和 SoftAP 持续运行。
3. 使用外部供电的 VBUS 验证 ff/42/01 枚举、bulk IN/OUT、拔插与超时取消。
4. M2 优先串接 TCP → RSA AUTH → shell v2 真机；再做密钥持久化、重连、错误清理、状态同步和手机授权提示。
5. 后续实现完整 sync 文件循环及 STAT 响应、旧 shell 回退、多设备会话；TLS/SPAKE2/mDNS 按后续里程碑推进。
