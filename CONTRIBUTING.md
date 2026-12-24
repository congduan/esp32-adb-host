# Contributing to ESP32 ADB Host

Thanks for your interest! This project is an ESP32-S3 ADB host written in C++17
(ESP-IDF 5.5) with an LVGL touch UI. Contributions of all sizes are welcome:
bug reports, hardware test reports, documentation fixes and code.

## Ground rules

- **Be respectful** — see [CODE_OF_CONDUCT.md](CODE_OF_CONDUCT.md).
- **Open an issue first** for anything larger than a small fix, so design can be
  discussed before you spend time on it.
- **One logical change per pull request.** Keep unrelated refactors out.
- **All tests must pass** (`host_tests` + `idf.py build`) before a PR is ready.

## Development setup

### 1. Host unit tests (no hardware needed)

Dependencies: `cmake`, a C++17 compiler, `pkg-config`, `libmbedtls-dev`.

```bash
cmake -S host_tests -B host_tests/build -DCMAKE_BUILD_TYPE=Release
cmake --build host_tests/build -j
ctest --test-dir host_tests/build --output-on-failure
```

`adb_core` is deliberately free of ESP-IDF headers, so the whole protocol stack
(framing, RSA auth, shell v2, sync, SPAKE2 pairing, pairing protocol) can be
tested on Linux.

### 2. Firmware build (ESP32-S3, ESP-IDF v5.5.5)

```bash
. $IDF_PATH/export.sh
cd firmware
idf.py set-target esp32s3     # first time only
idf.py build
idf.py size
```

The build downloads managed components (LVGL 9, espressif/mdns) on first run.
On low-memory machines, build with 2 parallel jobs (`tools/make-j2` provides a
`make` wrapper for this).

## Coding guidelines

- **C++17**, 2-space indent, follow `.clang-format` (`clang-format -i <file>`).
- **`adb_core` must stay portable**: no ESP-IDF/FreeRTOS headers. Platform code
  lives in `firmware/main/` or transport components.
- **Protocol behaviour follows AOSP `packages/modules/adb`** — when in doubt, read
  the upstream source (`tools/fetch-aosp-ref.sh` fetches it into `reference/`) and
  cite the file/line in the PR description.
- **Licence headers**: files ported from AOSP/BoringSSL keep their original
  Apache-2.0 header and a `Port of ...` note; other vendored code keeps its
  upstream licence. New files are Apache-2.0.
- **No secrets in the repo**: RSA keys are generated on-device and stored in NVS.
  Never commit private keys, tokens or personal device identifiers.
- **No fake success**: never claim hardware verification you did not perform.
  List unverified items explicitly in the PR description.

## Submitting

1. Fork the repo and create a topic branch.
2. Make your change with tests where it makes sense (host-testable logic belongs
   in `adb_core` + `host_tests/`).
3. Run the verification commands above and paste the actual output summary in
   the PR.
4. Fill in the PR template — especially the **Hardware tested** section.
5. Sign off your commits (`git commit -s`).

## Reporting security issues

Please do not open public issues for security problems — see [SECURITY.md](SECURITY.md).
