#include "adb_protocol.h"
#include "shell_protocol.h"
#include "sync_protocol.h"
#include <iostream>
#include <stdexcept>
using namespace adb;
void check(bool b) {
  if (!b)
    throw std::runtime_error("test failed");
}
int main() {
  Packet p{A_WRTE, 7, 8, {0, 1, 127, 128, 255}}, q;
  check(checksum(p.data) == 511);
  auto b = encode(p);
  check(b.size() == 29);
  check(decode(b, q) && q.data == p.data && q.arg0 == 7 && q.arg1 == 8);
  for (size_t i : {size_t(20), size_t(16), size_t(24)}) {
    auto c = b;
    c[i] ^= 1;
    check(!decode(c, q));
  }
  for (size_t n = 0; n < b.size(); ++n)
    check(!decode(Bytes(b.begin(), b.begin() + n), q));
  for (uint8_t id = 0; id < 6; ++id) {
    ShellFrame s{id, Bytes(10000, 42)}, t;
    auto wire = encode_shell(s);
    Bytes pending;
    for (auto byte : wire) {
      pending.push_back(byte);
      if (pending.size() < wire.size())
        check(!decode_shell(pending, t));
    }
    check(decode_shell(pending, t) && t.id == id && t.data == s.data &&
          pending.empty());
  }
  for (auto id : {STAT, SEND, RECV, DATA, FAIL, DONE, OKAY}) {
    SyncFrame s{id, 123, {}}, t;
    if (id != DONE && id != OKAY)
      s.data = {1, 2, 3};
    auto wire = encode_sync(s);
    check(get32(wire.data()) == id);
    check(decode_sync(wire, t) && t.id == id && t.data == s.data &&
          wire.empty());
    if (id == DONE || id == OKAY)
      check(t.value == 123);
  }
  std::cout << "packet, checksum, shell fragmentation, sync envelopes: PASS\n";
}
