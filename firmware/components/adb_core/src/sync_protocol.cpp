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
#include "sync_protocol.h"
#include "adb_connection.h"
#include <algorithm>
#include <stdexcept>
namespace adb {
static bool payload(uint32_t id) {
  return id == STAT || id == SEND || id == RECV || id == DATA || id == FAIL;
}
static bool valid(uint32_t id) {
  return payload(id) || id == DONE || id == OKAY;
}
Bytes encode_sync(const SyncFrame &p) {
  if (!valid(p.id) || p.data.size() > kSyncDataMax ||
      (!payload(p.id) && !p.data.empty()))
    throw std::invalid_argument("sync frame");
  Bytes b(8 + p.data.size());
  put32(b.data(), p.id);
  put32(b.data() + 4, payload(p.id) ? p.data.size() : p.value);
  std::copy(p.data.begin(), p.data.end(), b.begin() + 8);
  return b;
}
bool decode_sync(Bytes &b, SyncFrame &p) {
  if (b.size() < 8)
    return false;
  auto id = get32(b.data()), v = get32(b.data() + 4);
  if (!valid(id) || (payload(id) && v > kSyncDataMax))
    throw std::invalid_argument("sync frame");
  size_t n = payload(id) ? v : 0;
  if (b.size() < 8 + n)
    return false;
  p = {id, v, Bytes(b.begin() + 8, b.begin() + 8 + n)};
  b.erase(b.begin(), b.begin() + 8 + n);
  return true;
}
bool decode_sync_stat(const Bytes &b, SyncStat &out) {
  if (b.size() != 16 || get32(b.data()) != STAT)
    return false;
  out.mode = get32(b.data() + 4);
  out.size = get32(b.data() + 8);
  out.mtime = get32(b.data() + 12);
  return true;
}
static bool valid_utf8(const std::string &s) {
  size_t i = 0;
  while (i < s.size()) {
    unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      ++i;
      continue;
    }
    size_t n = 0;
    uint32_t cp = 0;
    if ((c & 0xe0) == 0xc0) {
      n = 1;
      cp = c & 0x1f;
    } else if ((c & 0xf0) == 0xe0) {
      n = 2;
      cp = c & 0x0f;
    } else if ((c & 0xf8) == 0xf0) {
      n = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (i + n >= s.size())
      return false;
    for (size_t k = 1; k <= n; ++k) {
      unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xc0) != 0x80)
        return false;
      cp = (cp << 6) | (cc & 0x3f);
    }
    if ((n == 1 && cp < 0x80) || (n == 2 && cp < 0x800) ||
        (n == 3 && cp < 0x10000) || cp > 0x10ffff ||
        (cp >= 0xd800 && cp <= 0xdfff))
      return false;
    i += n + 1;
  }
  return true;
}
bool sanitize_sync_name(const std::string &in, std::string &out) {
  out.clear();
  if (in.empty() || in.size() > kSyncNameMax)
    return false;
  if (in == "." || in == ".." || in.find("..") != std::string::npos)
    return false;
  if (in.front() == ' ' || in.back() == ' ' || in.back() == '.')
    return false;
  for (unsigned char c : in) {
    if (c < 0x20 || c == 0x7f)
      return false;
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' ||
        c == '"' || c == '<' || c == '>' || c == '|')
      return false;
  }
  if (!valid_utf8(in))
    return false;
  out = in;
  return true;
}
bool validate_sync_path(const std::string &path) {
  return !path.empty() && path.size() <= kSyncPathMax && path[0] == '/' &&
         path.find('\0') == std::string::npos;
}
bool build_remote_path(const std::string &name, std::string &out) {
  out.clear();
  std::string clean;
  if (!sanitize_sync_name(name, clean))
    return false;
  out = std::string(kRemoteDir) + clean;
  if (!validate_sync_path(out)) {
    out.clear();
    return false;
  }
  return true;
}
bool build_local_path(const std::string &name, std::string &out) {
  out.clear();
  std::string clean;
  if (!sanitize_sync_name(name, clean))
    return false;
  out = std::string(kLocalDir) + clean;
  if (out.size() > kSyncPathMax || out.find('\0') != std::string::npos) {
    out.clear();
    return false;
  }
  return true;
}
} // namespace adb

