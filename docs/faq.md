# FAQ

### Does this need a PC or a phone-side app?

No. The ESP32-S3 is the ADB host: it connects to the phone over USB-OTG or
Wi-Fi, authenticates with its own RSA key, and runs shell commands. All
interaction is on the round touch screen (or the UART console).

### How do I flash it? I don't see a USB serial port.

The firmware uses the native USB peripheral as a USB-OTG host, so no serial port
is exposed while the app runs. Hold **BOOT** while resetting to enter the ROM
download mode. Details: [flashing.md](flashing.md).

### Why doesn't Android 11+ wireless debugging connect yet?

Android 11+ wireless debugging requires pairing (SPAKE2 + TLS 1.3) and a
TLS-wrapped ADB connection. `adb_core` already contains the SPAKE2 + pairing
protocol and the QR code pairing UI; the TLS transport integration is M3b
(track in [ROADMAP](../ROADMAP.md)). For now, plain TCP works for devices with
`adb tcpip 5555` enabled.

### Why does USB-OTG need external 5 V?

A USB device (the phone) only enters device mode when it sees VBUS. The
Waveshare board cannot source 5 V to the phone, so VBUS must come from an
external supply / powered OTG adapter. Wiring is in [hardware.md](hardware.md).

### Where is the ADB key stored? Can I reset it?

The RSA-2048 key is generated on first boot and stored in NVS. Use the console
command `key regen` (or clear NVS) to generate a new one; the phone will ask to
authorize the new key again. Fingerprint is shown on the device screen.

### Can I use a different board?

The board layer is isolated in `firmware/components/board/`; provide display,
touch and pin definitions for your board. USB-OTG host requires the native USB
pins (GPIO19/20 on ESP32-S3) and external VBUS.

### Is it legal / allowed by Android?

ADB is a documented developer debugging interface. The device acts as a normal
ADB host with the standard "Allow USB debugging" prompt (USB) or the official
wireless debugging pairing flow. Use it on devices you own or are authorized to
debug.
