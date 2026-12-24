# 第三方代码归属与许可

本项目整体采用 Apache License 2.0（见仓库根目录 `LICENSE`）。以下第三方代码已 vendor 或移植进仓库，原始版权/许可头保留在对应源文件顶部。

| 代码 | 位置 | 许可 | 说明 |
|---|---|---|---|
| AOSP `packages/modules/adb`（pairing_auth / pairing_connection / tls_connection / adb.h 等） | `firmware/components/adb_core/src/pairing_auth.cpp`、`pairing_connection.cpp` 等 | Apache-2.0 | 文件头保留 AOSP 版权与 Apache-2.0 声明，并注明 `Ported from packages/modules/adb/...` |
| BoringSSL `crypto/curve25519/spake25519.cc` | `firmware/components/adb_core/src/spake2.cpp` | Apache-2.0 | 文件头保留 `Copyright 2016 The BoringSSL Authors` 与 Apache-2.0 声明，并注明 `Port of boringssl crypto/curve25519/spake25519.cc` |
| TweetNaCl `tweetnacl.c`（Ed25519 群运算：gf 运算、点加/标量乘、压缩编解码、模 L 约减） | `firmware/components/adb_core/src/ed25519_group.cpp` | Public domain | 文件头保留 TweetNaCl public domain 声明与出处；仅移植群运算所需函数 |
| QR Code generator library（Project Nayuki） | `firmware/components/qr/qrcodegen.c`、`firmware/components/qr/include/qrcodegen.h` | MIT | 原样 vendor，文件头保留 MIT 版权与许可全文 |
| Espressif `espressif/mdns` 组件 | `firmware/managed_components/espressif__mdns/`（由 Component Manager 下载，不入库） | Apache-2.0（见组件内 `LICENSE`） | 通过 `firmware/main/idf_component.yml` 锁定 `1.16.1` |
