#!/usr/bin/env python3
"""Gzip web/index.html into firmware/main/web_page_gz.h."""

import argparse
import gzip
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent.parent
SRC = ROOT / "web" / "index.html"
DST = ROOT / "firmware" / "main" / "web_page_gz.h"


def render() -> str:
    compressed = gzip.compress(SRC.read_bytes(), compresslevel=9, mtime=0)
    lines = [
        "#pragma once",
        "#include <stddef.h>",
        "#include <stdint.h>",
        "",
        "static const uint8_t WEB_INDEX_HTML_GZ[] = {",
    ]
    for i in range(0, len(compressed), 16):
        chunk = ", ".join(f"0x{b:02x}" for b in compressed[i : i + 16])
        lines.append(f"  {chunk},")
    lines.extend([
        "};",
        "static const size_t WEB_INDEX_HTML_GZ_LEN = sizeof(WEB_INDEX_HTML_GZ);",
        "",
    ])
    return "\n".join(lines)


def main() -> int:
    parser = argparse.ArgumentParser(description="Embed gzipped web/index.html for ESP-IDF.")
    parser.add_argument("--check", action="store_true", help="Verify generated header is up to date.")
    args = parser.parse_args()

    out = render()
    if args.check:
        if not DST.exists() or DST.read_text(encoding="utf-8") != out:
            print(f"{DST} is out of date; run scripts/embed_web.py", file=sys.stderr)
            return 1
        print(f"ok: {DST.relative_to(ROOT)} up to date")
        return 0

    DST.parent.mkdir(parents=True, exist_ok=True)
    DST.write_text(out, encoding="utf-8")
    print(f"wrote {DST.relative_to(ROOT)} ({len(out)} chars)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
