#!/usr/bin/env python3
"""Build the DAR1 backdrop pack from the published humulos scene art.

The scenes are the ones the device manuals describe, published at
`humulos.com/digimon/images/dot/dmc/ui/` and `humulos.com/digimon/images/dot/penc/ui/`.
Only two dmc scenes are used (Abandoned Office and The Grid) because the rest of the
Digital Monster Color set is already covered by the Pendulum Color art; the owner
picked those two and penc for everything else.

Geometry: the sources are 96x96. The panel is 240x135. The owner compared both fits
and chose x2.5, i.e. the scene is scaled to 240 wide and the middle 135 rows are kept,
so the art fills the screen and 21 source rows are dropped at the top and bottom.

Container: `DAR1` because the scenes run 300-1200 colours and the existing DAJ1
four-bit container only holds sixteen; quantising these to a palette bands the skies
badly. Layout is 16 header bytes then 240*135 little-endian RGB565, no palette.

Time of day: scenes that publish day/dusk/night are stored as `<slug>-day.bin`,
`<slug>-dusk.bin`, `<slug>-night.bin`; the firmware picks by the in-game clock using
the manual's own boundaries (day from 06:00, dusk from 16:00, night from 19:00).
"""

from __future__ import annotations

import json
import pathlib
import urllib.error
import urllib.request

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[1]
OUT = ROOT / "data/backdrops"
DIST = ROOT / "data/backdrops/sd"
MANIFEST = OUT / "manifest.json"
PREVIEW = ROOT / "media/backdrops"

W, H = 240, 135
SRC = 96
ZOOM = 2.5
MAGIC = b"DAR1"
VERSION = 1

DM = "https://humulos.com/digimon/images/dot/dmc/ui"
PEN = "https://humulos.com/digimon/images/dot/penc/ui"

# (slug, title, base url, variants). Variants are the manual's own time-of-day set;
# a scene without them is a single file.
SCENES: list[tuple[str, str, str, tuple[str, ...]]] = [
    # Owner's dmc picks, in the order he named them; The Grid is the default backdrop.
    ("the-grid", "The Grid", f"{DM}/bg_grid", ()),
    ("abandoned-office", "Abandoned Office", f"{DM}/bg_mess", ()),
    # Pendulum Color releases and the scenes they unlock.
    ("lakeside", "Lakeside", f"{PEN}/bg_nsp", ("day", "dusk", "night")),
    ("underwater", "Underwater", f"{PEN}/bg_dsa", ("day", "dusk", "night")),
    ("castle", "Castle", f"{PEN}/bg_nso", ("day", "dusk", "night")),
    ("flower-field", "Flower Field", f"{PEN}/bg_wgu", ("day", "dusk", "night")),
    ("factories", "Factories", f"{PEN}/bg_mem", ("day", "dusk", "night")),
    ("sky", "Sky", f"{PEN}/bg_vbu", ("day", "dusk", "night")),
    # Digital Monster Color scenes reachable from a Pendulum Color device.
    ("grasslands", "Grasslands", f"{DM}/bg_ver1", ("day", "dusk", "night")),
    ("desert", "Desert", f"{DM}/bg_ver2", ("day", "dusk", "night")),
    ("forest", "Forest", f"{DM}/bg_ver3", ("day", "dusk", "night")),
    ("mountains", "Mountains", f"{DM}/bg_ver4", ("day", "dusk", "night")),
    ("beach", "Beach", f"{DM}/bg_ver5", ("day", "dusk", "night")),
    ("file-island", "File Island", f"{DM}/bg_fi", ("day", "dusk", "night")),
    ("folder-continent", "Folder Continent", f"{PEN}/bg_folder", ("day", "dusk", "night")),
    ("living-quarters", "Living Quarters", f"{PEN}/bg_room", ()),
    ("the-net", "The Net", f"{PEN}/bg_net", ()),
    ("genshi", "Genshi Continent", f"{PEN}/bg_swa", ("day", "dusk", "night")),
    ("ashino", "Ashino Island", f"{PEN}/bg_tbr", ("day", "dusk", "night")),
    ("shambala", "Shambala", f"{PEN}/bg_shambala", ()),
    ("shambala-sky", "Shambala Sky Battle", f"{PEN}/bg_shambala_neo",
     ("day", "dusk", "night")),
    ("swimmers", "Pendulum Swimmers", f"{PEN}/bg_swimmer", ()),
    ("swimmers-shambala", "Pendulum Swimmers (Shambala)", f"{PEN}/bg_swimmer_shambala", ()),
    # D-1 Grand Prix and the two clear-reward art sets.
    ("d1-stand", "D-1 Grand Prix", f"{PEN}/bg_d1s", ()),
    ("d1-silver", "D-1 Grand Prix (silver)", f"{PEN}/bg_d1o", ()),
    ("d1-gold", "D-1 Grand Prix Gold", f"{PEN}/bg_d1g", ()),
    ("d1-diamond", "D-1 Grand Prix Diamond", f"{PEN}/bg_d1d", ()),
    ("box-nsp", "Box Art (Nature Spirits)", f"{PEN}/bg_nsp_box", ()),
    ("box-dsa", "Box Art (Deep Savers)", f"{PEN}/bg_dsa_box", ()),
    ("box-nso", "Box Art (Nightmare Soldiers)", f"{PEN}/bg_nso_box", ()),
    ("box-wgu", "Box Art (Wind Guardians)", f"{PEN}/bg_wgu_box", ()),
    ("box-mem", "Box Art (Metal Empire)", f"{PEN}/bg_mem_box", ()),
    ("box-vbu", "Box Art (Virus Busters)", f"{PEN}/bg_vbu_box", ()),
    ("box-shambala", "Box Art (Shambala)", f"{PEN}/bg_shambala_box", ()),
    ("field-nsp", "Field Alt (Nature Spirits)", f"{PEN}/bg_nsp_neo", ()),
    ("field-dsa", "Field Alt (Deep Savers)", f"{PEN}/bg_dsa_neo", ()),
    ("field-nso", "Field Alt (Nightmare Soldiers)", f"{PEN}/bg_nso_neo", ()),
    ("field-wgu", "Field Alt (Wind Guardians)", f"{PEN}/bg_wgu_neo", ()),
    ("field-mem", "Field Alt (Metal Empire)", f"{PEN}/bg_mem_neo", ()),
    ("field-vbu", "Field Alt (Virus Busters)", f"{PEN}/bg_vbu_neo", ()),
    ("field-swa", "Field Alt (Genshi Continent)", f"{PEN}/bg_swa_neo", ()),
    ("field-tbr", "Field Alt (Ashino Island)", f"{PEN}/bg_tbr_neo", ()),
    ("field-shambala", "Field Alt (Shambala)", f"{PEN}/bg_shambala_neo", ()),
]


def rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def fetch(url: str) -> bytes:
    request = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return response.read()


def render(raw: bytes) -> Image.Image:
    """96x96 -> x2.5 nearest -> centre 240x135. Alpha is composited on black, because
    the container is opaque RGB565."""
    scene = Image.open(__import__("io").BytesIO(raw)).convert("RGBA")
    if scene.size != (SRC, SRC):
        raise SystemExit(f"unexpected scene size {scene.size}, expected {SRC}x{SRC}")
    flat = Image.new("RGB", scene.size, (0, 0, 0))
    flat.paste(scene, (0, 0), scene)
    big = flat.resize((W, int(round(SRC * ZOOM))), Image.NEAREST)
    top = (big.height - H) // 2
    return big.crop((0, top, W, top + H))


def container(image: Image.Image) -> bytes:
    header = bytearray(16)
    header[0:4] = MAGIC
    header[4] = VERSION
    header[6] = W & 0xFF
    header[7] = W >> 8
    header[8] = H & 0xFF
    header[9] = H >> 8
    body = bytearray(W * H * 2)
    pixels = image.load()
    offset = 0
    for y in range(H):
        for x in range(W):
            value = rgb565(*pixels[x, y])
            body[offset] = value & 0xFF
            body[offset + 1] = value >> 8
            offset += 2
    return bytes(header) + bytes(body)


def write_header(manifest: list[dict]) -> None:
    """Emit the scene table the firmware compiles in: one entry per scene, with the
    time-of-day variants it actually has. The clock then picks between them, so the
    chooser lists scenes rather than every time of day separately."""
    scenes: list[dict] = []
    for item in manifest:
        if not scenes or scenes[-1]["slug"] != item["slug"]:
            scenes.append({"slug": item["slug"], "name": item["name"],
                           "day": 0, "dusk": 0, "night": 0, "plain": 0})
        variant = item["variant"]
        if variant:
            scenes[-1][variant] = 1
        else:
            scenes[-1]["plain"] = 1
    lines = [
        "// Generated by tools/build_backdrops.py. Do not edit by hand.",
        "//",
        "// One entry per scene; day/dusk/night say which files exist for it. The clock",
        "// picks the variant, the chooser picks the scene.",
        "#pragma once",
        "",
        "namespace digiadv_backdrops {",
        "",
        "struct Scene {",
        "  const char* slug;",
        "  const char* name;",
        "  unsigned char day;",
        "  unsigned char dusk;",
        "  unsigned char night;",
        "  unsigned char plain;",
        "};",
        "",
        "constexpr Scene kScenes[] = {",
    ]
    for scene in scenes:
        lines.append(
            '    {"%s", "%s", %d, %d, %d, %d},'
            % (scene["slug"], scene["name"], scene["day"], scene["dusk"],
               scene["night"], scene["plain"])
        )
    lines += [
        "};",
        "",
        "constexpr int kSceneCount = sizeof(kScenes) / sizeof(kScenes[0]);",
        "",
        "}  // namespace digiadv_backdrops",
        "",
    ]
    out = ROOT / "cardputer-test-app-idf/main/digiadv_backdrops.h"
    out.write_text("\n".join(lines))


def main() -> None:
    DIST.mkdir(parents=True, exist_ok=True)
    PREVIEW.mkdir(parents=True, exist_ok=True)
    cache = OUT / "source"
    cache.mkdir(parents=True, exist_ok=True)

    entries = []
    for slug, title, base, variants in SCENES:
        if variants:
            for variant in variants:
                url = f"{base}_{variant}.png"
                file = f"{slug}-{variant}.bin"
                entries.append((slug, title, variant, url, file))
        else:
            entries.append((slug, title, "", f"{base}.png", f"{slug}.bin"))

    manifest = []
    for index, (slug, title, variant, url, file) in enumerate(entries):
        cached = cache / url.rsplit("/", 1)[1]
        if not cached.exists():
            try:
                cached.write_bytes(fetch(url))
            except urllib.error.HTTPError as error:
                print(f"skip {url}: {error}")
                continue
        image = render(cached.read_bytes())
        (DIST / file).write_bytes(container(image))
        if not variant:
            image.save(PREVIEW / f"{slug}.png")
        manifest.append({"index": index, "slug": slug, "name": title,
                         "variant": variant, "file": file})

    # Re-index after any skipped source so the firmware numbering matches the files.
    for position, item in enumerate(manifest):
        item["index"] = position
    MANIFEST.write_text(json.dumps(manifest, indent=2) + "\n")
    write_header(manifest)
    print(f"wrote {len(manifest)} backdrops to {DIST}")


if __name__ == "__main__":
    main()
