# AOSP adb 移植对照

参考源码：AOSP `packages/modules/adb`（`refs/heads/main`，Apache-2.0）。
抓取：`tools/fetch-aosp-ref.sh` → `reference/aosp-adb/`（不入库）。

## 文件映射

| AOSP 文件 | 本项目目标 | 说明 |
|---|---|---|
| `adb.h` | `adb_core/include/adb_protocol.h` | 命令字常量（`A_CNXN=0x4e584e43` 等）、`MAX_PAYLOAD=1MiB`、版本号 `0x01000001`、24B `amessage` 布局 |
| `adb.cpp`（`send_packet`/`handle_packet` 部分） | `adb_core/src/adb_packet.cpp` | 帧头打包/校验（`magic = cmd ^ 0xffffffff`；`data_check` = payload 字节和） |
| `client/auth.cpp`（`adb_auth_sign`、`CalculatePublicKey` 部分） | `adb_core/src/adb_crypto.cpp` | RSA 签名与公钥编码 |
| `adb_io.cpp` | `adb_core/src/adb_io.cpp` | 带超时的整段读写助手 |
| `shell_protocol.h` / `shell_service_protocol.cpp` | `adb_core/src/shell_protocol.cpp` | shell v2 包（1B id + 4B LE len，id 0..5） |
| `file_sync_protocol.h` / `client/file_sync_client.cpp` | `adb_core/src/sync_client.cpp` | sync v1：`STAT`/`SEND`/`RECV` + `DATA`/`DONE`/`OKAY`/`FAIL` |
| `pairing_auth/pairing_auth.cpp`、`pairing_auth/aes_128_gcm.cpp` | `adb_core/src/pairing_auth.cpp` | SPAKE2 + HKDF-SHA256 + AES-128-GCM（M3a） |
| `pairing_connection/pairing_connection.cpp` | `adb_core/src/pairing_connection.cpp` | 配对包头/PeerInfo 状态机（M3a，阻塞式 `ITransport`，TLS exporter 由调用方传入） |
| BoringSSL `crypto/curve25519/spake25519.cc` | `adb_core/src/spake2.cpp` + `ed25519_group.cpp` | SPAKE2 群运算与协议（M3a，Ed25519 群运算取自 TweetNaCl public domain） |
| `daemon/auth.cpp`（参考） | — | 设备侧验证逻辑，用于对照签名/公钥校验语义 |
| `client/usb_libusb.cpp`、`transport_usb.cpp` | `adb_usb/` | 仅参考 USB 传输语义（interface class 0xff/0x42/0x01，bulk 端点），实现在 ESP-IDF `usb_host` 上重写 |

## 关键协议事实（已从 AOSP 源码核对）

### 帧头（`adb.h`）

```
struct amessage {
  uint32_t command;
  uint32_t arg0;
  uint32_t arg1;
  uint32_t data_length;
  uint32_t data_check;
  uint32_t magic;       // command ^ 0xffffffff
};  // 24 bytes, little-endian on wire
```

命令字：

| 名称 | 值 | 用途 |
|---|---|---|
| A_SYNC | 0x434e5953 | 同步（旧） |
| A_CNXN | 0x4e584e43 | 建连（版本、maxdata、banner） |
| A_OPEN | 0x4e45504f | 打开服务流（`shell:...`） |
| A_OKAY | 0x59414b4f | 流确认/流控 |
| A_CLSE | 0x45534c43 | 关闭流 |
| A_WRTE | 0x45545257 | 写数据 |
| A_AUTH | 0x48545541 | 认证（arg0 = 1 TOKEN / 2 SIGNATURE / 3 RSAPUBLICKEY） |

### 认证（`client/auth.cpp`）

- 设备发 `A_AUTH` + `arg0=AUTH_TOKEN(1)` + 20 字节随机 token。
- Host 计算 `RSA_sign(NID_sha1, token, 20, sig, ...)`（即 PKCS#1 v1.5，SHA-1 DigestInfo 前缀 + 20B token，RSA-2048 → 256 字节），回 `A_AUTH` + `arg0=AUTH_SIGNATURE(2)` + 256B 签名。
- 若设备继续发 TOKEN，host 回 `A_AUTH` + `arg0=AUTH_RSAPUBLICKEY(3)` + 文本公钥，手机弹出「允许 USB 调试」。
- **Android 公钥格式**（`android_pubkey_encode`）：base64( struct `RSAPublicKey` { u32 modulus_size_words=64 (LE); u32 n0inv; u32 n[64] (LE words); u32 rr[64]; u32 exponent } ) 后接 `" user@host"`（空格 + 标识）。本项目 host 标识统一 `esp32-adb-host`。
- mbedTLS 实现要点：公钥用 `mbedtls_rsa_import_raw` / `mbedtls_rsa_complete`；签名可用 `mbedtls_rsa_pkcs1_sign` + 自定义 padding（等价构造 DigestInfo 后做 raw private op），或 `mbedtls_pk_sign` 配合 SHA-1（注意 mbedTLS `MBEDTLS_RSA_ALT`/hash 支持：SHA-1 须在 `mbedtls_config.h` 启用 `MBEDTLS_SHA1_C`，IDF 默认开启）。

### shell

- 旧协议服务名 `shell:<cmd>`（明文流）。
- 新协议 `shell,v2,TERM=xterm,RAW:<cmd>`：连接后数据为 shell v2 包（`ShellProtocol`）：
  `[1B id][4B LE len][data]`，id：0=stdin 1=stdout 2=stderr 3=exit 4=closeStdin 5=winsize。
- 本项目默认用 v2；设备不支持时回退旧流（依靠 `A_OPEN` 的 `A_CLSE`/`A_OKAY` 结果判断或 banner features）。

### sync（文件）

- 通道名 `sync:`；帧格式 `[4B LE len][4B cmd ascii][payload]`。
- 客户端发 `STAT`/`SEND`/`RECV`；数据包 `DATA`/`DONE`；响应 `OKAY`/`FAIL`。
- M4 才接入 UI；M1 只需编解码 + 单测。

### 无线调试（Android 11+）

- `adbd` 的 `_adb-tls-connect._tcp` 端口为 **TLS**；未配对时 TLS 握手被拒（客户端证书不被信任）。
- 配对流程（`pairing_connection`）：手机「无线调试 → 使用配对码配对」显示 6 位码；PC/主机连接配对端口（`_adb-tls-pairing._tcp`），走 SPAKE2（AOSP `pairing_auth`，密码 = 6 位码）派生密钥，通过 TLS 1.3 keying material exporter（RFC 5705）导出验证串，双向确认后把客户端证书加入信任。
- 细节待 M3 按 AOSP 源码逐函数移植（AOSP 用 BoringSSL + libspake2；ESP32 侧用 mbedTLS，需要评估 TLS 1.3 + exporter 支持，必要时 vendor wolfSSL）。

## 许可与归属

移植文件头保留 AOSP Apache-2.0 版权头，并在文件内注明 `Port of packages/modules/adb/<file> (AOSP, Apache-2.0)`。
