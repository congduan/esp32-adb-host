// Ed25519 group operations used by the SPAKE2 implementation.
//
// Derived from TweetNaCl (public domain).
// TweetNaCl is in the public domain: https://tweetnacl.cr.yp.to/
//
// The group arithmetic (field representation, point addition, compression and
// scalar reduction) is a direct port of the corresponding functions in
// TweetNaCl's tweetnacl.c.
#pragma once
#include <cstddef>
#include <cstdint>

namespace adb {
namespace ed25519 {

// Extended twisted-Edwards coordinates (X, Y, Z, T), 16 little-endian limbs
// of 16 bits stored in signed 64-bit words.
struct Point {
  int64_t c[4][16];
};

// Reduces a 512-bit little-endian scalar modulo L (the prime order of the
// Ed25519 base point), writing the 32-byte result into s[0..31] and zeroing
// s[32..63]. Equivalent to BoringSSL's x25519_sc_reduce().
void scalar_reduce(uint8_t s[64]);

// Decodes a 32-byte compressed point. Returns false if the point is not on
// the curve.
bool point_unpack(Point &out, const uint8_t in[32]);

// Encodes a point into the 32-byte compressed format.
void point_pack(uint8_t out[32], const Point &p);

// out = a + b
void point_add(Point &out, const Point &a, const Point &b);

// out = -a
void point_neg(Point &out, const Point &a);

// out = scalar * B (base point), scalar is 32 little-endian bytes.
void scalarmult_base(Point &out, const uint8_t scalar[32]);

// out = scalar * base, scalar is 32 little-endian bytes.
void scalarmult(Point &out, const Point &base, const uint8_t scalar[32]);

} // namespace ed25519
} // namespace adb
