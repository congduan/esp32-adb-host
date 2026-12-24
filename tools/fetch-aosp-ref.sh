#!/usr/bin/env bash
# Fetch upstream reference sources used for porting into reference/ (gitignored):
#   - reference/aosp-adb/    AOSP packages/modules/adb source (Apache-2.0)
#   - reference/boringssl/   BoringSSL SPAKE2 (spake25519.cc, curve25519.h) (Apache-2.0)
#   - reference/tweetnacl/   TweetNaCl C reference (public domain)
#   - reference/qrcodegen/   Nayuki QR Code generator for C (MIT)
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
REF="$ROOT/reference"
mkdir -p "$REF/aosp-adb" "$REF/boringssl" "$REF/tweetnacl" "$REF/qrcodegen"

echo "Fetching AOSP adb source..."
curl -fsSL "https://android.googlesource.com/platform/packages/modules/adb/+archive/refs/heads/main.tar.gz" | tar xz -C "$REF/aosp-adb"

echo "Fetching BoringSSL SPAKE2..."
curl -fsSL -o "$REF/boringssl/spake25519.cc" "https://raw.githubusercontent.com/google/boringssl/main/crypto/curve25519/spake25519.cc"
curl -fsSL -o "$REF/boringssl/curve25519.h" "https://raw.githubusercontent.com/google/boringssl/main/include/openssl/curve25519.h"

echo "Fetching TweetNaCl reference..."
curl -fsSL -o "$REF/tweetnacl/tweetnacl.c" "https://raw.githubusercontent.com/metarutaiga/TweetNaCl/master/tweetnacl.c"

echo "Fetching qrcodegen (Nayuki)..."
curl -fsSL -o "$REF/qrcodegen/qrcodegen.c" "https://raw.githubusercontent.com/nayuki/QR-Code-generator/master/c/qrcodegen.c"
curl -fsSL -o "$REF/qrcodegen/qrcodegen.h" "https://raw.githubusercontent.com/nayuki/QR-Code-generator/master/c/qrcodegen.h"

echo "Done: $(find "$REF" -type f | wc -l) files under $REF"
