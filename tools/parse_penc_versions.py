#!/usr/bin/env python3
"""Which product versions publish each evolution edge.

humulos renders a species page as one "Evolves From"/"Evolves To" block per version a
route belongs to, and only the first block carries no label when the page itself is that
version. Our scraper flattens the blocks into one list, so a route that exists only on
Nightmare Soldiers became a route for every Pendulum egg — which is exactly how Garurumon
ended up with Virus Busters fusions on a Nightmare Soldiers pet.

This reads the cached raw pages and writes, per species key, the versions that publish
each target. The database builder uses it to scope a row to the eggs that really have it.
"""
from __future__ import annotations

import html
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
RAW = ROOT / "data/sources/humulos/raw"
PENC = ROOT / "data/sources/humulos/penc.json"
DMC = ROOT / "data/sources/humulos/dmc.json"
OUT = ROOT / "data/sources/humulos/edge-versions.json"

# The section label is the version's display name on the chart page.
LABEL_TO_ANCHOR = {
    "digital monster": None,     # filled from the page version
    "nature spirits": "nspc",
    "deep savers": "dsac",
    "nightmare soldiers": "nsoc",
    "metal empire": "memc",
    "wind guardians": "wguc",
    "virus busters": "vbuc",
    "celestial walker": "cwac",
    "astral sentinel": "asec",
    "saiyu warriors": "swac",
    "toho braves": "tbrc",
}
RELEASE_TO_ANCHOR = {
    "ver.1": "c1", "ver.2": "c2", "ver.3": "c3", "ver.4": "c4", "ver.5": "c5",
    "nspc": "nspc", "dsac": "dsac", "nsoc": "nsoc", "wguc": "wguc", "memc": "memc",
    "vbuc": "vbuc", "swac": "swac", "tbrc": "tbrc", "cwac": "cwac", "asec": "asec",
}


def version_anchors() -> dict[tuple[str, str], str]:
    """(device, version) -> anchor, from the roster entries."""
    out: dict[tuple[str, str], str] = {}
    for path in (PENC, DMC):
        if not path.exists():
            continue
        payload = json.loads(path.read_text(encoding="utf-8"))
        for row in payload.get("roster") or []:
            version = str(row.get("version") or "")
            release = (row.get("release") or "").split("|")[0].strip().lower()
            anchor = RELEASE_TO_ANCHOR.get(release)
            if version and anchor:
                out.setdefault((str(row.get("device") or ""), version), anchor)
    return out


def sections(text: str, heading: str) -> list[tuple[str | None, list[dict]]]:
    """[(label, entries)] for one Evolves From/To block."""
    start = text.find(f"<h2>{heading}</h2>")
    if start < 0:
        return []
    end = text.find("<h2>", start + 4)
    body = text[start:end if end > 0 else len(text)]
    out: list[tuple[str | None, list[dict]]] = []
    label: str | None = None
    pos = 0
    for m in re.finditer(r'<h5 class="jumper\w+">([^<]+)</h5>|<div class="evolutions"[^>]*?>', body):
        if m.group(1) is not None:
            label = html.unescape(m.group(1)).strip()
            pos = m.end()
            continue
        chunk = body[m.start(): m.start() + 900]
        name = re.search(r'<h3 class="names">([^<]+)</h3>', chunk)
        deets = re.search(r'<p class="deets">(.*?)</p>', chunk, re.S)
        if not name:
            continue
        out.append((label, {
            "to": html.unescape(name.group(1)).strip(),
            "requirements": html.unescape(re.sub(r"<[^>]+>", "", deets.group(1))).strip()
            if deets else "",
        }))
    return out


def main() -> int:
    anchors = version_anchors()
    result: dict[str, dict[str, list[dict]]] = {}
    pages = sorted(RAW.glob("details_*_*.html"))
    for page in pages:
        m = re.match(r"details_(\d+)_(.+?)_(\d+)\.html$", page.name)
        if not m:
            continue
        device, key, version = m.groups()
        own = anchors.get((device, version))
        if own is None:
            continue
        text = page.read_text(encoding="utf-8", errors="replace")
        entry: dict[str, list[dict]] = {}
        for heading, field in (("Evolves To", "out"), ("Evolves From", "in")):
            rows = []
            for label, item in sections(text, heading):
                anchor = own if label is None else LABEL_TO_ANCHOR.get(label.lower(), own)
                rows.append({"name": item["to"], "anchor": anchor,
                             "requirements": item["requirements"]})
            if rows:
                entry[field] = rows
        if entry:
            # A later page for the same species adds versions, so merge instead of replace.
            merged = result.setdefault(key, {})
            for field, rows in entry.items():
                merged.setdefault(field, []).extend(rows)
    OUT.write_text(json.dumps(result, ensure_ascii=False, indent=1, sort_keys=True) + "\n",
                   encoding="utf-8")
    edges = sum(len(v.get("out", [])) for v in result.values())
    print(f"wrote {OUT.relative_to(ROOT)}: {len(result)} species, {edges} outgoing rows")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
