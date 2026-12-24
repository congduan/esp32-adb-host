#!/usr/bin/env bash
# Fetch AOSP packages/modules/adb source (main branch) into reference/aosp-adb/
# for porting reference. Not committed to the repo (see .gitignore).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
DEST="$ROOT/reference/aosp-adb"
URL="https://android.googlesource.com/platform/packages/modules/adb/+archive/refs/heads/main.tar.gz"
mkdir -p "$DEST"
echo "Fetching $URL"
curl -fsSL "$URL" | tar xz -C "$DEST"
echo "Fetched into $DEST ($(find "$DEST" -type f | wc -l) files)"
