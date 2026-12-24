#include "adb_connection.h"
#include "sync_protocol.h"
#include <algorithm>
#include <deque>
#include <stdexcept>
#include <string>
#include <vector>
using namespace adb;
#define check(b)                                                               \
  do {                                                                         \
    if (!(b))                                                                  \
      throw std::runtime_error("sync test assertion line " +                   \
                               std::to_string(__LINE__));                      \
  } while (0)
static Bytes frame_bytes(uint32_t id, uint32_t value, const Bytes &data = {}) {
  return encode_sync({id, value, data});
}
static Bytes str_bytes(const std::string &s) {
  return Bytes(s.begin(), s.end());
}

class MemChannel : public SyncChannel {
  std::deque<uint8_t> in;
  size_t read_cap = 7;
  bool timeout_reads = false;

public:
  Bytes out;
  std::string err;
  void feed(const Bytes &b) { in.insert(in.end(), b.begin(), b.end()); }
  void feed(const std::string &s) { feed(str_bytes(s)); }
  void set_timeout_reads(bool v) { timeout_reads = v; }
  int read(uint8_t *buf, size_t len) override {
    if (timeout_reads) {
      err = "test timeout";
      return -1;
    }
    if (in.empty())
      return 0;
    size_t n = std::min({len, in.size(), read_cap});
    for (size_t i = 0; i < n; ++i) {
      buf[i] = in.front();
      in.pop_front();
    }
    return int(n);
  }
  bool write(const uint8_t *buf, size_t len) override {
    out.insert(out.end(), buf, buf + len);
    return true;
  }
  std::string error() const override { return err; }
};

class MemSource : public SyncSource {
  Bytes data;
  size_t off = 0;

public:
  explicit MemSource(Bytes d) : data(std::move(d)) {}
  int read(uint8_t *buf, size_t len) override {
    size_t n = std::min(len, data.size() - off);
    if (n)
      std::copy(data.begin() + off, data.begin() + off + n, buf);
    off += n;
    return int(n);
  }
  uint64_t size() const override { return data.size(); }
};

class MemSink : public SyncSink {
public:
  Bytes data;
  bool committed = false;
  bool aborted = false;
  bool fail_write = false;
  bool write(const uint8_t *buf, size_t len) override {
    if (fail_write)
      return false;
    data.insert(data.end(), buf, buf + len);
    return true;
  }
  bool commit() override {
    committed = true;
    return true;
  }
  void abort() override { aborted = true; }
};

struct DecodedFrames {
  std::vector<SyncFrame> frames;
};
static DecodedFrames parse_frames(Bytes b) {
  DecodedFrames out;
  while (!b.empty()) {
    SyncFrame f;
    if (!decode_sync(b, f))
      throw std::runtime_error("truncated frame");
    out.frames.push_back(std::move(f));
  }
  return out;
}

