#!/usr/bin/env python3
"""Scrape the humulos Digimon chart pages into a structured source file.

The charts themselves are pictures, but the site exposes two machine-readable
layers that we DO use:

  * each chart row carries a short key, a display name, a stage column and a
    pair of animated GIF frames (idle + secondary frame);
  * `php/details.php?digimon=<key>&device=<id>&version=<ver>` returns the
    species card as HTML with stage, attribute, stats, and every evolution edge
    described in plain English ("4+ Care Mistakes, 5-15 Training, ...").

Everything is cached under data/sources/humulos/raw so reruns are cheap and the
extraction stays reproducible without hammering the site.

Usage:
  scrape_humulos.py dmc          # Digital Monster Color, Ver.1-5
  scrape_humulos.py penc         # Digimon Pendulum Color
  scrape_humulos.py dmc --download-animations
"""

from __future__ import annotations

import argparse
import json
import re
import sys
import time
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / "data/sources/humulos"
RAW = OUT / "raw"
ANIMS = ROOT / "data/animations"
DOT = "https://humulos.com/digimon/images/dot"

PAGES = {
    "dmc": {"url": "https://humulos.com/digimon/dmc/", "device": "15", "label": "Digital Monster Color"},
    "penc": {"url": "https://humulos.com/digimon/penc/", "device": "16", "label": "Digimon Pendulum Color"},
}

UA = "Mozilla/5.0 (compatible; digiadv-db-builder/1.0)"


def fetch(url: str, cache: Path, refresh: bool = False) -> str:
    cache.parent.mkdir(parents=True, exist_ok=True)
    if cache.exists() and not refresh:
        return cache.read_text(encoding="utf-8", errors="replace")
    req = urllib.request.Request(url, headers={"User-Agent": UA})
    with urllib.request.urlopen(req, timeout=45) as resp:
        body = resp.read().decode("utf-8", errors="replace")
    cache.write_text(body, encoding="utf-8")
    return body


def strip_html(fragment: str) -> str:
    text = re.sub(r"<br\s*/?>", "\n", fragment)
    text = re.sub(r"<[^>]+>", "\n", text)
    text = re.sub(r"[ \t]+", " ", text)
    text = re.sub(r"\n\s*\n+", "\n", text)
    return text.strip()


STAGE_BY_COLUMN = {
    "baby": 1,
    "babyII": 2,
    "child": 3,
    "adult": 4,
    "perfect": 5,
    "ultimate": 6,
    "super": 7,
}

# The site writes the same row tag two ways — `class="row" id="bota"` and
# `id="koro" class="row left20"` — so attribute order must not be assumed.
# Only real species rows carry an id; inner requirement rows use class="row"
# with no id, and treating them as block boundaries truncated every species
# block after the first one.
TOKEN = re.compile(
    r'<div class="([a-zA-Z]+) column'
    r'|<div ((?=[^>]*class="row)(?=[^>]*id=")[^>]*)>'
)


