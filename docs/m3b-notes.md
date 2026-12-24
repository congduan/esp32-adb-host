# M3b 实现说明

本轮实现 TLS 1.3 客户端传输、自签客户端证书、无线调试配对工作任务及 TLS ADB 连接。没有板子或手机，真机握手、配对和 shell 互通尚未验证。

## API 与配置核对

以本机 ESP-IDF 5.5.5 携带的 mbedTLS 3.6.6 头文件和 Kconfig 为准：

- defaults 与本地 sdkconfig 同步启用 `CONFIG_MBEDTLS_SSL_PROTO_TLS1_3`、`CONFIG_MBEDTLS_SSL_KEYING_MATERIAL_EXPORT`、`CONFIG_MBEDTLS_SSL_TLS1_3_COMPATIBILITY_MODE`、`CONFIG_MBEDTLS_SSL_TLS1_3_KEXM_EPHEMERAL`。PSK / PSK_EPHEMERAL 保留 Kconfig 默认 y；生成的 build/config/sdkconfig.h 已确认这些配置生效。
- `mbedtls_ssl_conf_min_tls_version/max_tls_version` 使用 `MBEDTLS_SSL_VERSION_TLS1_3`；客户端证书通过 `mbedtls_ssl_conf_own_cert` 配置；3.x `mbedtls_pk_parse_key` 有 7 个参数。
- `mbedtls_ssl_export_keying_material` 存在。标签 `adb-label` 用长度 **10（含 NUL）**，64 字节输出、无 context，与参考 tls/tls_connection.cpp 的 sizeof(label) 一致。
- 证书用 `mbedtls_x509write_crt_*`，v3、serial=1、SHA-256、C=US/O=Android/CN=Adb、自签、critical CA:TRUE、critical digitalSignature/keyCertSign/cRLSign、SKI hash。固定有效期 2026-01-01 至 2036-01-01；参考实现是生成时起 10×365 天。
- 本机启用 deprecated API removal；首次固件构建暴露 MPI 版 `mbedtls_x509write_crt_set_serial` 不可用，3.x 改用 `set_serial_raw`（可写字节指针），2.x 保留 MPI 版，已加入版本分支。
- `Crypto::cert_pem()` 是允许的成员函数接口变体，复用既有 mbedTLS 2.x/3.x 私钥导入兼容层。

## 源码核对差异

 `PairingConnection` 已在内部拼接；因此只传原始会话密码与独立 64 字节 exporter，避免重复追加。配对端口本身也是 TLS，`TlsTransport` 内部拥有 `TcpTransport`，不需要额外再建立一条 TCP 连接。

参考 pairing_connection 的 SetupTlsConnection 和 transport.cpp 的 ADB_HOST TLS 流程允许任意对端证书，本实现使用 VERIFY_NONE。旧 m3a-notes 对未来连接阶段按 GUID/证书校验的描述不是本轮实际行为；GUID 用于服务匹配，不能视作服务端证书身份验证。

## 生命周期与接线

- TLS 传输独占 ssl/conf/crt/key/RNG，非阻塞 TCP BIO 以单次操作截止时间等待；握手默认 10 秒。失败清理、close 与析构可重复调用。write 超时关闭 TLS，避免跨调用破坏 mbedTLS 重试缓冲区约束。
- KeyStore 在后台生成/缓存证书，通过锁保护的 identity() 同时取得匹配的 cert/key。regenerate 强制生成新密钥并覆盖持久化值，不再重新加载旧值。
- PairingManager 独立 16KiB 工作任务等待密钥、握手、exporter、运行现有 PairingConnection，要求 peer type=1 且 GUID 非空。状态含 Pairing/Paired，UI 和 pairstatus 展示 GUID/错误。新会话使旧结果失效；已有网络操作仍会在超时前完成退出。
- mDNS 轮询保持独立，成功后按实例名中的 GUID 尝试一次自动连接；也可以手动点选 TLS 设备。GUID 当前仅保留在 RAM，不写 known-hosts NVS。
- DeviceManager 对 wifi_tls 先发明文 CNXN，收到 STLS（版本 0x01000000）后回 STLS（arg1=0、空载荷），在同一 TCP socket 升级 TLS 1.3，随后只等待设备主动发送加密 CNXN，不重发 CNXN；升级后 AUTH 为协议错误。依据 reference/aosp-adb/adb.cpp:318-325,448-462、transport.cpp:513-555、daemon/adb_wifi.cpp:215-221。配对端口仍建连即 TLS。之后复用 getprop 与 shell 路径。TLS 握手错误带 mbedTLS 文本。客户端证书被拒绝可能延迟至首次读，只有 ADB 握手通过才进入 connected。USB/明文入口保持原有路径。

## 验证与限制

host_tests 四组通过；crypto_tests 增加证书 PEM 回读、subject/issuer CN、2048 位公钥、用证书公钥验证原私钥签名及 CA/version 检查。既有配对协议测试保持通过。主机 mbedTLS 2.28 无法覆盖 TLS 1.3，主机测试不代表手机端互通。

固件 `idf.py build && idf.py size` 通过：bin `0x1cd640`（1,889,856 B），4MiB 分区余 55%；Flash Code 1,271,258 B，Flash Data 485,396 B，DIRAM 208,495/341,760 B（61.01%），IRAM 16,384/16,384 B。仅有既有 SimSun 字体弃用警告。仅更新本地 sdkconfig 一次，没有 fullclean，只有既有 build 目录；构建使用 make-j2 包装，同一时间只运行一个编译。

## 真机验证与 M4 建议

1. QR / 六位码分别完成配对；检查错码、TLS 超时、断网、服务消失及反复重新生成会话。
2. 对比手机端已配对列表，配对后 GUID 服务自动连接、CNXN、getprop、shell，再重启验证 NVS 密钥身份持续有效。
3. key regen 后旧信任应失效，重新配对后恢复；测任务栈高水位、堆峰值、长时间重连泄漏。
4. 回归明文 Wi-Fi 和外部 VBUS 供电的 USB AUTH/shell。
5. M4 优先补六位码模式的目标选择（当前选择第一个 adb-* 服务）、mDNS 过期回收、known-hosts/密钥重生成的会话管理、取消中的即时断开和 UI 错误换行，再接快捷动作与 sync。

## M3b 修复轮

连接测试覆盖 STARTTLS 成功、升级失败、升级后 AUTH、错误版本和重复 STLS，验证只发送一次 CNXN。mDNS 实例身份独立于显示名，明文与 TLS 设备隔离；自动连接每会话只尝试一次。密钥重新生成会清除缓存并阻止旧结果发布，等待密钥期间每秒检查会话取消。

mbedTLS 使用外部 PSRAM，SPIRAM_MALLOC_ALWAYSINTERNAL=4096，adb-mgr 栈增至 16KiB，PEM 临时缓冲改堆分配。配对状态行与按钮行间距增至 40px，长错误换行仍待真机检查。

修复后单次固件 build 与 size 通过：bin 1,891,632 B（较基线 +1,776），Flash Code 1,272,682 B（+1,424），Flash Data 485,744 B（+348），DIRAM 208,495 B、IRAM 16,384 B 均不变。生成配置确认外部分配为 1。主机四组测试全部通过；仅有既有字体弃用警告。
