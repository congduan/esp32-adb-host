# Support

- **Questions / ideas / show-and-tell** — open a
  [GitHub Discussion](https://github.com/congduan/esp32-adb-host/discussions)
  or an issue using the templates.
- **Bug reports** — please use the *Bug report* issue template and include:
  firmware version/tag, board revision, how USB/Wi-Fi is wired, and the full
  console log (UART0, 115200 baud) or the on-screen error text.
- **Hardware reports are gold** — this project has software tests on Linux, but
  the board-level paths (CO5300 display, CST9220 touch, USB-OTG host, SoftAP +
  mDNS) can only be validated on real hardware. If you flash a release, a short
  issue saying "display up, touch works, USB enumeration OK" is genuinely useful.
- **Security issues** — see [SECURITY.md](SECURITY.md), do not open a public issue.

## Before asking

1. Read [docs/flashing.md](docs/flashing.md) — flashing requires the board to be
   put into download mode explicitly (hold **BOOT** while resetting) because the
   native USB port is used as a USB-OTG host by the firmware.
2. Read the known limitations in [ROADMAP.md](ROADMAP.md) and
   [docs/m3a-notes.md](docs/m3a-notes.md). For example: Android 11+ wireless
   debugging requires QR pairing + TLS, which is being completed in M3b.
3. Try the console on UART0 (`help`) — it exposes the same features as the UI
   and prints diagnostic logs.
