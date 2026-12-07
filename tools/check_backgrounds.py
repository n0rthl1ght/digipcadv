#!/usr/bin/env python3
"""Validate the DAJ1 background files the firmware will load.

A background that decodes wrongly shows up as a black or scrambled screen on the
device, which is slow to diagnose there, so the container is checked here: magic,
dimensions, palette count, exact file size, and enough colour variety to be a scene.
"""
from __future__ import annotations

import pathlib
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
DIR = ROOT / "data/backgrounds/sd"
W, H = 240, 135
EXPECTED = 16 + 32 + (W // 2) * H


def main() -> int:
    files = sorted(DIR.glob("*.bin"))
    if len(files) != 5:
        print(f"FAIL expected 5 backgrounds, found {len(files)}")
        return 1
    fails = 0
    for path in files:
        data = path.read_bytes()
        problems = []
        if len(data) != EXPECTED:
            problems.append(f"size {len(data)} != {EXPECTED}")
        if data[0:4] != b"DAJ1":
            problems.append(f"magic {data[0:4]!r}")
        width = struct.unpack_from("<H", data, 5)[0]
        height = struct.unpack_from("<H", data, 7)[0]
        if (width, height) != (W, H):
            problems.append(f"dims {width}x{height}")
        if data[9] != 16:
            problems.append(f"palette entries {data[9]}")
        if data[10] != 4:
            problems.append(f"bpp {data[10]}")
        used = set()
        for byte in data[16 + 32:]:
            used.add(byte >> 4)
            used.add(byte & 0x0F)
        # A deliberately flat backdrop (the reference set ships one) declares at most
        # two distinct palette colours; anything else has to be a real scene.
        palette = {data[16 + i * 2:16 + i * 2 + 2] for i in range(16)}
        if len(used) < 4 and len(palette) > 2:
            problems.append(f"only {len(used)} distinct palette indices")
        if problems:
            fails += 1
            print(f"  FAIL {path.name}: {'; '.join(problems)}")
        else:
            print(f"  OK   {path.name}: {width}x{height}, {len(used)} colours used")
    return 1 if fails else 0


if __name__ == "__main__":
    raise SystemExit(main())
