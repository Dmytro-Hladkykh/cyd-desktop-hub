#!/usr/bin/env python3
"""Gzip web/index.html into firmware/main/web_page_gz.h."""

import argparse
import gzip
from pathlib import Path
import re
import sys
import zlib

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


def extract_bytes(header: str) -> bytes:
    m = re.search(r"WEB_INDEX_HTML_GZ\[\]\s*=\s*\{([^}]*)\}", header, re.S)
    if not m:
        return b""
    return bytes(int(h, 16) for h in re.findall(r"0x[0-9a-fA-F]{2}", m.group(1)))


def check_up_to_date() -> bool:
    if not DST.exists():
        return False
    raw = extract_bytes(DST.read_text(encoding="utf-8"))
    if not raw:
        return False
    try:
        return gzip.decompress(raw) == SRC.read_bytes()
    except (OSError, EOFError, zlib.error):
        return False


def main() -> int:
    parser = argparse.ArgumentParser(description="Embed gzipped web/index.html for ESP-IDF.")
    parser.add_argument("--check", action="store_true", help="Verify generated header is up to date.")
    args = parser.parse_args()

    if args.check:
        if not check_up_to_date():
            print(f"{DST} is out of date; run scripts/embed_web.py", file=sys.stderr)
            return 1
        print(f"ok: {DST.relative_to(ROOT)} up to date")
        return 0

    out = render()

    DST.parent.mkdir(parents=True, exist_ok=True)
    DST.write_text(out, encoding="utf-8")
    print(f"wrote {DST.relative_to(ROOT)} ({len(out)} chars)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