def parse_chart(page_html: str, page_key: str) -> list[dict]:
    """Walk the markup once, tracking the current stage column."""
    rows: list[dict] = []
    stage: int | None = None
    tokens = list(TOKEN.finditer(page_html))
    for idx, tok in enumerate(tokens):
        column, attrs = tok.group(1), tok.group(2)
        if column:
            stage = STAGE_BY_COLUMN.get(column)
            continue
        if not attrs or 'class="row' not in attrs:
            continue
        row_id = re.search(r'id="([^"]+)"', attrs)
        if not row_id:
            continue
        row_key = row_id.group(1)
        end = tokens[idx + 1].start() if idx + 1 < len(tokens) else len(page_html)
        block = page_html[tok.start():end]

        # Requirement icons carry their own title ("Care Mistakes", "Training"),
        # so the species name must come from the sprite image specifically.
        name = re.search(r'<img[^>]*class="dot artswitch[^"]*"[^>]*title="([^"]+)"', block)
        if not name:
            name = re.search(r'<img[^>]*class="dot artswitch[^"]*"[^>]*alt="([^"]+)"', block)
        frames = re.findall(r'data-src="([^"]+)"', block)
        call = re.search(
            r"digimonDetailsUnified\('([^']+)','([^']*)','([^']*)'\)", block
        )
        if not (name and call):
            continue
        # Legend and FAQ blocks reuse class="row" with an id, so a block that
        # spans into the next species would otherwise surface entries like
        # "Care Mistakes" as if they were Digimon. Real species rows always
        # contain the sprite animation container.
        if 'class="spriteAnimation"' not in block:
            continue
        anims = [f"https:{f}" if f.startswith("//") else f for f in frames if f.endswith(".gif")]

        # The card URL must belong to THIS row. Some rows (locked slots) carry no
        # onClick of their own, so a block-boundary parse would otherwise borrow
        # the next row's card and pair one species' name with another's data —
        # that is how "Shakamon" ended up with Erlangmon's card. The sprite file
        # name carries the row's real key, so the two must agree.
        sprite_key = None
        for frame in frames:
            if "/frame2/" in frame:
                continue
            match = re.search(r'/([A-Za-z0-9_-]+)\.gif$', frame)
            if match:
                sprite_key = match.group(1)
                break
        if sprite_key and call.group(1) != sprite_key:
            rows.append({
                "key": sprite_key,
                "name": name.group(1),
                "device": PAGES[page_key]["device"],
                "version": "",
                "stageFromColumn": stage,
                "animations": anims,
                "chartPage": page_key,
                "cardMissing": True,
            })
            continue

        rows.append(
            {
                "key": call.group(1),
                "name": name.group(1),
                "device": call.group(2) or PAGES[page_key]["device"],
                "version": call.group(3),
                "stageFromColumn": stage,
                "animations": anims,
                "chartPage": page_key,
            }
        )
    # A species appears once per chart; identical keys across charts stay distinct
    # by version so the evolution graph can be rebuilt per device version.
    seen = set()
    unique = []
    for row in rows:
        sig = (row["key"], row["device"], row["version"])
        if sig in seen:
            continue
        seen.add(sig)
        unique.append(row)
    return unique


# The /list/ pages are the authoritative rosters: one row per species with its
# level, attribute, power and the device version it belongs to. They are far more
# reliable than inferring a roster from the chart markup, which groups species by
# stage columns and hides locked slots.
LIST_ROW = re.compile(
    r'<tr attribute="([^"]*)" stage="([^"]*)"(?: activity="([^"]*)")? class="digimon_row[^"]*" '
    r'onClick="digimonDetailsUnified\(\'([^\']+)\',(\d+)(?:,\'([^\']*)\')?\)">(.*?)</tr>',
    re.S,
)


def parse_list(page_html: str) -> list[dict]:
    rows = []
    for attr, stage, _activity, key, device, version, body in LIST_ROW.findall(page_html):
        name = re.search(r'class="list_name">([^<]+)<', body)
        number = re.search(r'class="list_number">([^<]*)<', body)
        level = re.search(r'class="list_level">([^<]*)<', body)
        power = None
        for cls, value in re.findall(r'<td[^>]*class="([^"]*)"[^>]*>([^<]*)</td>', body):
            if cls == "list_attribute" and value.strip().isdigit():
                power = int(value.strip())
        # The release label ties a species to the device version it ships on, and
        # therefore to that version's Digitama.
        release = re.search(r'class="list_egg1">([^<]*)<', body)
        rows.append(
            {
                "key": key,
                "device": device,
                "version": version,
                "name": name.group(1).strip() if name else None,
                "stageRoman": stage,
                "level": level.group(1).strip() if level else None,
                "attribute": attr or None,
                "number": number.group(1).strip() if number else None,
                "release": release.group(1).strip() if release else "",
                "power": power,
            }
        )
    return [r for r in rows if r["name"]]