namespace adb {
static void request(AdbConnection &c, uint32_t id, const std::string &path) {
  if (!validate_sync_path(path))
    throw std::invalid_argument("sync path");
  c.open_stream("sync:");
  c.write_stream(encode_sync({id, 0, Bytes(path.begin(), path.end())}));
}
void begin_push(AdbConnection &c, const std::string &path, uint32_t mode) {
  request(c, SEND, path + "," + std::to_string(mode));
}
void begin_pull(AdbConnection &c, const std::string &path) {
  request(c, RECV, path);
}
} // namespace adb

namespace adb {
size_t sync_chunk_size(size_t requested) {
  if (!requested)
    return kSyncChunkSize;
  return std::min(requested, kSyncChunkMax);
}
SyncTransferOptions SyncTransferOptions::for_maxdata(uint32_t maxdata,
                                                     SyncBuffer scratch) {
  if (!maxdata)
    return {kMaxDataV1, scratch};
  return {sync_chunk_size(maxdata), scratch};
}
namespace {
// Bounded scratch storage for one transfer: prefers the caller's external
// buffer (PSRAM on ESP32-S3) and otherwise allocates at most kSyncChunkMax.
class SyncScratch {
  size_t chunk;
  std::vector<uint8_t> owned;
  uint8_t *ptr;

public:
  explicit SyncScratch(const SyncTransferOptions &options)
      : chunk(sync_chunk_size(options.chunk_size)),
        owned((options.scratch.data &&
               options.scratch.capacity >= chunk)
                  ? 0
                  : chunk),
        ptr(owned.empty() ? options.scratch.data : owned.data()) {}
  uint8_t *data() const { return ptr; }
  size_t size() const { return chunk; }
};
struct OpState {
  bool cancelled = false;
  std::string error;
};

bool check_cancel(const SyncCancel &cancel, OpState &st) {
  if (cancel && cancel()) {
    st.cancelled = true;
    st.error = "cancelled";
    return true;
  }
  return false;
}

bool read_exact(SyncChannel &ch, uint8_t *buf, size_t n, OpState &st,
                const SyncCancel &cancel) {
  size_t off = 0;
  while (off < n) {
    if (check_cancel(cancel, st))
      return false;
    int r = ch.read(buf + off, n - off);
    if (r > 0) {
      if (size_t(r) > n - off)
        r = int(n - off);
      off += size_t(r);
      continue;
    }
    if (r == 0) {
      st.error = "stream closed";
      return false;
    }
    std::string e = ch.error();
    st.error = e.empty() ? "IO timeout/error" : e;
    return false;
  }
  return true;
}

bool write_all(SyncChannel &ch, const uint8_t *buf, size_t n, OpState &st,
               const SyncCancel &cancel) {
  if (check_cancel(cancel, st))
    return false;
  if (n && !ch.write(buf, n)) {
    std::string e = ch.error();
    st.error = e.empty() ? "write failed" : e;
    return false;
  }
  return true;
}

bool write_frame_header(SyncChannel &ch, uint32_t id, uint32_t value,
                        OpState &st, const SyncCancel &cancel) {
  uint8_t h[8];
  put32(h, id);
  put32(h + 4, value);
  return write_all(ch, h, sizeof(h), st, cancel);
}

bool write_request(SyncChannel &ch, uint32_t id, const std::string &payload,
                   OpState &st, const SyncCancel &cancel) {
  if (!write_frame_header(ch, id, uint32_t(payload.size()), st, cancel))
    return false;
  return write_all(ch, reinterpret_cast<const uint8_t *>(payload.data()),
                   payload.size(), st, cancel);
}

// Reads an 8-byte status response (OKAY or FAIL) into ok/error.
bool read_status(SyncChannel &ch, OpState &st, const SyncCancel &cancel) {
  uint8_t h[8];
  if (!read_exact(ch, h, sizeof(h), st, cancel))
    return false;
  uint32_t id = get32(h), value = get32(h + 4);
  if (id == OKAY) {
    if (value != 0) {
      st.error = "invalid OKAY response";
      return false;
    }
    return true;
  }
  if (id != FAIL) {
    st.error = "unexpected sync response";
    return false;
  }
  if (value > kSyncDataMax) {
    st.error = "FAIL reason too long";
    return false;
  }
  std::string reason;
  reason.reserve(std::min<uint32_t>(value, 256));
  size_t left = value;
  std::vector<uint8_t> buf(std::min<size_t>(kSyncChunkSize, 512));
  while (left) {
    size_t n = std::min<size_t>(buf.size(), left);
    if (!read_exact(ch, buf.data(), n, st, cancel))
      return false;
    if (reason.size() < 512)
      reason.append(reinterpret_cast<const char *>(buf.data()),
                    std::min<size_t>(n, 512 - reason.size()));
    left -= n;
  }
  st.error = reason.empty() ? std::string("remote failure") : reason;
  return false;
}

bool read_fail_payload(SyncChannel &ch, uint32_t len, OpState &st,
                       const SyncCancel &cancel) {
  if (len > kSyncDataMax) {
    st.error = "FAIL reason too long";
    return false;
  }
  std::string reason;
  size_t left = len;
  std::vector<uint8_t> buf(std::min<size_t>(kSyncChunkSize, 512));
  while (left) {
    size_t n = std::min<size_t>(buf.size(), left);
    if (!read_exact(ch, buf.data(), n, st, cancel))
      return false;
    if (reason.size() < 512)
      reason.append(reinterpret_cast<const char *>(buf.data()),
                    std::min<size_t>(n, 512 - reason.size()));
    left -= n;
  }
  st.error = reason.empty() ? std::string("remote failure") : reason;
  return false;
}
} // namespace

SyncResult sync_stat(SyncChannel &ch, const std::string &remote_path,
                     SyncStat &out, const SyncCancel &cancel) {
  SyncResult res;
  out = SyncStat{};
  if (!validate_sync_path(remote_path)) {
    res.error = "invalid sync path";
    return res;
  }
  OpState st;
  if (!write_request(ch, STAT, remote_path, st, cancel)) {
    res.error = st.error;
    res.cancelled = st.cancelled;
    return res;
  }
  uint8_t h[8];
  if (!read_exact(ch, h, sizeof(h), st, cancel)) {
    res.error = st.error;
    res.cancelled = st.cancelled;
    return res;
  }
  uint32_t id = get32(h), value = get32(h + 4);
  if (id == FAIL) {
    read_fail_payload(ch, value, st, cancel);
    res.error = st.error;
    return res;
  }
  if (id != STAT) {
    res.error = "unexpected sync response";
    return res;
  }
  uint8_t rest[8];
  if (!read_exact(ch, rest, sizeof(rest), st, cancel)) {
    res.error = st.error;
    res.cancelled = st.cancelled;
    return res;
  }
  out.mode = value;
  out.size = get32(rest);
  out.mtime = get32(rest + 4);
  res.ok = true;
  return res;
}

SyncResult sync_push(SyncChannel &ch, const std::string &remote_path,
                     SyncSource &src, uint32_t mode, uint32_t mtime,
                     const SyncProgress &progress, const SyncCancel &cancel,
                     const SyncTransferOptions &options) {
  SyncResult res;
  if (!validate_sync_path(remote_path)) {
    res.error = "invalid sync path";
    return res;
  }
  uint32_t file_type = mode & 0170000;
  if (file_type == 0) {
    mode = kSyncModeReg | (mode & 07777);
  } else if (file_type != kSyncModeReg) {
    res.error = "unsupported file mode";
    return res;
  }
  std::string spec = remote_path + "," + std::to_string(mode);
  if (spec.size() > kSyncPathMax) {
    res.error = "sync path too long";
    return res;
  }
  OpState st;
  if (!write_request(ch, SEND, spec, st, cancel)) {
    res.error = st.error;
    res.cancelled = st.cancelled;
    return res;
  }
  res.total = src.size();
  if (res.total && progress)
    progress(0, res.total);
  SyncScratch buf(options);
  for (;;) {
    if (check_cancel(cancel, st)) {
      res.error = st.error;
      res.cancelled = true;
      return res;
    }
    int n = src.read(buf.data(), buf.size());
    if (n < 0) {
      res.error = "local read failed";
      return res;
    }
    if (size_t(n) > buf.size()) {
      res.error = "local read failed";
      return res;
    }
    if (n == 0)
      break;
    if (!write_frame_header(ch, DATA, uint32_t(n), st, cancel)) {
      res.error = st.error;
      res.cancelled = st.cancelled;
      return res;
    }
    if (!write_all(ch, buf.data(), size_t(n), st, cancel)) {
      res.error = st.error;
      res.cancelled = st.cancelled;
      return res;
    }
    res.bytes += uint64_t(n);
    if (progress)
      progress(res.bytes, res.total);
  }
  if (!write_frame_header(ch, DONE, mtime, st, cancel)) {
    res.error = st.error;
    res.cancelled = st.cancelled;
    return res;
  }
  if (!read_status(ch, st, cancel)) {
    res.error = st.error;
    res.cancelled = st.cancelled;
    return res;
  }
  res.ok = true;
  return res;
}

SyncResult sync_pull(SyncChannel &ch, const std::string &remote_path,
                     SyncSink &sink, uint64_t expected_total,
                     const SyncProgress &progress, const SyncCancel &cancel,
                     const SyncTransferOptions &options) {
  SyncResult res;
  res.total = expected_total;
  if (!validate_sync_path(remote_path)) {
    res.error = "invalid sync path";
    sink.abort();
    return res;
  }
  OpState st;
  if (!write_request(ch, RECV, remote_path, st, cancel)) {
    res.error = st.error;
    res.cancelled = st.cancelled;
    sink.abort();
    return res;
  }
  if (res.total && progress)
    progress(0, res.total);
  SyncScratch buf(options);
  bool done = false;
  while (!done) {
    uint8_t h[8];
    if (!read_exact(ch, h, sizeof(h), st, cancel)) {
      sink.abort();
      res.error = st.error;
      res.cancelled = st.cancelled;
      return res;
    }
    uint32_t id = get32(h), value = get32(h + 4);
    if (id == DATA) {
      if (value > kSyncDataMax) {
        sink.abort();
        res.error = "DATA frame too large";
        return res;
      }
      uint32_t left = value;
      while (left) {
        size_t n = std::min<size_t>(buf.size(), left);
        if (!read_exact(ch, buf.data(), n, st, cancel)) {
          sink.abort();
          res.error = st.error;
          res.cancelled = st.cancelled;
          return res;
        }
        if (n && !sink.write(buf.data(), n)) {
          sink.abort();
          res.error = "local write failed";
          return res;
        }
        left -= uint32_t(n);
        res.bytes += uint64_t(n);
        if (progress)
          progress(res.bytes, res.total);
      }
    } else if (id == DONE) {
      if (value != 0) {
        sink.abort();
        res.error = "remote transfer error " + std::to_string(value);
        return res;
      }
      done = true;
    } else if (id == FAIL) {
      read_fail_payload(ch, value, st, cancel);
      sink.abort();
      res.error = st.error;
      res.cancelled = st.cancelled;
      return res;
    } else {
      sink.abort();
      res.error = "unexpected sync frame";
      return res;
    }
  }
  if (!sink.commit()) {
    res.error = "local commit failed";
    return res;
  }
  res.ok = true;
  return res;
}

bool AdbSyncChannel::open() {
  if (opened)
    return true;
  try {
    conn.open_stream("sync:", timeout_ms);
    opened = true;
    err.clear();
    return true;
  } catch (const std::exception &e) {
    err = e.what();
    return false;
  }
}
void AdbSyncChannel::close() {
  if (!opened)
    return;
  opened = false;
  pending.clear();
  pending_off = 0;
  try {
    if (conn.stream_open())
      conn.close_stream(timeout_ms);
  } catch (const std::exception &e) {
    if (err.empty())
      err = e.what();
  }
}
int AdbSyncChannel::read(uint8_t *buf, size_t len) {
  if (len == 0)
    return 0;
  if (!opened) {
    err = "sync stream closed";
    return -1;
  }
  if (pending_off < pending.size()) {
    size_t n = std::min(len, pending.size() - pending_off);
    std::copy(pending.begin() + pending_off,
              pending.begin() + pending_off + n, buf);
    pending_off += n;
    if (pending_off == pending.size()) {
      pending.clear();
      pending_off = 0;
    }
    return int(n);
  }
  try {
    Bytes b = conn.read_stream(timeout_ms);
    if (b.empty())
      return 0;
    if (b.size() <= len) {
      std::copy(b.begin(), b.end(), buf);
      return int(b.size());
    }
    std::copy(b.begin(), b.begin() + len, buf);
    pending = std::move(b);
    pending_off = len;
    return int(len);
  } catch (const std::exception &e) {
    err = e.what();
    return -1;
  }
}
bool AdbSyncChannel::write(const uint8_t *buf, size_t len) {
  if (!opened) {
    err = "sync stream closed";
    return false;
  }
  try {
    conn.write_stream(Bytes(buf, buf + len), timeout_ms);
    return true;
  } catch (const std::exception &e) {
    err = e.what();
    return false;
  }
}
} // namespace adb
