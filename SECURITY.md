# Security Policy

## Supported versions

| Version | Supported |
| ------- | --------- |
| `main` (development) | :white_check_mark: |
| latest `v0.x` release | :white_check_mark: |

## Reporting a vulnerability

Please **do not** open a public issue for security problems.

Use GitHub's private vulnerability reporting:
**Security → Report a vulnerability** on
[github.com/congduan/esp32-adb-host](https://github.com/congduan/esp32-adb-host/security/advisories/new).

Include, if possible:

- A description of the issue and its impact (e.g. ADB authentication bypass,
  key leakage, command execution exposure).
- Steps to reproduce, affected firmware version / commit.
- Any suggested mitigation.

You can expect an acknowledgement within a few days. Please give the
maintainer a reasonable window to ship a fix before public disclosure.

## Scope notes

- The device generates its own RSA-2048 ADB key on first boot and stores it in
  NVS. It is never logged or transmitted. Report any path that leaks it.
- The SoftAP default password (`12345678`) is a **development default** for the
  `esp32-adb` network; the firmware is intended for personal/bench use. Do not
  expose it to untrusted networks. Changing the AP credentials is on the roadmap.
- `settings put secure` style shell commands are run only when an operator
  triggers them from the device UI or console; the device does not run arbitrary
  remote commands without an authenticated ADB session.
