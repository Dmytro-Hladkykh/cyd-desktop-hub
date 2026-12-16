#!/usr/bin/env python3
"""Convert LVGL 8 font and image assets under src/ into LVGL 9.2 assets under firmware/main/."""

import argparse
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent
SRC_FONTS = ROOT / "src" / "fonts"
DST_FONTS = ROOT / "firmware" / "main" / "fonts"


def convert_font(text: str) -> str:
    # Remove LVGL 8 glyph cache declaration and field assignment.
    text = re.sub(
        r"^[ \t]*static\s+lv_font_fmt_txt_glyph_cache_t\s+cache;\r?\n",
        "",
        text,
        flags=re.MULTILINE,
    )
    text = re.sub(
        r"^[ \t]*#if\s+LV_VERSION_CHECK\(8,\s*0,\s*0\)\r?\n[ \t]*\.cache\s*=\s*&cache,?\r?\n[ \t]*#endif\r?\n",
        "",
        text,
        flags=re.MULTILINE,
    )
    text = re.sub(
        r"^[ \t]*\.cache\s*=\s*&cache,?\r?\n",
        "",
        text,
        flags=re.MULTILINE,
    )
    return text


def render_rank_icons_h() -> str:
    return """#pragma once

#include <lvgl.h>

static const int ICON_BIG = 44;
static const int ICON_SMALL = 18;

// Built-in minimalist VALORANT rank icons stored in .rodata (0 bytes RAM).
// Supports tiers 3..27 (Iron 1 .. Radiant) in 44x44 and 18x18 (RGB565A8 planar).
const lv_image_dsc_t *builtinRankIcon(int tier, int size);
"""


def convert_rank_icons_cpp(src_text: str) -> str:
    # Match each static const uint8_t RANK{sz}_{tier}_DATA[{len}] PROGMEM = { ... };
    arr_re = re.compile(
        r"static\s+const\s+uint8_t\s+(RANK(44|18)_(\d+)_DATA)\[(\d+)\]\s+PROGMEM\s*=\s*\{(.*?)\};",
        re.DOTALL,
    )
    out = [
        '#include "rank_icons.h"',
        "",
        "// Auto-converted VALORANT rank icons (LV_COLOR_FORMAT_RGB565A8: planar LE RGB565 + 8-bit Alpha).",
        "",
    ]

    matches = list(arr_re.finditer(src_text))
    if len(matches) != 50:
        raise ValueError(f"Expected 50 rank icon arrays, found {len(matches)}")

    for m in matches:
        name, sz_str, _tier, decl_len_str, body = m.groups()
        sz = int(sz_str)
        decl_len = int(decl_len_str)
        raw = [int(h, 16) for h in re.findall(r"0x[0-9a-fA-F]{2}", body)]
        px_count = sz * sz
        if len(raw) != decl_len or decl_len != px_count * 3:
            raise ValueError(f"{name}: expected {px_count * 3} bytes, got {len(raw)}")

        color_plane = []
        alpha_plane = []
        for i in range(0, len(raw), 3):
            hi, lo, a = raw[i], raw[i + 1], raw[i + 2]
            # LVGL 8 array used LV_COLOR_16_SWAP=1 ([hi, lo, a]); LVGL 9 RGB565A8 wants LE [lo, hi] plane then [a] plane.
            color_plane.append(lo)
            color_plane.append(hi)
            alpha_plane.append(a)

        planar = color_plane + alpha_plane
        out.append(f"static const uint8_t {name}[{len(planar)}] = {{")
        for i in range(0, len(planar), 18):
            chunk = ", ".join(f"0x{b:02x}" for b in planar[i : i + 18])
            out.append(f"    {chunk},")
        out.append("};")
        out.append("")

    for sz in (44, 18):
        out.append(f"static const lv_image_dsc_t RANK{sz}_DSC[25] = {{")
        stride = sz * 2
        byte_len = sz * sz * 3
        for tier in range(3, 28):
            out.append(
                f"    {{.header = {{.magic = LV_IMAGE_HEADER_MAGIC, .cf = LV_COLOR_FORMAT_RGB565A8, "
                f".flags = 0, .w = {sz}, .h = {sz}, .stride = {stride}, .reserved_2 = 0}}, "
                f".data_size = {byte_len}, .data = RANK{sz}_{tier}_DATA, .reserved = nullptr}},"
            )
        out.append("};")
        out.append("")

    out.extend([
        "const lv_image_dsc_t *builtinRankIcon(int tier, int size) {",
        "    if (tier < 3 || tier > 27) return nullptr;",
        "    int idx = tier - 3;",
        "    if (size == ICON_BIG) return &RANK44_DSC[idx];",
        "    if (size == ICON_SMALL) return &RANK18_DSC[idx];",
        "    return nullptr;",
        "}",
        "",
    ])
    return "\n".join(out)


def sync_file(dst: Path, content: str, check: bool) -> bool:
    if check:
        if not dst.exists() or dst.read_text(encoding="utf-8") != content:
            print(f"{dst.relative_to(ROOT)} is out of date", file=sys.stderr)
            return False
        return True
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_text(content, encoding="utf-8")
    return True


def main() -> int:
    parser = argparse.ArgumentParser(description="Convert LVGL 8 fonts and icons to LVGL 9.2.")
    parser.add_argument("--check", action="store_true", help="Verify generated assets are up to date.")
    args = parser.parse_args()

    ok = True
    for font in sorted(SRC_FONTS.glob("*.c")):
        converted = convert_font(font.read_text(encoding="utf-8"))
        ok &= sync_file(DST_FONTS / font.name, converted, args.check)

    ok &= sync_file(ROOT / "firmware" / "main" / "rank_icons.h", render_rank_icons_h(), args.check)
    rank_cpp = convert_rank_icons_cpp((ROOT / "src" / "rank_icons.cpp").read_text(encoding="utf-8"))
    ok &= sync_file(ROOT / "firmware" / "main" / "rank_icons.cpp", rank_cpp, args.check)

    for macro_name in ("macro_icons.h", "macro_icons.cpp"):
        ok &= sync_file(
            ROOT / "firmware" / "main" / macro_name,
            (ROOT / "src" / macro_name).read_text(encoding="utf-8"),
            args.check,
        )

    if not ok:
        print("Run python3 scripts/convert_assets_lvgl9.py to regenerate.", file=sys.stderr)
        return 1
    print("ok: LVGL 9 assets verified" if args.check else "wrote LVGL 9 fonts and icons into firmware/main/")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
