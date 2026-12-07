#!/usr/bin/env python3
"""Build DAJ1 background files for the 240x135 screen.

The original firmware loads them from /DigiADV/backgrounds/%s and keeps five in
rotation (indices 0..4).  The card they lived on is gone, so the images are built
here from the art direction of the published reference backgrounds on humulos
(96x96 scenes: meadow and mountains, forest by water, machine city, plain grey).

Container layout, as far as the loader in the image discloses it:
    16 bytes  header  -- magic "DAJ1", then version, width, height
    32 bytes  palette -- 16 x RGB565 little-endian
    pixels    4 bpp   -- two pixels per byte, row major, 120 bytes per row

The loader reads the 16-byte header, then 32 bytes it treats as sixteen RGB565
colours and clamps channel-by-channel, so palette-first is what it expects.  The
pixel stride is our choice: no sample file survived, and this is recorded as an
open question rather than presented as recovered fact.
"""
from __future__ import annotations

import pathlib
import struct

ROOT = pathlib.Path(__file__).resolve().parents[1]
OUT = ROOT / "data/backgrounds"
SD = ROOT / "data/backgrounds/sd"
PREVIEW = ROOT / "media"

W, H = 240, 135
MAGIC = b"DAJ1"
VERSION = 1


def rgb565(r: int, g: int, b: int) -> int:
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


class Scene:
    """A 16-colour indexed canvas. Colours are declared up front, so no quantiser."""

    def __init__(self, palette: list[tuple[int, int, int]]) -> None:
        assert len(palette) <= 16, "DAJ1 holds at most 16 colours"
        self.palette = palette + [(0, 0, 0)] * (16 - len(palette))
        self.px = bytearray(W * H)

    def fill(self, index: int, y0: int = 0, y1: int = H) -> None:
        for y in range(max(0, y0), min(H, y1)):
            self.px[y * W:(y + 1) * W] = bytes([index]) * W

    def rect(self, index: int, x0: int, y0: int, x1: int, y1: int) -> None:
        for y in range(max(0, y0), min(H, y1)):
            row = y * W
            for x in range(max(0, x0), min(W, x1)):
                self.px[row + x] = index

    def hline(self, index: int, y: int, x0: int, x1: int) -> None:
        self.rect(index, x0, y, x1, y + 1)

    def hill(self, index: int, cx: int, cy: int, half: int, height: int) -> None:
        """A rounded hill: a half-ellipse, the shape the reference scenes use."""
        for x in range(cx - half, cx + half):
            if not (0 <= x < W):
                continue
            dx = (x - cx) / half
            dy = int(height * (1 - dx * dx) ** 0.5)
            for y in range(cy - dy, cy):
                if 0 <= y < H:
                    self.px[y * W + x] = index

    def tree(self, index: int, trunk: int, x: int, base_y: int, size: int) -> None:
        self.rect(trunk, x - 1, base_y - size // 2, x + 1, base_y)
        for i in range(size):
            half = (size - i) // 2
            self.hline(index, base_y - size // 2 - i, x - half, x + half + 1)

    def stars(self, index: int, seed: int) -> None:
        x = seed
        for _ in range(26):
            x = (x * 1103515245 + 12345) & 0x7FFFFFFF
            sx = x % W
            sy = (x >> 8) % 46
            self.px[sy * W + sx] = index


def from_reference(path: pathlib.Path) -> Scene:
    """Fill 240x135 from a 96x96 reference without seams.

    240x135 has the same aspect as 96x54, so a 96x54 crop scales by exactly 2.5 in
    both directions: full bleed, no mirroring, no letterbox. A 2.5 factor means some
    source columns become three output pixels and some two, which is the honest cost
    of adapting 96-pixel art to a wider screen; mirroring a strip to fill the gap was
    worse, because the seam was plainly visible.
    """
    from PIL import Image

    CROP_H = 54
    src = Image.open(path).convert("RGBA")
    bg = Image.new("RGBA", src.size, (24, 28, 40, 255))
    bg.alpha_composite(src)
    rgb = bg.convert("RGB")
    top = (rgb.height - CROP_H) // 2
    cropped = rgb.crop((0, top, rgb.width, top + CROP_H))
    big = cropped.resize((W, H), Image.NEAREST)

    quant = big.quantize(colors=16, method=Image.MEDIANCUT)
    raw = quant.getpalette() or []
    colours = [(raw[i], raw[i + 1], raw[i + 2]) for i in range(0, len(raw) - 2, 3)]
    if not colours:
        colours = [(0, 0, 0)]
    while len(colours) < 16:      # a flat image quantises to very few colours
        colours.append(colours[-1])
    scene = Scene(colours[:16])
    scene.px = bytearray(quant.tobytes())
    return scene


# Five slots, matching the loader's index range 0..4.
SCENES = [
    ("bg-meadow", "bg_ver1_day.png"),
    ("bg-forest", "bg_nsp_day.png"),
    ("bg-city", "bg_mem_day.png"),
    ("bg-night", "bg_ver1_night.png"),
    ("bg-plain", "bg_lgray.png"),
]


def pack(scene: Scene) -> bytes:
    header = bytearray(16)
    header[0:4] = MAGIC
    header[4] = VERSION
    struct.pack_into("<H", header, 5, W)
    struct.pack_into("<H", header, 7, H)
    header[9] = 16                      # palette entries
    header[10] = 4                      # bits per pixel
    palette = b"".join(struct.pack("<H", rgb565(*c)) for c in scene.palette[:16])
    pixels = bytearray()
    for y in range(H):
        row = scene.px[y * W:(y + 1) * W]
        for i in range(0, W, 2):
            pixels.append((row[i] << 4) | (row[i + 1] & 0x0F))
    return bytes(header) + palette + bytes(pixels)


def preview(scene: Scene, path: pathlib.Path) -> None:
    from PIL import Image
    im = Image.new("RGB", (W, H))
    for y in range(H):
        for x in range(W):
            im.putpixel((x, y), scene.palette[scene.px[y * W + x]])
    im.resize((W * 2, H * 2), Image.NEAREST).save(path)


def main() -> int:
    OUT.mkdir(parents=True, exist_ok=True)
    SD.mkdir(parents=True, exist_ok=True)
    PREVIEW.mkdir(parents=True, exist_ok=True)
    total = 0
    refs = ROOT / "data/sources/humulos/backgrounds"
    for name, ref in SCENES:
        scene = from_reference(refs / ref)
        blob = pack(scene)
        (SD / f"{name}.bin").write_bytes(blob)
        (OUT / f"{name}.daj").write_bytes(blob)
        preview(scene, PREVIEW / f"{name}-preview.png")
        total += len(blob)
        print(f"  {name:12} {len(blob):>6} bytes  palette {len([c for c in scene.palette if c != (0, 0, 0)])}")
    print(f"wrote {len(SCENES)} backgrounds, {total} bytes total")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