def parse_details(html: str) -> dict:
    """Extract stage, attribute, stats and evolution edges from a species card."""
    text = strip_html(html)
    lines = [ln.strip() for ln in text.split("\n") if ln.strip()]

    m_stage = re.search(r'class="text_center"><div>\s*(Stage[^<]*)</div>', html)
    stage = (" ".join(m_stage.group(1).split()) if m_stage
             else next((ln for ln in lines if ln.startswith("Stage ")), None))
    attribute = None
    for candidate in ("Vaccine", "Virus", "Data", "Free", "Unknown"):
        if candidate in lines[:8]:
            attribute = candidate
            break

    # Read the label/value divs directly. The earlier line-based scan shifted
    # values whenever a label had no inline value: Tsunomon ended up with
    # power = "Min Weight: 10".
    stat_map = {
        "Power": "power",
        "Min Weight": "minWeight",
        "Sleep Time": "sleepTime",
        "Heal Doses": "healDoses",
        "Energy (DP)": "dp",
        "DP": "dp",
        "Hunger Loss": "hungerLoss",
        "Strength Loss": "strengthLoss",
        "Hunger / Strength Loss": "hungerLoss",
    }
    stats: dict[str, str] = {}
    for label, value in re.findall(r"<div>([A-Za-z() /]+):\s*([^<]*)</div>", html):
        key = stat_map.get(label.strip())
        value = value.strip()
        if key and value and key not in stats:
            stats[key] = value


    def edges(section: str) -> list[dict]:
        i = html.find(section)
        if i < 0:
            return []
        tail = html[i:]
        out = []
        # Each edge: header with the name, then either a p.deets or a ul.deetsList.
        for m in re.finditer(
            r'<div class="evolutions"[^>]*>.*?<h3 class="names">([^<]+)</h3>(.*?)(?=<div class="evolutions"|</div>\s*</div>\s*</div>|$)',
            tail,
            re.S,
        ):
            name = m.group(1).strip()
            body = m.group(2)
            single = re.search(r'<p class="deets">(.*?)</p>', body, re.S)
            multi = re.findall(r"<li>(.*?)</li>", body, re.S)
            if multi:
                options = [strip_html(li) for li in multi]
            elif single:
                options = [strip_html(single.group(1))]
            else:
                options = []
            out.append({"to": name, "options": [o for o in options if o]})
        return out

    return {
        "stageText": stage,
        "attribute": attribute,
        "stats": {k: v for k, v in stats.items() if v},
        "evolvesTo": edges("Evolves To"),
        "evolvesFrom": edges("Evolves From"),
    }


