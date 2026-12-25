#!/usr/bin/env python3
"""Regenerate the LVGL CJK fallback fonts used by the UI.

The firmware renders Latin text with the built-in Montserrat / UNSCII fonts
and falls back to per-size generated CJK fonts for everything else. Glyph set:
  * every non-ASCII character appearing in firmware/main and firmware/components/ui
  * GB2312 level-1 Hanzi (3755 common characters, covers device names/shell output)
  * common full-width punctuation

Usage:
  python3 tools/gen-cjk-fonts.py --font /usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf
Requires `lv_font_conv` on PATH (`npm install -g lv_font_conv@1.5.3`).
"""
import argparse
import glob
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT_DIR = os.path.join(ROOT, "firmware", "components", "ui", "fonts")
SIZES = (14, 16, 20)
PUNCT = "，。、；：？！（）《》【】「」『』～￥"
# Spacing dashes/dots/quotes missing from the CJK face; filled from a Latin face.
PUNCT_LATIN = "·–—‘’“”•…"


def collect_symbols() -> str:
    chars = set(PUNCT) | set(PUNCT_LATIN)
    for sub in ("main", os.path.join("components", "ui")):
        for path in glob.glob(os.path.join(ROOT, "firmware", sub, "**", "*"), recursive=True):
            if not path.endswith((".c", ".cpp", ".h", ".hpp")):
                continue
            if os.sep + "fonts" + os.sep in path:
                continue
            with open(path, encoding="utf-8", errors="ignore") as fh:
                chars |= {ch for ch in fh.read() if ord(ch) > 0x7F}
    for hi in range(0xB0, 0xD8):          # GB2312 level-1 rows
        for lo in range(0xA1, 0xFF):
            try:
                chars.add(bytes([hi, lo]).decode("gb2312"))
            except UnicodeDecodeError:
                pass
    return "".join(sorted(chars))


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", default="/usr/share/fonts/truetype/droid/DroidSansFallbackFull.ttf",
                    help="source TTF/OTF/WOFF with CJK coverage")
    ap.add_argument("--latin-font", default="/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                    help="source face supplying the Latin punctuation missing from the CJK face")
    args = ap.parse_args()

    conv = shutil.which("lv_font_conv") or os.path.expanduser("~/.npm-global/bin/lv_font_conv")
    if not os.path.exists(conv):
        print("lv_font_conv not found; run: npm install -g lv_font_conv@1.5.3", file=sys.stderr)
        return 1
    if not os.path.exists(args.font):
        print(f"source font missing: {args.font}", file=sys.stderr)
        return 1

    symbols = collect_symbols()
    cjk_symbols = "".join(ch for ch in symbols if ch not in PUNCT_LATIN)
    os.makedirs(OUT_DIR, exist_ok=True)
    print(f"symbols: {len(symbols)} (cjk {len(cjk_symbols)}, latin punct {len(PUNCT_LATIN)})")
    for size in SIZES:
        out = os.path.join(OUT_DIR, f"lv_font_cjk_{size}.c")
        cmd = [conv, "--size", str(size), "--bpp", "4", "--no-compress", "--format", "lvgl",
               "--font", args.font, "--symbols", cjk_symbols,
               "--font", args.latin_font, "--symbols", PUNCT_LATIN,
               "--lv-include", "lvgl.h",
               "--lv-font-name", f"lv_font_cjk_{size}", "-o", out]
        subprocess.run(cmd, check=True)
        print(f"wrote {out} ({os.path.getsize(out)} bytes)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
