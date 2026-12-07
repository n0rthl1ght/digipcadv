#!/usr/bin/env python3
"""Convert the downloaded humulos GIF frames into RGB565 binaries for the device.

Why binaries and not a C header: the whole set is 386 species x 2 frames of
32x32 pixels = about 1.5 MB of RGB565, which does not fit next to the firmware in
a 1 MB app partition. The Cardputer has an SD card and the app already reads
sprites from it, so the frames are written as .bin files plus a manifest the
firmware can index.

Geometry: the humulos dots are 36x36 with a 2 px border, so cropping (2,2)-(34,34)
yields exactly the 32x32 canvas the device draws (the same size as the original
digiad line sprites).

Transparency: the source GIFs are palette images with an alpha channel. Pixels
below the alpha threshold are stored as MAGENTA_KEY (0xF81F) which the renderer
treats as "skip". The key is documented here and in the manifest.

Usage: convert_sprites.py [--force]
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[1]
DB_PATH = ROOT / "data/digimon-db.json"
ANIMS = ROOT / "data/animations"
OUT = ROOT / "data/sprites"
MANIFEST = OUT / "manifest.json"

CROP = (2, 2, 34, 34)   # 36x36 -> 32x32
SIZE = 32
MAGENTA_KEY = 0xF81F
ALPHA_THRESHOLD = 128


def rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def frame_bytes(path: pathlib.Path) -> bytes:
    image = Image.open(path).convert("RGBA").crop(CROP)
    out = bytearray()
    for y in range(SIZE):
        for x in range(SIZE):
            r, g, b, a = image.getpixel((x, y))
            value = MAGENTA_KEY if a < ALPHA_THRESHOLD else rgb565(r, g, b)
            out += value.to_bytes(2, "little")
    return bytes(out)


# No cross-name aliasing: "Metal Greymon (Virus)" and the device's own
# "Metal Greymon" are different art (different colours), so the device form must
# use the sprite built into digiad.bin, not the DMC Virus one. Handled through
# DEVICE_SPRITES below.
SPRITE_ALIASES: dict[str, tuple[str, str]] = {}

# Our own device sprites, exported from the firmware header into the same RGB565
# format. The device egg doubles as the stand-in for the two eggs whose images
# humulos simply does not have (CWaC/ASeC return 404 on every path tried).
# The seven forms of our own line, exported from the firmware header. These are
# authoritative for the device's own species and must never be replaced by a
# lookalike from another product.
DEVICE_SPRITES = {
    "Digi-Egg": "data/sprites/device/stage-0.bin",
}

# Owner decision (2026-11-18): "Заменим арты платы." The device stores ONE static
# frame per form, so the line's forms move to humulos' two-frame art. The egg keeps
# the device art, because eggs do not animate and that art is the device's own.
LINE_ANIMATED = {
    "Botamon": ("dmc", "bota"),
    "Koromon": ("dmc", "koro"),
    "Agumon": ("penc", "agu"),
    "Greymon": ("penc", "grey"),
    "War Greymon": ("penc", "wargrey"),
}

# Frames that no source ships, derived here and marked as such in the manifest.
# Apollomon Whispered has a one-frame sprite on humulos; its second frame is the
# first one lifted by the same 2 px its previous form rises, measured from
# Apollomon frame 0 -> 2.
DERIVED_NOTES = {
    "Apollomon Whispered": "second frame derived from the first: humulos ships one frame; "
                           "the 2 px lift is measured from Apollomon's own animation",
}
EGG_PLACEHOLDER = "data/sprites/device/stage-0.bin"
PLACEHOLDER_EGGS = ("Astral Sentinel Digitama", "Celestial Walker Digitama")


def find_frames(page: str, key: str) -> list[pathlib.Path]:
    folder = ANIMS / page / key
    if not folder.is_dir():
        return []
    return [p for p in (folder / "frame0.gif", folder / "frame1.gif") if p.exists()]


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--force", action="store_true")
    args = ap.parse_args()

    db = json.loads(DB_PATH.read_text(encoding="utf-8"))
    OUT.mkdir(parents=True, exist_ok=True)

    manifest: dict[str, dict] = {}
    converted = skipped = missing = 0
    total_bytes = 0

    for rec in db["species"]:
        name = rec["name"]
        frames: list[pathlib.Path] = []
        page = key = None

        # Device forms take their own art first: it is the ground truth for them.
        if name in DEVICE_SPRITES and (ROOT / DEVICE_SPRITES[name]).exists():
            shared = ROOT / DEVICE_SPRITES[name]
            manifest[name] = {
                "page": "device",
                "key": f"device-{rec['stage'] if rec.get('stage') is not None else 0}",
                "file": DEVICE_SPRITES[name],
                "frames": 1,
                "bytes": shared.stat().st_size,
                "note": "exported from the built-in device sprites",
            }
            converted += 1
            total_bytes += shared.stat().st_size
            continue

        if name in LINE_ANIMATED:
            line_page, line_key = LINE_ANIMATED[name]
            found = find_frames(line_page, line_key)
            if found:
                frames, page, key = found, line_page, line_key

        for entry in ([] if frames else (rec["records"].get("roster") or [])):
            candidate_page = "dmc" if (entry.get("device") == "15") else "penc"
            found = find_frames(candidate_page, entry.get("key", ""))
            if found:
                frames, page, key = found, candidate_page, entry["key"]
                break

        if not frames and name in SPRITE_ALIASES:
            alias_page, alias_key = SPRITE_ALIASES[name]
            found = find_frames(alias_page, alias_key)
            if found:
                frames, page, key = found, alias_page, alias_key

        if not frames:
            digitama = rec["records"].get("digitama") or {}
            anchor = digitama.get("anchor")
            if anchor:
                page = "dmc" if anchor.startswith("c") else "penc"
                path = ANIMS / page / f"{anchor}-digitama.gif"
                if path.exists():
                    frames, key = [path], f"{anchor}-digitama"

        # Direct device sprite (our own egg), then the marked placeholder.
        if not frames and name in DEVICE_SPRITES and (ROOT / DEVICE_SPRITES[name]).exists():
            shared = ROOT / DEVICE_SPRITES[name]
            manifest[name] = {
                "page": "device",
                "key": f"device-{rec['stage'] if rec.get('stage') is not None else 0}",
                "file": DEVICE_SPRITES[name],
                "frames": 1,
                "bytes": shared.stat().st_size,
                "note": "exported from the built-in device sprites",
            }
            converted += 1
            total_bytes += shared.stat().st_size
            continue

        if not frames and name in PLACEHOLDER_EGGS and (ROOT / EGG_PLACEHOLDER).exists():
            shared = ROOT / EGG_PLACEHOLDER
            manifest[name] = {
                "page": "device",
                "key": "digi-egg-placeholder",
                "file": EGG_PLACEHOLDER,
                "frames": 1,
                "bytes": shared.stat().st_size,
                "placeholder": True,
                "note": "humulos has no Digitama image for this version (HTTP 404); "
                        "shown with the device egg sprite as a marked stand-in",
            }
            converted += 1
            total_bytes += shared.stat().st_size
            continue

        if not frames:
            missing += 1
            continue

        target = OUT / page / f"{key}.bin"
        if target.exists() and not args.force:
            skipped += 1
        else:
            target.parent.mkdir(parents=True, exist_ok=True)
            blob = b"".join(frame_bytes(f) for f in frames)
            target.write_bytes(blob)
            total_bytes += len(blob)
            converted += 1

        manifest[name] = {
            "page": page,
            "key": key,
            "file": str(target.relative_to(ROOT)),
            "frames": len(frames),
            "bytes": target.stat().st_size,
        }
        if name in DERIVED_NOTES:
            manifest[name]["note"] = DERIVED_NOTES[name]
            manifest[name]["derived"] = True

    MANIFEST.write_text(
        json.dumps(
            {
                "_comment": "RGB565 little-endian, 32x32 per frame, frames concatenated. "
                            f"Transparent pixels use the key 0x{MAGENTA_KEY:04X}.",
                "size": SIZE,
                "frameBytes": SIZE * SIZE * 2,
                "transparentKey": MAGENTA_KEY,
                "species": manifest,
            },
            indent=1,
            ensure_ascii=False,
        )
        + "\n",
        encoding="utf-8",
    )

    on_disk = sum(p.stat().st_size for p in OUT.rglob("*.bin"))
    print(f"converted {converted}, already present {skipped}, no asset {missing}")
    print(f"binaries on disk: {len(list(OUT.rglob('*.bin')))} | total {on_disk/1024:.0f} KB")
    print(f"manifest: {MANIFEST.relative_to(ROOT)} ({len(manifest)} species)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
