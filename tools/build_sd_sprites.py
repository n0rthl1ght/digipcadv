#!/usr/bin/env python3
"""Lay the converted sprites out for the SD card with runtime-computable names.

The firmware must find a sprite from a species name alone, without embedding a
390-entry table. Both sides therefore derive the same file name: lowercase, every
run of characters outside [a-z0-9] becomes a single dash, no trailing dash.

    "Metal Greymon"          -> metal-greymon.bin
    "Nature Spirits Digitama" -> nature-spirits-digitama.bin

Output: data/sprites/sd/<slug>.bin (2 frames x 32x32 RGB565 = 4096 bytes).
Copy the whole `sd/` folder to the SD card as /DigiADV/sprites/.
"""

from __future__ import annotations

import json
import pathlib
import re
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
MANIFEST = ROOT / "data/sprites/manifest.json"
OUT = ROOT / "data/sprites/sd"


def slug(name: str) -> str:
    return re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")


def main() -> int:
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))["species"]
    OUT.mkdir(parents=True, exist_ok=True)
    for stale in OUT.glob("*.bin"):
        stale.unlink()

    written = 0
    collisions: dict[str, list[str]] = {}
    report = []
    for name, info in sorted(manifest.items()):
        key = slug(name)
        collisions.setdefault(key, []).append(name)
        source = ROOT / info["file"]
        if not source.exists():
            print(f"missing source for {name}: {info['file']}", file=sys.stderr)
            continue
        shutil.copyfile(source, OUT / f"{key}.bin")
        written += 1
        report.append(
            {
                "name": name,
                "slug": key,
                "file": f"/DigiADV/sprites/{key}.bin",
                "bytes": source.stat().st_size,
                "frames": info.get("frames", 2),
                "placeholder": bool(info.get("placeholder")),
            }
        )

    duplicates = {k: v for k, v in collisions.items() if len(v) > 1}
    (OUT / "index.json").write_text(
        json.dumps(
            {
                "_comment": "Flat SD layout. The firmware derives the same slug from a "
                            "species name, so no table is embedded.",
                "files": report,
            },
            indent=1,
            ensure_ascii=False,
        )
        + "\n",
        encoding="utf-8",
    )
    total = sum(p.stat().st_size for p in OUT.glob("*.bin"))
    print(f"wrote {written} files, {total/1024:.0f} KB")
    if duplicates:
        print(f"SLUG COLLISIONS: {duplicates}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
