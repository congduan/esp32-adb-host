#include "app_log.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_log_level.h"
#include "esp_log_timestamp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <new>

// Memory budget and lock policy: see app_log.h.
namespace {
constexpr size_t kScratchBytes = adb::kLogLineMax * 2;  // 256 B
SemaphoreHandle_t g_mutex = nullptr;
adb::LogBuffer *g_buffer = nullptr;
// Initialized to &vprintf so a concurrent hook invocation during publishing
// always has a valid sink even before g_origin.store() completes.
std::atomic<vprintf_like_t> g_origin{&vprintf};
char g_partial[kScratchBytes] = {};
size_t g_partial_len = 0;
std::atomic<uint64_t> g_generation{0};
std::atomic<size_t> g_count{0};
std::atomic<bool> g_started{false};

// Must be called with g_mutex held. Never calls ESP_LOG*, never allocates:
// strip_ansi and parse_log_header work on the caller's fixed-size scratch buf,
// and LogBuffer::push sanitizes in place into LogLine::text.
void push_line(const char *raw, size_t len) {
  char clean[kScratchBytes];
  size_t clean_len = adb::strip_ansi(raw, len, clean, sizeof(clean));
  while (clean_len > 0 &&
         (clean[clean_len - 1] == ' ' || clean[clean_len - 1] == '\r'))
    --clean_len;
  const char *start = clean;
  while (clean_len > 0 && start[0] == '\r') {
    ++start;
    --clean_len;
  }

  uint8_t level = ESP_LOG_INFO;
  uint32_t timestamp_ms = esp_log_timestamp();
  size_t consumed = adb::parse_log_header(start, clean_len, level, timestamp_ms);
  size_t text_len = clean_len - consumed;
  if (text_len == 0)
    return;  // skip blank lines and bare newline fragments
  g_buffer->push(level, timestamp_ms, start + consumed, text_len);
  g_count.store(g_buffer->count(), std::memory_order_relaxed);
  g_generation.store(g_buffer->generation(), std::memory_order_release);
}

// Re-entrant vprintf hook installed via esp_log_set_vprintf(). The original
// vprintf (normally &vprintf -> UART0) is called first, outside our mutex.
int log_vprintf_hook(const char *fmt, va_list args) {
  vprintf_like_t orig = g_origin.load(std::memory_order_acquire);
  if (!orig)
    orig = &vprintf;
  va_list copy;
  va_copy(copy, args);
  int written = orig(fmt, copy);
  va_end(copy);
  // Never touch a FreeRTOS mutex from an ISR or before the scheduler runs.
  if (xPortInIsrContext() ||
      xTaskGetSchedulerState() != taskSCHEDULER_RUNNING)
    return written;
  if (!g_buffer || !g_mutex)
    return written;

  char buf[kScratchBytes];
  int n = vsnprintf(buf, sizeof(buf), fmt, args);
  if (n < 0)
    return written;
  size_t len = std::min<size_t>(static_cast<size_t>(n), sizeof(buf) - 1);
  if (xSemaphoreTake(g_mutex, 0) != pdTRUE)
    return written;  // contended: preserve UART output, drop capture

  // Do not concatenate an unterminated fragment with the next standard log
  // header; flush the stale fragment first so its level/timestamp is not lost.
  if (g_partial_len > 0) {
    uint8_t lvl = 0;
    uint32_t ts = 0;
    // Skip any leading ANSI CSI sequences (CONFIG_LOG_COLORS) in place before
    // probing for a standard log header, matching push_line()'s handling. Done
    // with a cursor so the vprintf hook stack stays small (no scratch copy).
    size_t off = 0;
    while (off + 1 < len && buf[off] == '\x1b' && buf[off + 1] == '[') {
      size_t j = off + 2;
      while (j < len && !(buf[j] >= '@' && buf[j] <= '~'))
        ++j;
      off = (j < len) ? j + 1 : len;
    }
    if (off < len && adb::parse_log_header(buf + off, len - off, lvl, ts) > 0) {
      g_partial[g_partial_len] = '\0';
      push_line(g_partial, g_partial_len);
      g_partial_len = 0;
    }
  }
  for (size_t i = 0; i < len; ++i) {
    char c = buf[i];
    if (c == '\n') {
      g_partial[g_partial_len] = '\0';
      push_line(g_partial, g_partial_len);
      g_partial_len = 0;
    } else if (g_partial_len + 1 < sizeof(g_partial)) {
      g_partial[g_partial_len++] = c;
    } else {
      // Overlong fragment: flush a truncated line and restart with this byte.
      g_partial[g_partial_len] = '\0';
      push_line(g_partial, g_partial_len);
      g_partial_len = 0;
      if (c != '\r')
        g_partial[g_partial_len++] = c;
    }
  }
  // vsnprintf truncation dropped the trailing '\n': flush immediately instead
  // of leaving this line stranded in g_partial until the next log arrives.
  if (static_cast<size_t>(n) >= sizeof(buf) && g_partial_len > 0) {
    g_partial[g_partial_len] = '\0';
    push_line(g_partial, g_partial_len);
    g_partial_len = 0;
  }
  xSemaphoreGive(g_mutex);
  return written;
}

}  // namespace

void app_log_start() {
  if (g_started.exchange(true))
    return;
  void *mem = heap_caps_malloc(sizeof(adb::LogBuffer), MALLOC_CAP_SPIRAM);
  if (!mem) {
    ESP_LOGW("applog",
             "PSRAM allocation failed (%u B); in-app log capture disabled",
             static_cast<unsigned>(sizeof(adb::LogBuffer)));
    return;
  }
  g_buffer = new (mem) adb::LogBuffer();
  g_mutex = xSemaphoreCreateMutex();
  if (!g_mutex) {
    g_buffer->~LogBuffer();
    heap_caps_free(mem);
    g_buffer = nullptr;
    ESP_LOGW("applog", "log mutex creation failed; in-app log capture disabled");
    return;
  }
  vprintf_like_t prev = esp_log_set_vprintf(log_vprintf_hook);
  if (prev == log_vprintf_hook) {
    esp_log_set_vprintf(&vprintf);
    g_origin.store(&vprintf, std::memory_order_release);
    ESP_LOGW("applog", "vprintf hook already installed; capture not changed");
    return;
  }
  g_origin.store(prev ? prev : &vprintf, std::memory_order_release);
  ESP_LOGI("applog", "log capture active: %u lines x %u B in PSRAM",
           static_cast<unsigned>(adb::kLogCapacity),
           static_cast<unsigned>(adb::kLogLineMax));
}

uint64_t app_log_generation() {
  return g_generation.load(std::memory_order_acquire);
}

size_t app_log_count() {
  return g_count.load(std::memory_order_relaxed);
}

bool app_log_get(size_t index_from_oldest, adb::LogLine &out) {
  if (!g_buffer || !g_mutex ||
      xSemaphoreTake(g_mutex, pdMS_TO_TICKS(10)) != pdTRUE)
    return false;
  size_t count = g_buffer->count();
  bool ok = index_from_oldest < count &&
            g_buffer->at(count - 1 - index_from_oldest, out);
  xSemaphoreGive(g_mutex);
  return ok;
}

void app_log_clear() {
  if (!g_buffer || !g_mutex ||
      xSemaphoreTake(g_mutex, pdMS_TO_TICKS(10)) != pdTRUE)
    return;
  g_buffer->clear();
  g_partial_len = 0;
  g_count.store(0, std::memory_order_relaxed);
  g_generation.store(g_buffer->generation(), std::memory_order_release);
  xSemaphoreGive(g_mutex);
}
