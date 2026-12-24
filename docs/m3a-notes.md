# M3a 实现说明（配对加密/协议层 + 二维码配对界面 + mDNS）

M3a 完成 Android 11+ 无线调试配对的**纯协议层**（可主机测试）、圆屏二维码配对界面、6 位配对码入口和 mDNS 服务浏览。TLS 1.3 传输、证书生成/信任、真实 SPAKE2 配对端到端连接留给 M3b；因此本轮所有协议正确性均来自主机测试，**真机互通性待 M3b/真机验证**。

## 源码核对与取舍

- **SPAKE2 名称长度**：AOSP `pairing_auth.cpp` 中 `kClientName = "adb pair client"`、`kServerName = "adb pair server"` 并用 `sizeof(...)` 传长度；两串均为 15 字符 + NUL = **16 字节**（简报写 17 字节，按源码为准）。
- **SPAKE2 实现**：`ed25519_group.{h,cpp}` 从 TweetNaCl（public domain）移植 gf 域运算、extended 坐标点加/标量乘、压缩点编解码与 `modL` 约减（等价 `x25519_sc_reduce`）。注意 TweetNaCl `unpackneg` 返回编码点的**负点**，`point_unpack` 再取负以匹配 BoringSSL `x25519_ge_frombytes_vartime` 的编码语义（x 奇偶位与 sign bit 一致）。`spake2.{h,cpp}` 按 BoringSSL `spake25519.cc` 逐行对应：M/N 压缩常量、64 字节随机 → reduce → ×8 得 private、`SHA512(password)` 全量保存、password scalar hack（按低 3 位依次加 `l/2l/4l`）、mask = scalar × M/N、P* = private·B + mask；`process_msg` 解压 Q*、unmask、shared = private·Q、SHA-512 转录（8 字节 LE 长度前缀；alice = my_name, their_name, my_msg, their_msg, shared, password_hash；bob = their_name, my_name, their_msg, my_msg, shared, password_hash）。SHA-512 使用 mbedTLS，未 include 任何 ESP-IDF 头。
- **PairingAuth**：`msg()` 固定 32 字节；`init_cipher` 只允许尝试一次，成功时以 SPAKE2 64 字节输出为 IKM 做 HKDF-SHA256（salt 空、info = `"adb pairing_auth aes-128-gcm key"`、L=16）。因主机 mbedTLS 2.28 与 IDF mbedTLS 3.6 配置差异，HKDF 用 `mbedtls_md_hmac` 手写（RFC 5869），避免依赖 `mbedtls_hkdf` 可用性。AES-128-GCM 用 `mbedtls_gcm_*`，12 字节 nonce = 64 位小端计数器零填充，加密/解密各自独立计数器从 0 递增，失败不递增；16 字节 tag 追加在密文尾部。`SafeEncryptedSize(len)=len+16`；`SafeDecryptedSize(len)` 按 AOSP `Aes128Gcm::DecryptedSize` 返回 `len`（输出缓冲区上界），实际解密输出为 `len-16`。
- **PairingConnection**：包头 6 字节 `{version=1, type, payload_len u32 BE}`，type 0=SPAKE2_MSG、1=PEER_INFO；校验 version==1、type∈{0,1}、`0 < payload_len <= 16384`。口令 = 调用方配对口令 + 64 字节 exported key material（构造函数显式传入 64B，M3b 传入 TLS exporter label `"adb-label"` 的 64 字节导出值，主机测试传固定值）。流程：双方先发/收 SPAKE2 消息 → `init_cipher` → 发/收加密 PeerInfo（8192B = 1B type + 8191B data，密文 8208B）→ 解密后必须恰为 8192B；返回对端 type/data 与结构化错误。阻塞式基于现有 `ITransport`，超时/部分读写循环处理。
- **二维码界面**：`firmware/components/qr/` 原样 vendor qrcodegen（MIT），`ui.cpp` 用 `lv_canvas`（RGB565，缓冲区放 PSRAM）绘制白底黑码，四周留 4 模块静区。payload 为 51 字符（version 4、33 模块，+8 静区=41 模块），目标 300px 时按整数倍放大为 **287px**（scale=7）；为同时容纳标题、`P:` 文本、状态行和三个 48px 按钮并避免 480 圆屏四角裁切，实际 QR 边长小于简报的 340–380px（320px 以上会与下方控件/圆屏边缘冲突）。亮色方块在圆屏内居中（y=60 起）留出边距。二维码模式状态：等待手机扫码… / 已发现配对服务 ip:port；配对码模式隐藏 QR，居中显示 6 位码与“配对码模式：等待手机开启配对服务”。
- **PairingManager（main/）**：`start_qr()` 生成 `S="studio-"+10 位 [A-Za-z0-9]`、`P=16 位 [A-Za-z0-9]`、`payload="WIFI:T:ADB;S:<S>;P:<P>;;"`，状态 `waiting_scan`；`start_code(digits)` 校验 6 位数字，密码即 6 位码，等待 `adb-` 前缀实例；后台任务周期查询 `_adb-tls-pairing._tcp` 匹配 `S`（QR）或 `adb-*`（code）→ `found_service` 记录 ip/port/instance；同时查询 `_adb-tls-connect._tcp`，通过 `DeviceManager::add_wifi_tls()` 以 `kind="wifi_tls"`、名称=instance、端点=ip:port 加入设备列表。M3b 前点击此类设备连接会失败并显示“TLS 连接待 M3b”。
- **mDNS**：`firmware/main/idf_component.yml` 锁定 `espressif/mdns: "1.16.1"`（`dependencies.lock` 同步）。`adb_wifi` 在 SoftAP netif 创建后调用 `mdns_init()`（组件默认 `CONFIG_MDNS_PREDEF_NETIF_AP=y` 会在 `WIFI_EVENT_AP_START` 启用 AP IPv4），并在 `esp_wifi_start()` 成功后显式 `mdns_netif_action(ap_netif, MDNS_EVENT_ENABLE_IP4)` 兜底。`wifi_mdns_query(service, proto, timeout_ms, max_results)` 使用 `mdns_query_ptr`，解析 `mdns_result_t` 的 `instance_name`/`hostname`/`port`/IPv4 `addr` 链表并 `mdns_query_results_free`。
- **UI / Console**：ScreenList 顶部新增「配对新设备」按钮进入 `ScreenPair`（标题「无线调试配对」、QR canvas、`P:` 文本、状态行、重新生成/输入配对码/返回三个 90×48 按钮）；「输入配对码」复用 M2 数字键盘弹层（6 位）。Console 新增 `pair`、`paircode <6位>`、`mdns`、`pairstatus`。
- **AOSP 映射**：见 `docs/aosp-port-map.md`（已更新 pairing_auth/pairing_connection/spake2 行）。

