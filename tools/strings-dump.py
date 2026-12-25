#!/usr/bin/env python3
"""Dump the IL2CPP metadata string heap (owner-agnostic fallback).

Works even when Il2CppDumper refuses the file (WorldBox 0.51.4 ships a
non-standard metadata header): extracts every printable ASCII run of
>=5 chars, dedupes, and writes one string per line, prefixed with its
byte offset so hits can be located in a hex editor / Ghidra.

Usage:
    python3 strings-dump.py <global-metadata.dat> <out.txt>
"""
import re
import sys
from pathlib import Path


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__)
        return 2
    data = Path(sys.argv[1]).read_bytes()
    seen: dict[str, int] = {}
    for m in re.finditer(rb"[\x20-\x7e]{5,}", data):
        s = m.group().decode("ascii", "ignore")
        if s not in seen:
            seen[s] = m.start()
    out = Path(sys.argv[2])
    with out.open("w", encoding="utf-8", errors="ignore") as fh:
        for s, off in sorted(seen.items(), key=lambda kv: kv[1]):
            fh.write(f"{off:08x}  {s}\n")
    print(f"wrote {len(seen)} unique strings to {out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
