## What / why

<!-- What does this change and why? Link the issue if there is one. -->

## How it was verified

<!-- Paste the actual output summary, not just "tests pass". -->

- [ ] `host_tests` (`cmake -S host_tests -B host_tests/build && cmake --build host_tests/build -j && ctest --test-dir host_tests/build --output-on-failure`)
- [ ] `idf.py build` (and `idf.py size` if firmware changed)
- [ ] Hardware tested: <!-- board, phone/Android version, transport, what was observed; write "not tested on hardware" otherwise -->

## Notes

<!-- Compatibility, protocol notes, AOSP references (file:line), follow-ups. -->
