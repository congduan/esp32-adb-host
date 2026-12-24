# Changelog

All notable changes to this project are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and the project follows [Semantic Versioning](https://semver.org/).

## [Unreleased]

### Fixed

- Wireless ADB connection now negotiates STLS over plaintext TCP before TLS 1.3.
- Stable mDNS service identity, separate plaintext/TLS device entries, and one-shot auto-connect.
- PSRAM TLS allocation, reduced PEM stack usage, and key regeneration/session cancellation races.
- Long pairing/device/package/setting text now wraps inside bounded scrollable
  areas; the pairing bottom button row is narrowed for the round screen edge.
- Starting a new pairing session cancels an in-flight TCP/TLS operation promptly
  instead of waiting for its timeout.
- Stale `_adb-tls-connect._tcp` device entries are marked lost and pruned after
  consecutive mDNS misses; active TLS devices now require 3 consecutive misses
  (never a single lost mDNS reply), mDNS polls are skipped before mDNS is ready,
  and rediscovery resets lost state and reason.
- Action polling uses a lightweight status snapshot instead of copying the full
  action view every 30 ms; disconnecting drains queued shell/action work, closes
  in-flight states cleanly, and frees cached action results.
- Property key validation no longer accepts `[` `]` or a leading `-`, and all
  action validation uses explicit ASCII checks.
- Package list is now a bounded drag-scroll virtual list (8 recycled row
  buttons) instead of 5-row paging; returning from a package reuses cached items
  and scroll position. Settings keypad honors integer/decimal presets and
  rejects malformed numeric input.

### Added

- TLS 1.3 transport, client certificate generation and end-to-end wireless
  debugging pairing over TLS (M3b; host tests and firmware build passed,
  hardware interoperability pending).
- Dedicated pairing worker, GUID status in UI/console, and one automatic TLS
  ADB connection attempt after pairing.
- Atomic cached certificate/key snapshots and corrected key regeneration.
- Quick actions panel and result screens for device info, package listing,
  force-stop, and settings get/put/delete, backed by a pure host-tested
  validation/command/parser layer and an asynchronous DeviceManager action API
  (M4a; software/firmware build passed, hardware validation pending).
- Console `action info|packages|get|put|del|stop` commands and `actions_tests`
  host test group.

## [0.1.0] - 2026-12-24

Developer preview. First tagged build of the ESP32-S3 ADB host firmware.

### Added

- **`adb_core`** — portable C++17 ADB host protocol layer (no ESP-IDF
  dependencies; tested on Linux):
  - 24-byte ADB packet framing, commands, checksums, stream state machine
    (`CNXN` / `AUTH` / `OPEN` / `OKAY` / `WRTE` / `CLSE`)
  - RSA-2048 `A_AUTH` token signing and Android public-key encoding, key
    generation and PEM import/export, public-key fingerprint
  - shell v2 protocol (`shell,v2,raw:`) with stdout/stderr/exit-code capture
  - sync v1 frame codec + push/pull entry points
  - SPAKE2 pairing auth (port of BoringSSL `spake25519.cc`), AES-128-GCM +
    HKDF-SHA256, and the `pairing_connection` protocol (`SPAKE2_MSG` ⇄
    `PEER_INFO`)
- **Firmware** (ESP-IDF 5.5.5, target ESP32-S3):
  - board support for Waveshare ESP32-S3-Touch-AMOLED-2.16 (CO5300 480×480
    QSPI AMOLED, CST9220 touch, AXP2101)
  - LVGL 9 touch UI: device list, device detail (port keypad, key fingerprint),
    shell output screen with preset commands, QR pairing screen
  - Wi-Fi SoftAP (`esp32-adb` / `12345678`), DHCP-lease discovery, TCP transport,
    plaintext ADB connect (`adb tcpip 5555` devices)
  - USB-OTG host skeleton: ADB interface (`ff/42/01`) enumeration, bulk
    endpoints, `UsbAdbTransport` (hardware validation pending)
  - first-boot RSA key generation + NVS storage, pairing manager with
    `studio-xxxxxxxxxx` QR payload, mDNS browsing for `_adb-tls-pairing._tcp`
    and `_adb-tls-connect._tcp`
  - UART0 console: `devices`, `scan`, `wifi <ip> [port]`, `connect`, `shell`,
    `disconnect`, `key info|regen`, `pair`, `paircode`, `mdns`, `pairstatus`
- **Host test suite** (`host_tests/`, CMake + mbedTLS): protocol, crypto,
  connection, pairing tests.
- **CI**: GitHub Actions for host tests + ESP-IDF firmware build; tag-triggered
  release with flashable images (`esp32-adb-host-merged.bin` and separate
  bootloader/partition/app images) and `SHA256SUMS.txt`.

### Known limitations

- Wireless debugging on Android 11+ requires TLS + SPAKE2 pairing integration
  (M3b) — plaintext TCP works only for devices where `adb tcpip 5555` was enabled.
- USB-OTG host mode requires external 5 V VBUS and has not been validated on
  hardware in this release.
- Display/touch/SoftAP/mDNS paths are build-verified only; see
  [ROADMAP.md](ROADMAP.md) for the hardware validation checklist.
