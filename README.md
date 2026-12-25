<div align="center">

<img src="docs/assets/banner.svg" alt="ESP32 ADB Host" width="100%">

# ESP32 ADB Host

**A pocket-sized ADB host on ESP32-S3 — USB-OTG & Wi-Fi, with a round touch screen.**

[![CI](https://github.com/congduan/esp32-adb-host/actions/workflows/ci.yml/badge.svg)](https://github.com/congduan/esp32-adb-host/actions/workflows/ci.yml)
[![Release](https://img.shields.io/github/v/release/congduan/esp32-adb-host?include_prereleases&sort=semver)](https://github.com/congduan/esp32-adb-host/releases)
[![License](https://img.shields.io/badge/license-Apache--2.0-blue.svg)](LICENSE)
[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v5.5.5-orange.svg)](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/)
[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C.svg)](#)
[![Website](https://img.shields.io/badge/website-congduan.github.io%2Fesp32--adb--host-4c8dff.svg)](https://congduan.github.io/esp32-adb-host/)

[English](README.md) · [简体中文](README.zh-CN.md)

</div>

---

## What is this?

**ESP32 ADB Host** turns an ESP32-S3 board with a round AMOLED screen into a
standalone **Android Debug Bridge (ADB) host** — no PC, no phone-side app.

It lists nearby Android devices on the touch screen, lets you tap to connect,
and runs ADB sessions (shell, sync, wireless-debugging pairing) from the device
itself. The ADB protocol layer is a clean C++17 port of AOSP's `adb`, and is
compiled & unit-tested on Linux without any hardware.

```text
┌──────────────────────────────┐
│  ESP32-S3 round AMOLED 480²  │   tap a device →
│  ADB devices                 │   connect · shell · pair
│  ● Wi-Fi 10.0.0.5  :5555     │
│  ○ USB-OTG  Pixel 8          │   portable ADB, no PC
└──────────────────────────────┘
```

## Features

- **Dual transport**
  - **USB-OTG host** — ESP32-S3 native USB enumerates the phone's ADB interface
    (`class ff / subclass 42 / protocol 01`), bulk IN/OUT, RSA-2048 auth.
  - **Wi-Fi** — built-in SoftAP (phone joins `esp32-adb`, no router needed) or
    STA; DHCP-lease discovery; TCP transport; mDNS browsing for Android wireless
    debugging (`_adb-tls-pairing._tcp`, `_adb-tls-connect._tcp`).
- **AOSP-faithful protocol core (`adb_core`)**
  - 24-byte ADB framing, `CNXN` / `A_AUTH` / `OPEN` / `OKAY` / `WRTE` / `CLSE`
  - RSA-2048 `A_AUTH` token signing, Android public-key format, key generation
  - shell v2 (`shell,v2,raw:`) with stdout/stderr/exit code
  - sync v1 codec + push/pull entry points
  - **SPAKE2 pairing** (port of BoringSSL `spake25519.cc`), AES-128-GCM +
    HKDF-SHA256, `pairing_connection` (`SPAKE2_MSG` ⇄ `PEER_INFO`)
- **Touch UI (LVGL 9)** — device list, device detail (port keypad, key
  fingerprint), shell output with preset commands, QR pairing screen.
- **QR-code wireless pairing** — displays
  `WIFI:T:ADB;S:studio-xxxxxxxxxx;P:<password>;;` for Android's *Pair device
  using QR code* flow, plus 6-digit code fallback.
- **Console over UART0** — `help`, `devices`, `scan`, `wifi <ip> [port]`,
  `connect`, `shell <cmd>`, `disconnect`, `key info|regen`, `pair`,
  `paircode`, `mdns`, `pairstatus`.
- **Tested on Linux** — `host_tests/` (CMake + mbedTLS) covers protocol,
  crypto, connection state machine and pairing end-to-end.

## Project status

| Milestone | Scope | Status |
|---|---|---|
| **M1** | ESP-IDF skeleton · `adb_core` protocol + RSA auth · board/UI · USB & Wi-Fi skeletons | ✅ |
| **M2** | NVS key store · SoftAP discovery · real TCP → `CNXN`/`A_AUTH` → shell · real UI | ✅ |
| **M3a** | SPAKE2 + pairing protocol (host-tested) · QR pairing screen · mDNS browse | ✅ |
| **M3b** | TLS 1.3 transport, client certs, end-to-end wireless pairing + TLS connect | 🟡 software/build passed; hardware validation pending |
| **M4** | Quick actions, sync file push/pull, visual polish, settings UI | 🟡 software/build passed; hardware validation pending |
| **M5** | Stability, logs, CI/release hardening | 🟡 logs/CI/docs/Release done; long-run stability ⏳ hardware pending |

See [ROADMAP.md](ROADMAP.md) for the full checklist. What is verified in
software vs. what needs real hardware is tracked honestly in `docs/m*-notes.md`;
M5a adds an in-app system logs page and error-log capture (software/firmware
build/CI passed, hardware validation pending; see `docs/m5a-notes.md`).

> **Release `v0.2.0` is a developer preview.** Plaintext TCP ADB works for
> devices with `adb tcpip 5555` enabled; Android 11+ wireless debugging uses the
> TLS 1.3 + SPAKE2 pairing path implemented in M3b (software/build passed,
> hardware validation pending). USB-OTG host needs external 5 V VBUS (see below).

## Hardware

Target board: **Waveshare ESP32-S3-Touch-AMOLED-2.16**

| Part | Model |
|---|---|
| MCU | ESP32-S3, 16 MB flash, 8 MB octal PSRAM |
| Display | 2.16″ 480×480 round AMOLED, CO5300, QSPI |
| Touch | CST9220, I²C (0x5A) |
| PMIC | AXP2101, I²C (0x34) |

- Pin map and panel init values: [docs/hardware.md](docs/hardware.md).
- **USB-OTG wiring**: the board's USB-C is wired as a device-only port and
  cannot power a phone. To use USB-OTG mode you need a powered OTG adapter
  (external 5 V on VBUS, D+/D− to GPIO19/20, common GND). Wi-Fi mode needs no
  extra wiring.
- Other boards: the board layer in `firmware/components/board/` is isolated; see
  [docs/faq.md](docs/faq.md#can-i-use-a-different-board).

## Flashing a release

Grab the latest firmware from [Releases](https://github.com/congduan/esp32-adb-host/releases):

- `esp32-adb-host-merged.bin` → flash at **`0x0`** (single image, easiest), or
- `bootloader.bin` + `partition-table.bin` + `esp32_adb_host.bin` via `flash_args`.

```bash
# Option A — web flasher: https://espressif.github.io/esptool-js/  (address 0x0)
# Option B — CLI:
python -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  write_flash 0x0 esp32-adb-host-merged.bin
```

**Hold BOOT while resetting** to enter download mode: the firmware uses the
native USB port as a USB-OTG host and does not expose a serial port over USB-C.
Full instructions: [docs/flashing.md](docs/flashing.md).

After boot: SoftAP `esp32-adb` / `12345678`, console on UART0 at 115200 baud.

## Building from source

### Host tests (Linux — no hardware)

Requires `cmake`, a C++17 compiler, `pkg-config`, `libmbedtls-dev`.

```bash
cmake -S host_tests -B host_tests/build -DCMAKE_BUILD_TYPE=Release
cmake --build host_tests/build -j
ctest --test-dir host_tests/build --output-on-failure
```

### Firmware (ESP-IDF v5.5.5, target `esp32s3`)

```bash
. $IDF_PATH/export.sh
cd firmware
idf.py set-target esp32s3
idf.py build
idf.py size
```

Managed components (LVGL 9, `espressif/mdns`) are fetched automatically on the
first build. Firmware layout: `firmware/main/` (app, console, NVS key store,
pairing manager) and `firmware/components/` (`adb_core`, `adb_usb`, `adb_wifi`,
`board`, `ui`, `qr`).

## Using it

1. **Connect a phone** — join the `esp32-adb` SoftAP (for Wi-Fi) or wire USB-OTG.
2. On the device list, tap the phone entry → **Device detail**.
3. Set the port if needed (default `5555`; keypad opens on tap) and tap
   **Connect**. For USB, accept *Allow USB debugging* on the phone (the device
   shows the public-key fingerprint).
4. Tap **Shell** → run preset commands (`getprop`, `pm list packages`,
   `settings get secure authentication_state`, …) and read the output.
5. **Pair a new phone (Android 11+)** — *Pair new device* → QR code is shown;
   on the phone: *Developer options → Wireless debugging → Pair device with QR
   code*, scan the screen. mDNS discovery for the pairing/connect services and
   the TLS 1.3 + SPAKE2 handshake are implemented (M3b: software/build passed,
   hardware validation pending).

Console commands mirror the UI on UART0 (`help` prints them all).

## Architecture

<img src="docs/assets/architecture.svg" alt="Architecture" width="100%">

- `adb_core` — portable C++17 protocol layer, zero ESP-IDF dependencies,
  fully covered by host tests.
- `adb_usb` / `adb_wifi` — `ITransport` implementations (USB-OTG bulk, TCP/TLS).
- `board` — CO5300 QSPI AMOLED + CST9220 touch + AXP2101 PMIC.
- `ui` — LVGL 9 screens, snapshot-polling model (no cross-task LVGL calls).
- `main` — `DeviceManager` state machine, NVS key store, pairing manager,
  UART0 console, FreeRTOS worker.

Deeper design notes: [ARCHITECTURE.md](ARCHITECTURE.md) ·
protocol/AOSP mapping: [docs/aosp-port-map.md](docs/aosp-port-map.md) ·
FAQ: [docs/faq.md](docs/faq.md).

## AOSP port & licensing

ADB protocol semantics (framing, auth signing, shell v2, sync, pairing flow)
are ported from AOSP `packages/modules/adb` (Apache-2.0); ported files keep
their upstream copyright headers. SPAKE2 follows BoringSSL `spake25519.cc`
(Apache-2.0); Ed25519 group ops reference TweetNaCl (public domain); QR encoding
uses Nayuki's `qrcodegen` (MIT). Full attributions: [docs/THIRD_PARTY.md](docs/THIRD_PARTY.md).

```bash
tools/fetch-aosp-ref.sh   # fetch all upstream reference sources into reference/ (gitignored)
```

## Contributing

Contributions welcome — see [CONTRIBUTING.md](CONTRIBUTING.md) and
[CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md). Security issues: [SECURITY.md](SECURITY.md).
Questions / hardware reports: [Discussions](https://github.com/congduan/esp32-adb-host/discussions)
or the issue templates.

## License

[Apache License 2.0](LICENSE) © congduan
