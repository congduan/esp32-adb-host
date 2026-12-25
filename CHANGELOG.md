# Changelog

All notable changes to this project are documented in this file.
The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/)
and the project follows [Semantic Versioning](https://semver.org/).

## [Unreleased]

_No unreleased changes._

## [0.2.1] - 2026-12-26

### Fixed

- CJK UI text no longer renders as missing-glyph boxes. The built-in LVGL
  SimSun fallback only covers ~250 characters, so labels such as 设备 / 设置 /
  重新扫描 / 手机连接热点 / 刷新 fell through to tofu. The UI now falls back to
  generated per-size CJK fonts (3783 glyphs: all UI-source characters, GB2312
  level-1 Hanzi and punctuation) built by `tools/gen-cjk-fonts.py`; the
  deprecated built-in SimSun font is disabled. See `docs/ui-cjk-font-notes.md`.

## [0.2.0] - 2026-12-25

Second tagged build. Adds sync file transfer with TF-card storage, device
feature negotiation with 64 KiB transfer payloads, the round-screen visual
polish pass, the application settings page and the in-app system logs page.
Software, host tests (8 suites), firmware build and CI passed; hardware
validation is still pending for every display, touch, USB and Wi-Fi path (see
`ROADMAP.md` and `docs/m*-notes.md`).

### Added

- M5a in-app system logs page and error observability: a fixed 64-entry ring
  buffer in `adb_core` (136 B/line = 128 B text + 8 B header, UTF-8-safe
  sanitization and truncation),
  an early `esp_log_set_vprintf()` hook capturing ESP-IDF logs into PSRAM
  while forwarding to UART first under a non-blocking mutex, and a
  virtualized 8-row Logs screen reachable from Settings with level coloring
  and confirmation-gated clear. Key connection, shell, action, file-transfer,
  AP-apply and NVS failure paths now emit `ESP_LOGW`/`ESP_LOGE`. Adds an
  eighth host test suite (`log_tests`); software/firmware build/CI passed,
  hardware validation pending (see `docs/m5a-notes.md`).
- M4f application settings page: runtime-editable SoftAP SSID/password and five
  Shell quick commands persisted in a dedicated `appcfg` NVS namespace with
  printable-ASCII validation in `adb_core` and a seventh host test suite. The
  SoftAP can be reconfigured at runtime via `esp_wifi_set_config()` without
  stopping WiFi or disturbing mDNS, with NVS rollback on failure. Settings are
  reachable from the device list and reuse the M4e design tokens and the
  existing character keypad; Shell presets now resolve by index from persisted
  commands (software/firmware build passed, hardware validation pending; see
  `docs/m4f-notes.md`).

### Fixed

- M5a third-review fixes: the Logs row recycler now retries a timed-out row
  read on the next 30 ms tick even when the buffer generation is unchanged, so
  a hidden gap is not cached until the next log line arrives; the
  unterminated-fragment header probe skips leading ANSI CSI sequences with a
  cursor instead of copying into a 64 B stack buffer (keeping the vprintf hook
  stack at its previous size); the 2-byte UTF-8 truncation host tests now
  actually straddle the 124 B budget (software/host tests/build passed,
  hardware validation pending; see `docs/m5a-notes.md`).
- M5a second-review fixes: log line trimming now runs on the raw slice before
  the 127 B truncation, so padded lines are no longer short-truncated, turned
  into a bare ellipsis, or split mid-codepoint; `valid_utf8_seq()` no longer
  reads `s[pos + 1]` for a trailing single-byte character; the Logs row
  recycler acquires the buffer generation before the line count (matching the
  writer's publish order) and does not cache a generation when a row read
  times out; the unterminated-fragment header probe strips ANSI sequences
  first; host tests cover these boundaries (software/host tests/build passed,
  hardware validation pending; see `docs/m5a-notes.md`).
- M5a review fixes: atomic publication of the global `vprintf` hook with safe
  rollback and ISR/scheduler guard; zero heap allocation and strict RFC 3629
  UTF-8 validation on the log path, with pure ANSI/header parsers covered by
  host tests; exact ESP_LOG_VERSION=1 header parsing and immediate flush of
  truncated/unterminated lines; standard `ESP_LOGW`/`ESP_LOGI` startup messages;
  a 9th recycled label row to close the non-aligned scroll gap plus scroll
  rebind throttling; removal of the plaintext QR pairing password from logs,
  lock-outside shell failure logging, and file-transfer failure log deduplication
  (software/firmware build passed, hardware validation pending; see
  `docs/m5a-notes.md`).
- M4f review fixes: `wifi_start()` revalidates the `CONFIG_ADB_AP_SSID` fallback and both `fill_ap_config()`/`wifi_apply_ap_config()` clamp copies against `wifi_ap_config_t` field sizes with compile-time `static_assert`s; quick-command formatting is canonical (trim, validate, deduplicate, then cap) and `set_quick_command()` rejects empty and cross-slot duplicate commands with distinct UI error messages, eliminating silent slot clearing; the settings row "修改" button now has an action-button outline and the row is non-scrollable; first-boot AP defaults honor valid `CONFIG_ADB_AP_*` before the built-in defaults; AP reconfiguration applies to WiFi before writing NVS and rolls back the running AP if NVS fails; Shell preset buttons use single-line dots instead of clipped wrapping (software/firmware build passed, hardware validation pending; see `docs/m4f-notes.md`).
- M4e review fixes: the Shell status line now uses `COL_WARN` for non-zero exit
  codes and for the "exit status unknown" case instead of showing green;
  the pairing QR canvas targets 205 px again (Version 4 payload yields 5 px
  modules instead of the 164 px / 4 px modules hit at 190 px) with the password
  label, status box and button row re-spaced; long device names on the Device,
  Actions and Shell screens and the TF status line on Files truncate with dots
  instead of wrapping over adjacent controls; `docs/m4e-notes.md` line
  references, per-screen font tiers and QR pixel arithmetic were corrected and
  the radial-margin model documented (software/firmware build passed, hardware
  validation pending).
- M4d review fixes: `maxdata` resets to 4 KiB on every transfer failure path;
  the receive header check rejects packets over the advertised 64 KiB budget;
  a failed PSRAM scratch allocation drops the sync chunk back to 4 KiB instead
  of falling back to a 64 KiB internal-heap vector; `sync_push` rejects an
  oversized `SyncSource::read()` result; tests now prove the caller-owned
  scratch is actually written and cover `arg1 = 0`/clamp, reconnect, transfer
  failure reset and >64 KiB receive rejection (software/firmware build passed,
  hardware validation pending).
- M4c second review fixes: the plain-shell output excerpt is now copied by
  whole UTF-8 code points (no cut characters or dangling lead bytes); the
  packages page marks an empty list as "exit status unknown" when the device
  has no `shell_v2` instead of silently showing "0 apps"; banner NUL search is
  bounded to `kMaxBannerLen`; regression tests now actually hit the residual
  half-frame, NUL-terminated banner and overlong-banner truncation branches
  (software/firmware build passed, hardware validation pending).
- M4c review fixes: transport errors, timeouts and disconnects no longer claim
  that the device lacks `shell_v2`; `A_CNXN` banner parsing now enforces
  length (`kMaxBannerLen = 4096`) and feature-count (`kMaxFeatures = 64`)
  bounds and clears cached device features on failed connect/disconnect; plain
  `shell:` write actions (`am force-stop`, `settings put/delete`) no longer show
  green success or optimistically overwrite the cached setting value, and
  surface a bounded excerpt of device output instead (software/firmware build
  passed, hardware validation pending).
- ADB authorization no longer resends the public key forever after the phone
  rejects it; a repeated `AUTH_TOKEN` after `AUTH_RSAPUBLICKEY` now fails with
  an authorization-denied error.
- File transfer state is reset on disconnect and when re-entering the Files
  page; sync SEND sends `S_IFREG | perm` and rejects non-regular modes;
  early pull cancellation aborts the sink; `storage_error()` is race-free and
  SPI3 is released when TF mount fails.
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

### Changed

- UI visual polish (M4e): centralized round-screen design tokens (colors,
  spacing, card radii, button heights, three font tiers), enforced circular
  chord geometry for headers, lists, buttons and keypads, standardized
  top-level headers and 210x52 back buttons, kept every touch target at least
  48x48, wrapped the confirm dialog message in a scrollable box, and kept all
  animations off (software/firmware build passed, hardware validation pending).

### Added

- 64 KiB transfer payload (M4d): host `A_CNXN` advertises `arg1 = 65536`
  while the banner text stays under `MAX_PAYLOAD_V1` (4096 B); effective
  `maxdata` is raised to `min(device arg1, 64 KiB)` only when the device banner
  advertises `shell_v2`, otherwise it stays at 4096 B; `sync_push`/`sync_pull`
  accept a configurable chunk (clamped to `SYNC_DATA_MAX` = 64 KiB and derived
  from the negotiated maxdata) backed by a PSRAM scratch buffer at the ESP-IDF
  boundary, with `adb_core` remaining ESP-IDF-free (software/firmware build
  passed, hardware validation pending).
- Device feature negotiation (M4c): parse the device `A_CNXN` banner
  `features=` list, gate `shell,v2,raw:` on `shell_v2`, and fall back to plain
  `shell:` (raw stdout, exit code unknown) otherwise; host banner advertises
  only `shell_v2`; UI, console and actions report "exit code unknown" instead
  of a fabricated exit code (software/firmware build passed, hardware
  validation pending).
- First-time ADB authorization prompt UI (M3): `AdbConnection::connect()` now
  accepts an authorization wait window (`kAuthWaitMs`, default 60 s) started
  after `AUTH_RSAPUBLICKEY`, emits `AwaitingAuthorization`, reports distinct
  authorization timeout/denied/cancel errors, and supports cancellation during
  the wait via sliced reads; DeviceManager exposes a lightweight `AuthPrompt`
  status (`auth_prompt()`), cancels promptly on `disconnect()` and preserves a
  disconnected "已取消等待授权" state; UI adds `Screen::AuthPrompt` with device
  name, wrapped host-key fingerprint, guidance, countdown and cancel/back
  button; host `connection_tests` cover delayed consent, timeout, denial and
  cancellation (software/firmware build passed, hardware validation pending).
- Sync v1 file transfer layer in `adb_core`: streaming `push`/`pull` state
  machines (`SEND`/`DATA`/`DONE`/`OKAY`/`FAIL`, `RECV`, `STAT` 16-byte reply),
  incremental `SyncChannel` IO abstraction, `AdbConnection` stream adapter,
  filename sanitizer/path builders, and host `sync_tests` covering frame
  round-trips, FAIL/EOF/timeout paths, multi-chunk files >64 KiB, sanitizer
  rejection table and path assertions (software/firmware build passed, hardware
  validation pending).
- TF card storage component: background SPI3 (MOSI 1/CLK 2/MISO 3/CS 41)
  FATFS mount at `/sdcard`, bounded one-level `storage_list`, free-space query,
  and graceful unmounted fallback; FATFS long filenames (heap) and UTF-8 API
  enabled in `sdkconfig.defaults`.
- DeviceManager `File` task reusing the single worker/stream with lightweight
  `file_status()` polling, per-chunk progress, cancel flag, per-block/total
  timeouts, and clean disconnect drain; console `pull <name>`,
  `push <local> [remote]` and `files`.
- UI Files screen: TF card status/free space, pull via character keypad
  (a-z/A-Z shift, digits and `. _ -`, bounded widgets), push via bounded
  8-slot virtual local-file list, progress bar/bytes, cancel and result text.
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
