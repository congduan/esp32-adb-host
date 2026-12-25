# Flashing

Firmware images are published on the [Releases](../../releases) page. Each release
contains:

| File | Purpose |
|---|---|
| `esp32-adb-host-merged.bin` | Single merged image — flash at `0x0` (easiest) |
| `bootloader.bin` / `partition-table.bin` / `esp32_adb_host.bin` | Separate images for flashing with `flash_args` |
| `flash_args` | esptool argument file for the separate images |
| `SHA256SUMS.txt` | Checksums for the above |
| `size.txt` | ESP-IDF memory/size report |

Target board: **Waveshare ESP32-S3-Touch-AMOLED-2.16** (ESP32-S3, 16 MB flash,
8 MB octal PSRAM). Flash size **16 MB**.

## Option A — Web flasher (no toolchain)

1. Open <https://espressif.github.io/esptool-js/> in Chrome or Edge.
2. Connect the board. Put it in **download mode** first (see below).
3. Set the flash address to **`0x0`**, choose `esp32-adb-host-merged.bin`,
   click *Program*.
4. Reset the board — the round screen shows the device list.

## Option B — esptool CLI

```bash
# single merged image
python -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  write_flash 0x0 esp32-adb-host-merged.bin

# or separate images at their offsets
python -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  write_flash 0x0 bootloader.bin 0x8000 partition-table.bin 0x10000 esp32_adb_host.bin

# or, using the provided flash_args (paths relative to a dir containing bootloader/ etc.)
python -m esptool --chip esp32s3 -p /dev/ttyACM0 -b 460800 write_flash @flash_args
```

Verify the download before flashing:

```bash
sha256sum -c SHA256SUMS.txt
```

## Putting the board into download mode

This firmware disables USB-Serial/JTAG and uses the native USB peripheral as a
**USB-OTG host**, so the board normally does **not** present a serial port over
USB-C after boot. To flash:

1. Hold **BOOT** (GPIO0).
2. Briefly press **RESET** (or plug in USB-C while holding BOOT).
3. Release **BOOT**.

The ESP32-S3 ROM bootloader now enumerates as a USB serial device
(`/dev/ttyACM*` on Linux, `COMx` on Windows, `/dev/cu.*` on macOS). After
flashing, press RESET to boot normally.

> If you flashed a different firmware before (e.g. a factory demo that exposes
> USB-Serial/JTAG), the same hold-BOOT trick still works.

## First boot

- **Screen**: shows the ADB device list (empty state until a phone appears).
- **SoftAP**: `esp32-adb` / password `12345678` (configurable via Kconfig:
  `menuconfig → ADB host`).
- **Console**: UART0, 115200 baud. Type `help` for the command list
  (`devices`, `scan`, `wifi <ip> [port]`, `connect`, `shell`, `key info`,
  `pair`, `mdns`, ...).
- **ADB key**: an RSA-2048 key is generated on first boot (takes a few seconds)
  and stored in NVS; the public-key fingerprint is shown on the device page.

## What works in this release (v0.2.0 preview)

- Plaintext Wi-Fi ADB: phones that have `adb tcpip 5555` enabled (or whose
  wireless debugging exposes a plain port) can be connected from the device list.
- QR pairing screen, 6-digit pairing code and mDNS discovery are included; the
  TLS 1.3 + SPAKE2 pairing handshake that completes Android 11+ wireless
  debugging is implemented in firmware (software/build passed, hardware
  validation pending — see [ROADMAP](../ROADMAP.md)).
- Quick actions, sync push/pull to the TF card, the settings page and the
  in-app system logs page are included (software/build passed, hardware
  validation pending).
- USB-OTG host needs **external 5 V VBUS** wired to the phone — see
  [hardware.md](hardware.md).

No PC is needed after flashing: the board is the ADB host.