class FakeSyncTransport : public ITransport {
  Crypto &key;
  bool connected = false;
  std::deque<uint8_t> output;
  Bytes input;
  uint32_t local = 0, remote = 99;
  Bytes pending;
  bool pull_sent = false;
  void queue(Packet p) {
    auto b = encode(p);
    output.insert(output.end(), b.begin(), b.end());
  }
  void send_stream(const Bytes &b) {
    for (size_t off = 0; off < b.size(); off += 5) {
      size_t n = std::min<size_t>(5, b.size() - off);
      queue({A_WRTE, remote, local, Bytes(b.begin() + off, b.begin() + off + n)});
    }
  }
  void feed(const Bytes &data) {
    pending.insert(pending.end(), data.begin(), data.end());
    while (pending.size() >= 8) {
      uint32_t id = get32(pending.data());
      uint32_t v = get32(pending.data() + 4);
      bool payload_id = id == SEND || id == RECV || id == DATA || id == FAIL ||
                        id == STAT;
      size_t need = 8 + (payload_id ? v : 0);
      if (pending.size() < need)
        break;
      SyncFrame f;
      if (!decode_sync(pending, f))
        break;
      if (f.id == SEND) {
        send_path = std::string(f.data.begin(), f.data.end());
      } else if (f.id == DATA) {
        pushed.insert(pushed.end(), f.data.begin(), f.data.end());
      } else if (f.id == DONE) {
        done_mtime = f.value;
        push_done = true;
        send_stream(frame_bytes(OKAY, 0));
      } else if (f.id == RECV) {
        recv_path = std::string(f.data.begin(), f.data.end());
        if (!pull_sent) {
          pull_sent = true;
          Bytes resp = frame_bytes(DATA, 0, str_bytes("hello"));
          Bytes d = frame_bytes(DONE, 0);
          resp.insert(resp.end(), d.begin(), d.end());
          send_stream(resp);
        }
      }
    }
  }
  void packet(Packet p) {
    if (p.command == A_CNXN) {
      queue({A_CNXN, VERSION, 4096, {}});
    } else if (p.command == A_OPEN) {
      check(std::string(p.data.begin(), p.data.end() - 1) == "sync:" &&
            p.data.back() == 0);
      local = p.arg0;
      queue({A_OKAY, remote, local, {}});
    } else if (p.command == A_WRTE) {
      check(p.arg0 == local && p.arg1 == remote);
      feed(p.data);
      queue({A_OKAY, remote, local, {}});
    } else if (p.command == A_CLSE) {
      check(p.arg0 == local && p.arg1 == remote);
      queue({A_CLSE, remote, local, {}});
    } else if (p.command == A_OKAY) {
      check(p.arg0 == local && p.arg1 == remote);
    } else {
      check(false);
    }
  }

public:
  Bytes pushed;
  std::string send_path, recv_path;
  bool push_done = false;
  uint32_t done_mtime = 0;
  explicit FakeSyncTransport(Crypto &k) : key(k) {}
  bool open() override {
    connected = true;
    return true;
  }
  void close() override { connected = false; }
  bool is_connected() const override { return connected; }
  int read(uint8_t *b, size_t n, int) override {
    n = std::min({n, output.size(), size_t(7)});
    for (size_t i = 0; i < n; ++i) {
      b[i] = output.front();
      output.pop_front();
    }
    return int(n);
  }
  int write(const uint8_t *b, size_t n, int) override {
    n = std::min(n, size_t(11));
    input.insert(input.end(), b, b + n);
    if (input.size() >= 24 && input.size() == 24 + get32(input.data() + 12)) {
      Packet p;
      check(decode(input, p));
      input.clear();
      packet(p);
    }
    return int(n);
  }
};

