#pragma once
#include "adb_log_buffer.h"
#include <cstddef>
#include <cstdint>

// In-app log capture for the Logs UI screen.
//
// Memory budget:
//   - adb::LogBuffer: 64 * 136 B = 8704 B lines + 16 B metadata = 8720 B in
//     PSRAM (MALLOC_CAP_SPIRAM), allocated once in app_log_start() because it
//     exceeds the 4 KiB internal-RAM threshold. On PSRAM allocation failure
//     capture is disabled.
//   - Static DRAM scratch: 256 B partial-line accumulator + at most 256 B
//     stack formatting buffer in the vprintf hook. No malloc/free on the log
//     path; log lines are fixed-size copies.
//
// Lock policy:
//   - esp_log_set_vprintf() hooks may run concurrently on multiple tasks.
//   - A FreeRTOS mutex guards the partial-line accumulator and the LogBuffer.
//   - The hook formats on the stack and forwards to the original vprintf
//     (UART) OUTSIDE the mutex, then takes the mutex with zero timeout; if
//     contended, that line is dropped from the in-app buffer but never from
//     UART. No ESP_LOG* call is ever made inside the mutex (recursion guard).
//   - app_log_generation() / app_log_count() read lock-free atomics for the
//     UI's 30 ms refresh tick; app_log_get() / app_log_clear() take the mutex
//     with a short timeout.
void app_log_start();
uint64_t app_log_generation();
size_t app_log_count();
bool app_log_get(size_t index_from_oldest, adb::LogLine &out);
void app_log_clear();
