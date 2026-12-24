// Ported from packages/modules/adb/file_sync_protocol.h (AOSP, Apache-2.0).
/*
 * Copyright (C) 2007 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */
#pragma once
#include "adb_protocol.h"
#include <functional>
#include <string>
#include <vector>
namespace adb {
constexpr uint32_t STAT = 0x54415453, SEND = 0x444e4553, RECV = 0x56434552,
                   DATA = 0x41544144, DONE = 0x454e4f44, OKAY = 0x59414b4f,
                   FAIL = 0x4c494146;
// AOSP SYNC_DATA_MAX, path length limit and our streaming chunk size.
constexpr uint32_t kSyncDataMax = 64 * 1024;
constexpr uint32_t kSyncPathMax = 1024;
// Default chunk kept for compatibility; upper layers may raise it up to
// kSyncChunkMax (= kSyncDataMax) once the connection negotiated a larger
// maxdata. A chunk must never exceed the negotiated A_WRTE maxdata.
constexpr size_t kSyncChunkSize = 8192;
constexpr size_t kSyncChunkMax = kSyncDataMax;
constexpr size_t kSyncNameMax = 96;
// POSIX S_IFREG file-type bits; sync SEND expects (type << 12) | perms.
constexpr uint32_t kSyncModeReg = 0100000;
// Remote directory on the phone and mount prefix for the local TF card.
constexpr const char *kRemoteDir = "/sdcard/esp32-adb/";
constexpr const char *kLocalDir = "/sdcard/";

// Request/data/status envelope. STAT replies have their own 16-byte layout.
struct SyncFrame {
  uint32_t id;
  uint32_t value;
  Bytes data;
};
Bytes encode_sync(const SyncFrame &);
bool decode_sync(Bytes &, SyncFrame &);

struct SyncStat {
  uint32_t mode = 0;
  uint32_t size = 0;
  uint32_t mtime = 0;
  bool exists() const { return mode != 0; }
};
// Parses the 16-byte STAT response: [id][mode][size][mtime].
bool decode_sync_stat(const Bytes &, SyncStat &);

// Local filename validation: single path component, no separators, no NUL
// or control characters, no "..", no trailing dot/space, valid UTF-8, and at
// most kSyncNameMax bytes.
bool sanitize_sync_name(const std::string &in, std::string &out);
// Remote sync path: non-empty, starts with '/', no NUL, <= kSyncPathMax.
bool validate_sync_path(const std::string &path);
bool build_remote_path(const std::string &name, std::string &out);
bool build_local_path(const std::string &name, std::string &out);

// Byte channel used by the sync state machines. read() returns >0 bytes read,
// 0 on EOF/stream close, -1 on timeout/IO error. write() writes all bytes.
class SyncChannel {
public:
  virtual ~SyncChannel() = default;
  virtual int read(uint8_t *buf, size_t len) = 0;
  virtual bool write(const uint8_t *buf, size_t len) = 0;
  virtual std::string error() const { return {}; }
};

struct SyncSource {
  virtual ~SyncSource() = default;
  virtual int read(uint8_t *buf, size_t len) = 0; // >0, 0 EOF, <0 error
  virtual uint64_t size() const { return 0; }
};

struct SyncSink {
  virtual ~SyncSink() = default;
  virtual bool write(const uint8_t *buf, size_t len) = 0;
  virtual bool commit() { return true; }
  virtual void abort() {}
};

using SyncProgress = std::function<void(uint64_t bytes, uint64_t total)>;
using SyncCancel = std::function<bool()>;

// Caller-owned scratch buffer (e.g. PSRAM allocated at the ESP-IDF boundary).
// If capacity >= the chosen chunk, sync_push/sync_pull use it without heap
// allocation; otherwise they fall back to a bounded std::vector (on ESP-IDF,
// CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=4096 sends >4 KiB vectors to PSRAM).
struct SyncBuffer {
  uint8_t *data = nullptr;
  size_t capacity = 0;
};
// Clamps a requested chunk to [1, kSyncChunkMax]; 0 selects kSyncChunkSize.
size_t sync_chunk_size(size_t requested = 0);
// Chunk size and optional external buffer for one transfer. Chunks above
// kSyncChunkMax are clamped to 64 KiB; never pass a chunk larger than the
// negotiated A_WRTE maxdata (use for_maxdata() to derive it).
struct SyncTransferOptions {
  size_t chunk_size = kSyncChunkSize;
  SyncBuffer scratch;
  static SyncTransferOptions for_maxdata(uint32_t maxdata,
                                         SyncBuffer scratch = {});
};

struct SyncResult {
  bool ok = false;
  bool cancelled = false;
  uint64_t bytes = 0;
  uint64_t total = 0;
  std::string error;
};

SyncResult sync_push(SyncChannel &ch, const std::string &remote_path,
                     SyncSource &src, uint32_t mode, uint32_t mtime,
                     const SyncProgress &progress = nullptr,
                     const SyncCancel &cancel = nullptr,
                     const SyncTransferOptions &options = {});
SyncResult sync_pull(SyncChannel &ch, const std::string &remote_path,
                     SyncSink &sink, uint64_t expected_total = 0,
                     const SyncProgress &progress = nullptr,
                     const SyncCancel &cancel = nullptr,
                     const SyncTransferOptions &options = {});
SyncResult sync_stat(SyncChannel &ch, const std::string &remote_path,
                     SyncStat &out, const SyncCancel &cancel = nullptr);

class AdbConnection;
// SyncChannel backed by an AdbConnection "sync:" stream.
class AdbSyncChannel : public SyncChannel {
  AdbConnection &conn;
  int timeout_ms;
  Bytes pending;
  size_t pending_off = 0;
  std::string err;
  bool opened = false;

public:
  explicit AdbSyncChannel(AdbConnection &c, int timeout_ms = 5000)
      : conn(c), timeout_ms(timeout_ms) {}
  ~AdbSyncChannel() override { close(); }
  bool open();
  void close();
  int read(uint8_t *buf, size_t len) override;
  bool write(const uint8_t *buf, size_t len) override;
  std::string error() const override { return err; }
};

// M1 service request builders kept for compatibility.
void begin_push(AdbConnection &, const std::string &path, uint32_t mode = 0644);
void begin_pull(AdbConnection &, const std::string &path);
} // namespace adb
