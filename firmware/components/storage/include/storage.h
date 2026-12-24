#pragma once
#include <cstdint>
#include <string>
#include <vector>

enum class StorageState {
  NotStarted,
  Mounting,
  Mounted,
  Error,
};

struct StorageFile {
  std::string name;
  uint32_t size = 0;
};

// Starts TF card detection/mount on a background task. Never blocks the caller
// and never aborts when no card is present.
void storage_start();
bool storage_mounted();
StorageState storage_state();
const char *storage_status_text();
const char *storage_error();
// Lists regular files in one directory level, capped at max_entries.
std::vector<StorageFile> storage_list(const char *dir = "/sdcard",
                                      int max_entries = 64);
uint64_t storage_free_bytes();