## 主机测试（实际执行）

```bash
cd /home/ubuntu/esp32-adb-host && cmake -S host_tests -B host_tests/build && cmake --build host_tests/build -j2 && ctest --test-dir host_tests/build --output-on-failure
```

结果：4/4 通过（`protocol_tests`、`crypto_tests`、`connection_tests`、新增 `pairing_tests`）。`pairing_tests` 覆盖：
- Ed25519 群运算：模 L 约减、基点压缩编码、unpack/pack、2B 加法与标量乘一致；`2*B` 与 `password_scalar*M` 的压缩编码与独立参考实现交叉核对（已知答案向量）；
- SPAKE2：同口令 64B 密钥相等、错口令密钥不等、消息 32B、篡改对端消息（翻转符号位）密钥不同、非法点安全处理；
- PairingAuth：双向多消息顺序计数器往返、密文/标签篡改失败、失败不推进计数器、错口令解密失败、重复 `init_cipher` 拒绝、长度检查；
- PairingConnection：内存双端回环完整 client↔server（客户端收 type=1+guid、服务端收 type=0+公钥）、错口令失败、不同 exported key 失败、坏包头（version/type/0 payload/16385 payload）拒绝、非法构造参数拒绝。

## 固件构建（实际执行）

```bash
env -u VIRTUAL_ENV HOME=/home/ubuntu IDF_PYTHON_ENV_PATH=/home/ubuntu/.espressif/python_env/idf5.5_py3.12_env \
  bash -c '. /opt/esp/esp-idf/export.sh >/dev/null 2>&1; export PATH="/home/ubuntu/esp32-adb-host/tools/make-j2:$PATH"; cd /home/ubuntu/esp32-adb-host/firmware && idf.py build && idf.py size'
```

结果：`idf.py build` 通过；`esp32_adb_host.bin` = `0x1aaa00` bytes（1,747,456 bytes，分区 4MiB，余 58%）；Flash Code 1,151,118 B，Flash Data 463,132 B；DIRAM 207,463 / 341,760 B（60.7%），IRAM 16,384 / 16,384 B（100%）。仅保留既有 SimSun 字体弃用警告。

## 未完成 / 待 M3b 与真机验证

- **真机互通性未验证**：SPAKE2/配对包格式与 AOSP/BoringSSL 源码逐项对照并通过主机回环测试，但未与真实 Android 设备或 BoringSSL 二进制做交叉测试；M3b 首次真机联调应优先用固定测试向量/对端日志核对 SPAKE2 消息与 HKDF 密钥。
- **TLS 1.3 与 exporter**：`firmware/sdkconfig` 当前 `CONFIG_MBEDTLS_SSL_PROTO_TLS1_3` 未开启、`CONFIG_MBEDTLS_SSL_KEYING_MATERIAL_EXPORT` 未开启；M3b 需启用 mbedTLS TLS 1.3 + keying material exporter（或评估 wolfSSL），实现 `ITransport` 之上的 TLS 层并导出 label `"adb-label"` 的 64 字节。
- **证书生成/信任**：需按 AOSP `crypto/x509_generator.cpp` 生成自签证书（C=US, O=Android, CN=Adb，basicConstraints CA:TRUE、keyUsage keyCertSign/cRLSign/digitalSignature、subjectKeyIdentifier hash，10 年有效期），由 RSA-2048 ADB 密钥派生，配对成功后把对端 `ADB_DEVICE_GUID` 写入 known hosts；配对时允许任意对端证书（`SetCertVerifyCallback` 等价），TLS 连接阶段再按已知 GUID/证书校验。
- **端到端串联**：`PairingManager` 在 `found_service` 时已记录 ip/port/instance，M3b 需在其上建立 TLS 连接（客户端角色，注意 AOSP 中 host 作为 pairing client，password + 64B exporter），调用 `PairingConnection`（peer_type=0 + ADB 公钥字符串），拿到服务端 type=1 GUID；随后 `_adb-tls-connect._tcp` 的 `wifi_tls` 设备连接走 TLS transport → CNXN/AUTH → shell。
- **DeviceManager**：`wifi_tls` 设备目前连接返回“TLS 连接待 M3b”，需要在 worker `do_connect` 中改用 TLS transport 工厂；mDNS 设备清理/过期策略待定。
- **mDNS 真机验证**：SoftAP 上 mDNS 查询/响应、手机扫码后实例名 `S` 的发现、`_adb-tls-connect._tcp` 设备列表刷新；`mdns` 控制台命令打印的是周期轮询缓存结果（最多约 1s 延迟）。
- **UI 真机验证**：QR 287px 在 480 圆屏上的可扫性、圆屏边距、数字键盘 6 位输入、状态行换行与触控命中。
