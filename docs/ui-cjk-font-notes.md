# CJK fallback font fix (UI tofu glyphs)

## Symptom

On hardware the Chinese UI text rendered as missing-glyph boxes ("tofu"):
`ADB ▯▯` (设备), `▯置` (设置), `重新▯▯` (重新扫描), `手机▯接▯点 esp32-adb` /
`▯在▯▯出▯` (手机连接热点 / 后在这里出现), `▯新` (刷新). Latin text and a few
Chinese characters (置, 新, 在, 接, 出, 机) rendered fine.

## Root cause

The UI fonts are montserrat/unscii copies whose fallback pointed at the LVGL
built-in `lv_font_simsun_16_cjk` (enabled by `CONFIG_LV_FONT_SIMSUN_16_CJK=y`).
That built-in font only carries a small mixed CJK subset (~250 glyphs), so any
other Hanzi falls through to the missing-glyph box. The 9 spacing dashes/dots
(`· – — ‘ ’ “ ” • …`) were not in the CJK face either.

## Fix

- Generated three LVGL fonts (`lv_font_cjk_14/16/20.c` under
  `firmware/components/ui/fonts/`) with `lv_font_conv` (4 bpp, no compression,
  `--lv-include lvgl.h`) from `DroidSansFallbackFull.ttf` plus `DejaVuSans.ttf`
  for the 9 Latin punctuation glyphs. Glyph set = every non-ASCII character in
  `firmware/main` + `firmware/components/ui` (235) + GB2312 level-1 Hanzi
  (3755) + punctuation = 3783 glyphs, so device names and shell text also have
  coverage.
- `ui.cpp`: `body_font` / `small_font` / `subtitle_font` / `shell_font`
  fallbacks now point at the generated fonts of the matching pixel size.
- `sdkconfig.defaults`: dropped `CONFIG_LV_FONT_SIMSUN_16_CJK=y` (also removes
  the LVGL deprecation warning from the build).
- `tools/gen-cjk-fonts.py` reproduces the fonts (needs `lv_font_conv`).

## Verification

- `idf.py build` + `idf.py size` pass: `esp32_adb_host.bin` = `0x33b740`
  bytes (3,389,248 B; app partition 4 MiB, 19% free). Flash Data grows from
  485,468 to 1,857,564 B (the fonts); Flash Code unchanged (1,398,030 B).
- Glyph coverage check over the generated font: 3783/3783 symbols present
  (including all characters of the strings shown in the tofu screenshot).
- Hardware verification of the rendered screen still pending.
