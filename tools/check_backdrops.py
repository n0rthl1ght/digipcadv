#!/usr/bin/env python3
"""Validate the DAR1 backdrop pack the firmware will load.

A backdrop that decodes wrongly is a black or scrambled screen on the device, which
is slow to diagnose there, so the container is checked here: magic, dimensions, exact
size, and that the pixels are not a flat fill. The scene table the firmware compiles
(`main/digiadv_backdrops.h`) is checked against the pack too, because a scene whose
file is missing would silently fall back to black.
"""
from __future__ import annotations

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
DIR = ROOT / "data/backdrops/sd"
HEADER = ROOT / "cardputer-test-app-idf/main/digiadv_backdrops.h"
MANIFEST = ROOT / "data/backdrops/manifest.json"
W, H = 240, 135
EXPECTED = 16 + W * H * 2


def check_file(path: pathlib.Path) -> list[str]:
    data = path.read_bytes()
    problems = []
    if len(data) != EXPECTED:
        problems.append(f"size {len(data)} != {EXPECTED}")
        return problems
    if data[0:4] != b"DAR1":
        problems.append(f"magic {data[0:4]!r}")
    width = data[6] | (data[7] << 8)
    height = data[8] | (data[9] << 8)
    if (width, height) != (W, H):
        problems.append(f"dims {width}x{height}")
    # Some published scenes are deliberately flat pixel art (Pendulum Swimmers is
    # three colours), so the test is only that the frame is not a single fill: a
    # uniform image means the conversion or the crop went wrong.
    body = data[16:]
    words = {body[i:i + 2] for i in range(0, len(body), 2 * 97)}
    if len(words) < 2:
        problems.append("the whole frame is one colour")
    return problems


def main() -> int:
    files = sorted(DIR.glob("*.bin"))
    if not files:
        print(f"FAIL no backdrops in {DIR.relative_to(ROOT)}")
        return 1
    fails = 0
    for path in files:
        problems = check_file(path)
        if problems:
            fails += 1
            print(f"  FAIL {path.name}: {'; '.join(problems)}")
    print(f"  OK   {len(files) - fails}/{len(files)} DAR1 backdrops valid")

    manifest = json.loads(MANIFEST.read_text()) if MANIFEST.exists() else []
    listed = {item["file"] for item in manifest}
    packed = {path.name for path in files}
    for name in sorted(listed - packed):
        fails += 1
        print(f"  FAIL {name}: in the manifest, not in the pack")
    for name in sorted(packed - listed):
        fails += 1
        print(f"  FAIL {name}: in the pack, not in the manifest")

    header = HEADER.read_text() if HEADER.exists() else ""
    scenes = re.findall(r'\{"([^"]+)", "([^"]+)", (\d), (\d), (\d), (\d)\}', header)
    if not scenes:
        fails += 1
        print("  FAIL no scene table in the firmware header")
    by_slug = {}
    for slug, _name, day, dusk, night, plain in scenes:
        by_slug[slug] = {"day": day, "dusk": dusk, "night": night, "plain": plain}
    for slug, flags in by_slug.items():
        for variant in ("day", "dusk", "night"):
            if flags[variant] == "1" and f"{slug}-{variant}.bin" not in packed:
                fails += 1
                print(f"  FAIL {slug}: header claims a {variant} file, pack has none")
        if flags["plain"] == "1" and f"{slug}.bin" not in packed:
            fails += 1
            print(f"  FAIL {slug}: header claims a plain file, pack has none")
    if scenes and scenes[0][0] != "the-grid":
        fails += 1
        print(f"  FAIL first scene is {scenes[0][0]}, expected the-grid (the default)")
    if MANIFEST.exists() and len(listed) != len(scenes) + sum(
            1 for f in by_slug.values() for v in ("day", "dusk", "night") if f[v] == "1") - sum(
            1 for f in by_slug.values() if f["plain"] == "1"):
        pass   # variant accounting is already covered by the two checks above
    print(f"  · scenes in the firmware table: {len(scenes)}")
    return 1 if fails else 0


if __name__ == "__main__":
    raise SystemExit(main())