int main() {
  // Frame codec round-trips for every sync v1 frame type.
  {
    SyncFrame f;
    Bytes b = encode_sync({SEND, 0, str_bytes("/sdcard/esp32-adb/a.txt,420")});
    check(decode_sync(b, f) && b.empty());
    check(f.id == SEND && f.value == 27 &&
          std::string(f.data.begin(), f.data.end()) ==
              "/sdcard/esp32-adb/a.txt,420");
    b = encode_sync({RECV, 0, str_bytes("/sdcard/esp32-adb/a.txt")});
    check(decode_sync(b, f) && f.id == RECV && b.empty());
    Bytes payload(64 * 1024, 0x5a);
    b = encode_sync({DATA, 0, payload});
    check(decode_sync(b, f) && f.id == DATA && f.value == 65536 &&
          f.data == payload && b.empty());
    b = encode_sync({DONE, 1234, {}});
    check(decode_sync(b, f) && f.id == DONE && f.value == 1234 && b.empty());
    b = encode_sync({OKAY, 0, {}});
    check(decode_sync(b, f) && f.id == OKAY && f.value == 0 && b.empty());
    b = encode_sync({FAIL, 0, str_bytes("boom")});
    check(decode_sync(b, f) && f.id == FAIL && f.value == 4 &&
          std::string(f.data.begin(), f.data.end()) == "boom");
    b = encode_sync({STAT, 0, str_bytes("/x")});
    check(decode_sync(b, f) && f.id == STAT && b.empty());
    bool threw = false;
    try {
      encode_sync({DATA, 0, Bytes(64 * 1024 + 1)});
    } catch (const std::invalid_argument &) {
      threw = true;
    }
    check(threw);
    threw = false;
    try {
      encode_sync({DONE, 0, Bytes{1}});
    } catch (const std::invalid_argument &) {
      threw = true;
    }
    check(threw);
    // Partial decode leaves the buffer untouched.
    Bytes partial = encode_sync({DATA, 0, Bytes(10, 1)});
    partial.resize(12);
    SyncFrame unused;
    check(!decode_sync(partial, unused) && partial.size() == 12);
  }
  // STAT 16-byte response.
  {
    Bytes b(16);
    put32(b.data(), STAT);
    put32(b.data() + 4, 0100644);
    put32(b.data() + 8, 123456);
    put32(b.data() + 12, 777);
    SyncStat st;
    check(decode_sync_stat(b, st));
    check(st.exists() && st.mode == 0100644 && st.size == 123456 &&
          st.mtime == 777);
    b[0] = 'X';
    check(!decode_sync_stat(b, st));
    check(!decode_sync_stat(Bytes(15), st));
  }
  // Filename sanitizer acceptance and rejection table.
  {
    std::string out;
    const char *good[] = {"DCIM", "Download", "a-b_c.1", "photo.jpg",
                          "中文名.txt", "a b", "x"};
    for (const char *g : good)
      check(sanitize_sync_name(g, out) && out == g);
    std::string exactly(kSyncNameMax, 'a');
    check(sanitize_sync_name(exactly, out) && out.size() == kSyncNameMax);
    const char *bad[] = {"", "../x", "a/b", "a\\b", ".", "..", "a..b",
                         "trail.", "trail ", " lead", "tab\tname",
                         "nl\nname", "del\x7fname", "a:b", "a*b", "a?b",
                         "a\"b", "a<b", "a>b", "a|b"};
    for (const char *s : bad)
      check(!sanitize_sync_name(s, out) && out.empty());
    std::string nul("a\0b", 3);
    check(!sanitize_sync_name(nul, out));
    std::string too_long(kSyncNameMax + 1, 'a');
    check(!sanitize_sync_name(too_long, out));
    std::string bad_utf8 = "bad\xc3";
    check(!sanitize_sync_name(bad_utf8, out));
    std::string overlong_utf8 = "\xc0\xaf";
    check(!sanitize_sync_name(overlong_utf8, out));
  }
  // Path construction.
  {
    std::string p;
    check(build_remote_path("DCIM", p) && p == "/sdcard/esp32-adb/DCIM");
    check(build_local_path("DCIM", p) && p == "/sdcard/DCIM");
    check(!build_remote_path("../x", p) && p.empty());
    check(!build_local_path("a/b", p) && p.empty());
    check(validate_sync_path("/sdcard/esp32-adb/x"));
    check(!validate_sync_path("relative"));
    check(!validate_sync_path(""));
    check(!validate_sync_path(std::string("/bad\0x", 6)));
    check(!validate_sync_path("/" + std::string(kSyncPathMax, 'a')));
    check(validate_sync_path("/" + std::string(kSyncPathMax - 1, 'a')));
  }
  // push success, small file.
  {
    MemChannel ch;
    ch.feed(frame_bytes(OKAY, 0));
    MemSource src(Bytes{'h', 'i'});
    std::vector<std::pair<uint64_t, uint64_t>> prog;
    auto res = sync_push(ch, "/sdcard/esp32-adb/hi.txt", src, 0644, 99,
                         [&](uint64_t b, uint64_t t) { prog.push_back({b, t}); });
    check(res.ok && res.bytes == 2 && res.total == 2 && res.error.empty());
    check(prog.size() == 2 && prog.back().first == 2 && prog.back().second == 2);
    auto d = parse_frames(ch.out);
    check(d.frames.size() == 3);
    check(d.frames[0].id == SEND &&
          std::string(d.frames[0].data.begin(), d.frames[0].data.end()) ==
              "/sdcard/esp32-adb/hi.txt,33188");
    check(d.frames[1].id == DATA && d.frames[1].data == Bytes({'h', 'i'}));
    check(d.frames[2].id == DONE && d.frames[2].value == 99);
  }
  // push mode normalization: explicit S_IFREG kept, symlink/non-regular rejected,
  // and zero-byte file sends DONE without DATA.
  {
    MemChannel ch;
    ch.feed(frame_bytes(OKAY, 0));
    MemSource src(Bytes{});
    auto res = sync_push(ch, "/sdcard/esp32-adb/empty", src, kSyncModeReg | 0600, 5);
    check(res.ok && res.bytes == 0);
    auto d = parse_frames(ch.out);
    check(d.frames.size() == 2);
    check(d.frames[0].id == SEND &&
          std::string(d.frames[0].data.begin(), d.frames[0].data.end()) ==
              "/sdcard/esp32-adb/empty,33152");
    check(d.frames[1].id == DONE);

    MemChannel ch2;
    MemSource link_src(Bytes{'x'});
    auto res2 = sync_push(ch2, "/sdcard/esp32-adb/l", link_src, 0120000 | 0777, 0);
    check(!res2.ok && res2.error == "unsupported file mode" && ch2.out.empty());
  }
  // pull cancellation before RECV aborts the sink; zero-byte pull commits.
  {
    MemChannel ch;
    MemSink sink;
    auto res = sync_pull(ch, "/sdcard/esp32-adb/x", sink, 0, nullptr,
                         []() { return true; });
    check(!res.ok && res.cancelled && sink.aborted && !sink.committed);
    check(ch.out.empty());

    MemChannel ch2;
    ch2.feed(frame_bytes(DONE, 0));
    MemSink sink2;
    auto res2 = sync_pull(ch2, "/sdcard/esp32-adb/empty", sink2, 0);
    check(res2.ok && res2.bytes == 0 && sink2.committed && !sink2.aborted);
  }
  // push FAIL reason propagation.
  {
    MemChannel ch;
    ch.feed(frame_bytes(FAIL, 0, str_bytes("couldn't create file")));
    MemSource src(Bytes{'x'});
    auto res = sync_push(ch, "/sdcard/esp32-adb/x", src, 0644, 0);
    check(!res.ok && res.error.find("couldn't create file") != std::string::npos);
  }
  // push early EOF and timeout while waiting for status.
  {
    MemChannel ch;
    MemSource src(Bytes{'x'});
    auto res = sync_push(ch, "/sdcard/esp32-adb/x", src, 0644, 0);
    check(!res.ok && res.error.find("closed") != std::string::npos);
    MemChannel ch2;
    ch2.set_timeout_reads(true);
    MemSource src2(Bytes{'x'});
    auto res2 = sync_push(ch2, "/sdcard/esp32-adb/x", src2, 0644, 0);
    check(!res2.ok && res2.error == "test timeout");
  }
  // push cancellation before streaming.
  {
    MemChannel ch;
    ch.feed(frame_bytes(OKAY, 0));
    MemSource src(Bytes(100, 1));
    auto res = sync_push(ch, "/sdcard/esp32-adb/x", src, 0644, 0, nullptr,
                         []() { return true; });
    check(!res.ok && res.cancelled);
    check(ch.out.empty());
  }
  // pull success with multiple DATA frames.
  {
    MemChannel ch;
    ch.feed(frame_bytes(DATA, 0, Bytes{'a', 'b', 'c'}));
    ch.feed(frame_bytes(DATA, 0, Bytes{'d', 'e'}));
    ch.feed(frame_bytes(DONE, 0));
    MemSink sink;
    std::vector<uint64_t> prog;
    auto res = sync_pull(ch, "/sdcard/esp32-adb/f", sink, 5,
                         [&](uint64_t b, uint64_t) { prog.push_back(b); });
    check(res.ok && res.bytes == 5 && res.total == 5);
    check(sink.committed && !sink.aborted &&
          std::string(sink.data.begin(), sink.data.end()) == "abcde");
    check(prog.size() == 3 && prog.back() == 5);
    auto d = parse_frames(ch.out);
    check(d.frames.size() == 1 && d.frames[0].id == RECV &&
          std::string(d.frames[0].data.begin(), d.frames[0].data.end()) ==
              "/sdcard/esp32-adb/f");
  }
  // pull FAIL aborts sink and propagates reason.
  {
    MemChannel ch;
    ch.feed(frame_bytes(FAIL, 0, str_bytes("open failed: ENOENT")));
    MemSink sink;
    auto res = sync_pull(ch, "/sdcard/esp32-adb/f", sink);
    check(!res.ok && sink.aborted && !sink.committed);
    check(res.error.find("ENOENT") != std::string::npos);
  }
  // pull early EOF mid-DATA, EOF before DONE, and timeout.
  {
    MemChannel ch;
    Bytes b = frame_bytes(DATA, 0, Bytes(10, 7));
    b.resize(8 + 4);
    ch.feed(b);
    MemSink sink;
    auto res = sync_pull(ch, "/sdcard/esp32-adb/f", sink);
    check(!res.ok && sink.aborted && res.error.find("closed") != std::string::npos);
    MemChannel ch2;
    MemSink sink2;
    auto res2 = sync_pull(ch2, "/sdcard/esp32-adb/f", sink2);
    check(!res2.ok && sink2.aborted);
    MemChannel ch3;
    ch3.set_timeout_reads(true);
    MemSink sink3;
    auto res3 = sync_pull(ch3, "/sdcard/esp32-adb/f", sink3);
    check(!res3.ok && sink3.aborted && res3.error == "test timeout");
  }
  // pull DONE with nonzero value and sink write failure.
  {
    MemChannel ch;
    ch.feed(frame_bytes(DONE, 3));
    MemSink sink;
    auto res = sync_pull(ch, "/sdcard/esp32-adb/f", sink);
    check(!res.ok && sink.aborted);
    MemChannel ch2;
    ch2.feed(frame_bytes(DATA, 0, Bytes{'a'}));
    ch2.feed(frame_bytes(DONE, 0));
    MemSink sink2;
    sink2.fail_write = true;
    auto res2 = sync_pull(ch2, "/sdcard/esp32-adb/f", sink2);
    check(!res2.ok && sink2.aborted && !sink2.committed);
  }
  // Large file: >64KiB split into bounded chunks in both directions.
  {
    Bytes big(150000);
    for (size_t i = 0; i < big.size(); ++i)
      big[i] = uint8_t(i * 31 + 7);
    MemChannel ch;
    ch.feed(frame_bytes(OKAY, 0));
    MemSource src(big);
    auto res = sync_push(ch, "/sdcard/esp32-adb/big.bin", src, 0644, 0);
    check(res.ok && res.bytes == big.size() && res.total == big.size());
    auto d = parse_frames(ch.out);
    check(d.frames.size() >= 2 + (big.size() + kSyncChunkSize - 1) / kSyncChunkSize);
    Bytes rebuilt;
    bool saw_done = false;
    for (auto &f : d.frames) {
      if (f.id == DATA) {
        check(f.data.size() <= kSyncDataMax && f.data.size() <= kSyncChunkSize);
        rebuilt.insert(rebuilt.end(), f.data.begin(), f.data.end());
      } else if (f.id == DONE) {
        check(!saw_done && f.value == 0);
        saw_done = true;
      }
    }
    check(saw_done && rebuilt == big);

    MemChannel pull_ch;
    for (size_t off = 0; off < big.size(); off += kSyncDataMax) {
      size_t n = std::min<size_t>(kSyncDataMax, big.size() - off);
      pull_ch.feed(frame_bytes(DATA, 0, Bytes(big.begin() + off, big.begin() + off + n)));
    }
    pull_ch.feed(frame_bytes(DONE, 0));
    MemSink sink;
    auto pres = sync_pull(pull_ch, "/sdcard/esp32-adb/big.bin", sink, big.size());
    check(pres.ok && pres.bytes == big.size() && sink.committed);
    check(sink.data == big);
  }
  // STAT request/response.
  {
    MemChannel ch;
    Bytes resp(16);
    put32(resp.data(), STAT);
    put32(resp.data() + 4, 0100600);
    put32(resp.data() + 8, 4242);
    put32(resp.data() + 12, 555);
    ch.feed(resp);
    SyncStat st;
    auto res = sync_stat(ch, "/sdcard/esp32-adb/x", st);
    check(res.ok && st.exists() && st.mode == 0100600 && st.size == 4242 &&
          st.mtime == 555);
    auto d = parse_frames(ch.out);
    check(d.frames.size() == 1 && d.frames[0].id == STAT &&
          std::string(d.frames[0].data.begin(), d.frames[0].data.end()) ==
              "/sdcard/esp32-adb/x");
    // Missing file: mode 0.
    MemChannel ch2;
    Bytes missing(16, 0);
    put32(missing.data(), STAT);
    ch2.feed(missing);
    SyncStat st2;
    auto res2 = sync_stat(ch2, "/sdcard/esp32-adb/none", st2);
    check(res2.ok && !st2.exists());
    // FAIL response.
    MemChannel ch3;
    ch3.feed(frame_bytes(FAIL, 0, str_bytes("path too long")));
    SyncStat st3;
    auto res3 = sync_stat(ch3, "/sdcard/esp32-adb/none", st3);
    check(!res3.ok && res3.error.find("path too long") != std::string::npos);
  }
  // AdbSyncChannel over a fake ADB stream transport.
  {
    Crypto key;
    FakeSyncTransport t(key);
    AdbConnection c(t, key);
    c.connect();
    {
      AdbSyncChannel ch(c, 1000);
      check(ch.open());
      MemSource src(str_bytes("hello world"));
      auto res = sync_push(ch, "/sdcard/esp32-adb/x", src, 0644, 7);
      check(res.ok && res.bytes == 11);
      ch.close();
      check(!c.stream_open());
      check(t.send_path == "/sdcard/esp32-adb/x,33188");
      check(t.push_done && t.done_mtime == 7);
      check(std::string(t.pushed.begin(), t.pushed.end()) == "hello world");
    }
    {
      AdbSyncChannel ch(c, 1000);
      check(ch.open());
      MemSink sink;
      auto res = sync_pull(ch, "/sdcard/esp32-adb/x", sink, 5);
      check(res.ok && res.bytes == 5 && sink.committed);
      check(std::string(sink.data.begin(), sink.data.end()) == "hello");
      check(t.recv_path == "/sdcard/esp32-adb/x");
      ch.close();
      check(!c.stream_open());
    }
    c.disconnect();
  }
  // Configurable chunk: default 8 KiB, clamped to [1, 64 KiB] and derived from
  // the negotiated A_WRTE maxdata.
  {
    check(sync_chunk_size(0) == 8192);
    check(sync_chunk_size(1) == 1);
    check(sync_chunk_size(4096) == 4096);
    check(sync_chunk_size(65536) == 65536);
    check(sync_chunk_size(70000) == 65536);
    check(sync_chunk_size(1024 * 1024) == 65536);
    check(SyncTransferOptions::for_maxdata(0).chunk_size == 4096);
    check(SyncTransferOptions::for_maxdata(4096).chunk_size == 4096);
    check(SyncTransferOptions::for_maxdata(65536).chunk_size == 65536);
    check(SyncTransferOptions::for_maxdata(1024 * 1024).chunk_size == 65536);
  }
  // Enlarged chunk round-trips: exact 64 KiB, 64 KiB + 1, and >64 KiB files,
  // with DATA frames bounded by kSyncDataMax and the chosen chunk, plus
  // over-limit configuration clamped to 64 KiB.
  {
    auto roundtrip = [&](size_t size, const SyncTransferOptions &opts) {
      Bytes data(size);
      for (size_t i = 0; i < size; ++i)
        data[i] = uint8_t(i * 31 + 11);
      MemChannel push_ch;
      push_ch.feed(frame_bytes(OKAY, 0));
      MemSource src(data);
      auto res = sync_push(push_ch, "/sdcard/esp32-adb/f", src, 0644, 0,
                           nullptr, nullptr, opts);
      check(res.ok && res.bytes == size && res.total == size);
      auto d = parse_frames(push_ch.out);
      check(d.frames.size() >= 2);
      Bytes rebuilt;
      size_t data_frames = 0;
      for (auto &f : d.frames) {
        if (f.id == DATA) {
          ++data_frames;
          check(f.data.size() <= kSyncDataMax &&
                f.data.size() <= sync_chunk_size(opts.chunk_size));
          rebuilt.insert(rebuilt.end(), f.data.begin(), f.data.end());
        }
      }
      check(rebuilt == data);
      MemChannel pull_ch;
      size_t max_frame =
          std::min<size_t>(sync_chunk_size(opts.chunk_size), kSyncDataMax);
      for (size_t off = 0; off < size; off += max_frame) {
        size_t n = std::min(max_frame, size - off);
        pull_ch.feed(frame_bytes(
            DATA, 0, Bytes(data.begin() + off, data.begin() + off + n)));
      }
      pull_ch.feed(frame_bytes(DONE, 0));
      MemSink sink;
      auto pres = sync_pull(pull_ch, "/sdcard/esp32-adb/f", sink, size,
                            nullptr, nullptr, opts);
      check(pres.ok && pres.bytes == size && sink.committed &&
            sink.data == data);
      return data_frames;
    };
    check(roundtrip(65536, SyncTransferOptions{65536}) == 1);
    check(roundtrip(65537, SyncTransferOptions{65536}) == 2);
    check(roundtrip(150000, SyncTransferOptions{65536}) == 3);
    // Over-limit chunk is clamped to 64 KiB rather than overflowing kSyncDataMax.
    check(roundtrip(65536, SyncTransferOptions{70000}) == 1);
    check(roundtrip(65537, SyncTransferOptions{70000}) == 2);
    // Caller-owned scratch buffer (PSRAM at the ESP-IDF boundary) is used when
    // capacity covers the chunk; an undersized buffer falls back safely.
    Bytes scratch_bytes(65536, 0xcc);
    SyncTransferOptions opts = SyncTransferOptions::for_maxdata(
        65536, {scratch_bytes.data(), scratch_bytes.size()});
    check(opts.chunk_size == 65536);
    check(roundtrip(65537, opts) == 2);
    SyncTransferOptions small = SyncTransferOptions::for_maxdata(
        65536, {scratch_bytes.data(), 1024});
    check(roundtrip(65537, small) == 2);
    // Legacy 4 KiB maxdata keeps 4 KiB DATA chunks.
    check(roundtrip(9000, SyncTransferOptions::for_maxdata(4096)) == 3);
    // Prove the caller-owned scratch is actually written (not ignored), and
    // that an undersized buffer is never touched or overrun.
    {
      Bytes data(65537);
      for (size_t i = 0; i < data.size(); ++i)
        data[i] = uint8_t(i * 31 + 11);
      Bytes hot(65536, 0xcc);
      SyncTransferOptions with_scratch =
          SyncTransferOptions::for_maxdata(65536, {hot.data(), hot.size()});
      MemChannel ch;
      ch.feed(frame_bytes(OKAY, 0));
      MemSource src(data);
      auto res = sync_push(ch, "/sdcard/esp32-adb/f", src, 0644, 0, nullptr,
                           nullptr, with_scratch);
      check(res.ok && res.bytes == data.size());
      // Two reads into the same buffer: the second overwrites byte 0 only.
      check(hot[0] == data[65536] && hot[1] == data[1] &&
            hot[65535] == data[65535]);
      Bytes tiny(1024, 0xdd);
      SyncTransferOptions undersized =
          SyncTransferOptions::for_maxdata(65536, {tiny.data(), tiny.size()});
      MemChannel ch2;
      ch2.feed(frame_bytes(OKAY, 0));
      MemSource src2(data);
      auto res2 = sync_push(ch2, "/sdcard/esp32-adb/f", src2, 0644, 0, nullptr,
                            nullptr, undersized);
      check(res2.ok && res2.bytes == data.size());
      check(tiny == Bytes(1024, 0xdd));
      auto d2 = parse_frames(ch2.out);
      size_t frames = 0;
      for (auto &f : d2.frames)
        if (f.id == DATA) {
          ++frames;
          check(f.data.size() <= 65536);
        }
      check(frames == 2);
    }
  }
}