def scrape(page_key: str, refresh: bool, download_animations: bool) -> dict:
    page = PAGES[page_key]
    # Roster first: /list/ is authoritative for who exists on the device.
    raw_list = RAW / f"{page_key}-list.html"
    list_html = fetch(page["url"] + "list/", raw_list, refresh)
    roster = parse_list(list_html)
    print(f"{page_key}: {len(roster)} roster rows from /list/")

    raw_page = RAW / f"{page_key}.html"
    html = fetch(page["url"], raw_page, refresh)
    # Each version's chart carries its Digitama with a display name, e.g.
    # "Celestial Walker Digitama". The egg has no detail card, so the name and the
    # version it belongs to are all the site gives us.
    digitamas = {}
    digitama_gifs = {}
    for part in re.split(r'<div id="([a-z0-9]+)_anchor"', html)[1:]:
        pass
    parts = re.split(r'<div id="([a-z0-9]+)_anchor"', html)
    for i in range(1, len(parts), 2):
        anchor, body = parts[i], parts[i + 1]
        src = re.search(r'src="([^"]*digitama[^"]*\.gif)"', body)
        if src:
            digitama_gifs[anchor] = ("https:" + src.group(1)) if src.group(1).startswith("//") else src.group(1)
        title = re.search(r'digitama[^"]*"\s+title="([^"]+)"', body)
        if title:
            # Titles come as "Ver.1 Digitama Digitama"; strip every trailing token.
            name = re.sub(r"(\s*Digitama)+$", "", title.group(1)).strip()
            digitamas[anchor] = (name + " Digitama") if name else "Digitama"
    rows = parse_chart(html, page_key)
    print(f"{page_key}: {len(rows)} chart rows")
    roster_by_sig = {(r["key"], r["device"], r["version"]) for r in roster}
    chart_only = [r for r in rows if (r["key"], r["device"], r["version"]) not in roster_by_sig]
    if chart_only:
        print(f"  note: {len(chart_only)} chart rows are not in the /list/ roster")

    # Cards must be fetched with the ROSTER's device/version, not the chart row's:
    # the chart row often carries a different version, and the endpoint answers
    # with an empty card when they disagree (that is how Aegiomon ended up with
    # no power and no evolutions). Charts are now used only for animations.
    anim_by_key = {(r["key"], r["device"]): r["animations"] for r in rows}
    # Straight from the charts, a roster row often carries a different key than
    # the chart row that has the sprites (locked slots borrow their neighbour's
    # link). Matching by display name recovers those instead of losing them.
    anim_by_name = {}
    for r in rows:
        if r["animations"] and r["name"] not in anim_by_name:
            anim_by_name[r["name"]] = r["animations"]
    species_rows = []
    for row in roster:
        entry = dict(row)
        entry["animations"] = (anim_by_key.get((row["key"], row["device"]))
                               or anim_by_name.get(row["name"], []))
        entry.setdefault("chartPage", page_key)
        species_rows.append(entry)
    print(f"  building detail cards from the roster: {len(species_rows)}")

    for n, row in enumerate(species_rows, 1):
        cache = RAW / f"details_{row['device']}_{row['key']}_{row['version'] or 'x'}.html"
        url = (
            "https://humulos.com/digimon/php/details.php"
            f"?digimon={row['key']}&device={row['device']}&version={row['version']}"
        )
        try:
            detail_html = fetch(url, cache, refresh)
        except Exception as exc:  # noqa: BLE001 - a single miss must not kill the run
            print(f"  ! {row['key']}: {exc}")
            row["details"] = None
            continue
        row["details"] = parse_details(detail_html)
        # A card that came back blank is either wrong (cached from an earlier run
        # with a mismatched version) or genuinely empty. Refetch once to tell the
        # two apart instead of trusting a stale blank forever.
        if not row["details"].get("stageText") and cache.exists():
            try:
                detail_html = fetch(url, cache, refresh=True)
                row["details"] = parse_details(detail_html)
                row["refetched"] = True
            except Exception:  # noqa: BLE001
                pass
        row["cardEmpty"] = not row["details"].get("stageText")
        row["cardMissing"] = False
        row["cardSource"] = "roster"
        if n % 10 == 0:
            print(f"  details {n}/{len(species_rows)}")
        time.sleep(0.2)

    if download_animations:
        for row in species_rows:
            dest = ANIMS / page_key / row["key"]
            dest.mkdir(parents=True, exist_ok=True)
            for i, anim in enumerate(row["animations"]):
                target = dest / f"frame{i}.gif"
                if target.exists():
                    continue
                try:
                    req = urllib.request.Request(anim, headers={"User-Agent": UA})
                    with urllib.request.urlopen(req, timeout=30) as resp:
                        target.write_bytes(resp.read())
                except Exception as exc:  # noqa: BLE001
                    print(f"  ! animation {row['key']}#{i}: {exc}")
                time.sleep(0.15)

            # humulos keeps the SECOND frame as a separate file under frame2/, so a
            # page that lists only the base animation downloads as a one-frame asset.
            # Without this, 25 species came out static — the line forms, the
            # Pendulum stragglers and (correctly) the eggs.
            if len([t for t in (dest / "frame0.gif", dest / "frame1.gif") if t.exists()]) < 2:
                base = f"{DOT}/{page_key}/{row['key']}.gif"
                second = f"{DOT}/{page_key}/frame2/{row['key']}.gif"
                for src, target in ((base, dest / "frame0.gif"), (second, dest / "frame1.gif")):
                    if target.exists():
                        continue
                    try:
                        req = urllib.request.Request(src, headers={"User-Agent": UA})
                        with urllib.request.urlopen(req, timeout=30) as resp:
                            target.write_bytes(resp.read())
                    except Exception:  # noqa: BLE001
                        pass    # not every species has a second frame
                    time.sleep(0.15)
        print(f"animations under {ANIMS.relative_to(ROOT)}")

    return {
        "page": page_key,
        "label": page["label"],
        "source": page["url"],
        "device": page["device"],
        "roster": roster,
        "rosterSource": page["url"] + "list/",
        "digitamas": digitamas,
        "digitamaGifs": digitama_gifs,
        "species": species_rows,
    }


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("page", choices=sorted(PAGES) + ["all"], default="dmc", nargs="?")
    ap.add_argument("--refresh", action="store_true")
    ap.add_argument("--download-animations", action="store_true")
    args = ap.parse_args()

    keys = sorted(PAGES) if args.page == "all" else [args.page]
    for key in keys:
        payload = scrape(key, args.refresh, args.download_animations)
        out = OUT / f"{key}.json"
        out.write_text(json.dumps(payload, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
        edges = sum(len(r["details"]["evolvesTo"]) for r in payload["species"] if r.get("details"))
        with_req = sum(
            1
            for r in payload["species"]
            if r.get("details")
            for e in r["details"]["evolvesTo"]
            if e["options"] and e["options"] != ["No requirements"]
        )
        print(f"wrote {out.relative_to(ROOT)}: {len(payload['species'])} species, {edges} edges, {with_req} with requirements")
    return 0


if __name__ == "__main__":
    sys.exit(main())
