#!/usr/bin/env python3
"""Render a per-species reference sheet for the device's catalogue screen.

The firmware cannot hold the whole database, and the detail the owner wants — every
evolution with its condition text, Jogress partners, stats — is prose. So each
species becomes a small wrapped text file that the app reads from the SD card, the
same way it already reads sprites.

Output: data/ref/<slug>.txt, wrapped to the 240 px screen (38 columns).
Copy the folder to the SD card as /DigiADV/ref/.
"""

from __future__ import annotations

import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
DB = ROOT / "data/digimon-db.json"
OUT = ROOT / "data/ref"
WIDTH = 38


def slug(name: str) -> str:
    return re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")


def wrap(text: str, width: int = WIDTH, indent: str = "") -> list[str]:
    words = text.split()
    lines: list[str] = []
    current = ""
    for word in words:
        candidate = f"{current} {word}".strip()
        if len(candidate) + len(indent) <= width:
            current = candidate
        else:
            if current:
                lines.append(indent + current)
            current = word
    if current:
        lines.append(indent + current)
    return lines or [indent.rstrip()]


def condition_lines(slot: dict) -> list[str]:
    """Turn one product's requirement set into readable lines."""
    parsed = slot.get("requirementsParsed") or {}
    lines: list[str] = []

    def describe(allf: dict) -> list[str]:
        parts = []
        for field, value in (allf or {}).items():
            if isinstance(value, list) and len(value) == 2:
                low, high = value
                span = f"{low}+" if high >= 999 else (f"{low}" if low == high else f"{low}-{high}")
                label = {
                    "careMistakes": "care mistakes",
                    "trainingCount": "training",
                    "overfeedCount": "overfeed",
                    "sleepDisturbances": "sleep disturbance",
                    "currentStageBattles": "battles",
                    "conditionHearts": "condition hearts",
                    "effortHearts": "effort hearts",
                }.get(field, field)
                parts.append(f"{label} {span}")
            elif field == "winRatioChance":
                parts.append("win ratio roll")
            elif field == "winRatioMinPercent":
                parts.append(f"{value}%+ win")
            elif field in ("slotUnlocked", "slotNotUnlocked"):
                continue
            elif field == "modeChange":
                parts.append("mode change")
            elif field == "questModeArea":
                # Quest mode is excluded from this build, so the device's own stand-in is
                # used: the count of online battles against real players, which is exactly
                # what the evolution rules test (link_min/link_max). Printing the quest
                # area name would point at a mode the app does not have.
                parts.append("online battles 20+")
            elif field == "questModeAs":
                continue
        return parts

    for cand in [parsed] + (parsed.get("anyOf") or []):
        if cand.get("jogress"):
            lines += wrap("jogress with " + str(cand["jogress"]))
        allf = cand.get("all") or {}
        parts = describe(allf)
        if parts:
            lines += wrap(", ".join(parts))
        if cand.get("unparsed"):
            lines += wrap(" ".join(str(u) for u in cand["unparsed"]))
    return lines


def main() -> int:
    db = json.loads(DB.read_text(encoding="utf-8"))
    OUT.mkdir(parents=True, exist_ok=True)
    for stale in OUT.glob("*.txt"):
        stale.unlink()

    written = 0
    for rec in db["species"]:
        lines: list[str] = []
        lines.append(rec["name"][:WIDTH])
        meta = f"{rec.get('stageName') or '?'} | {rec.get('attribute') or '?'}"
        lines += wrap(meta)
        power = None
        for entry in rec["records"].get("roster") or []:
            if entry.get("power") is not None:
                power = entry["power"]
                break
        derived = (rec["records"].get("derivedPower") or {}).get("value")
        if power is not None:
            lines.append(f"power {power}")
        elif derived is not None:
            lines.append(f"power {derived} (derived)")
        lines.append("")
        lines.append("-- evolves to --")
        if not rec["evolutions"]:
            lines.append("(none recorded)")

        for edge in rec["evolutions"][:12]:
            lines.append(f"> {edge['to']}"[:WIDTH])
            for product, slot in edge["byProduct"].items():
                tag = {
                    "dmc": "DMC",
                    "penc": "PEN",
                    "digiad-line": "DEV",
                }.get(product, product[:3].upper())
                body = condition_lines(slot)
                if not body:
                    body = ["no requirements"]
                # One product per line header, its conditions below it: mixing the
                # tag into the wrapped text produced lines that broke mid-phrase.
                lines.append(f"  {tag}:")
                for item in body:
                    lines += wrap(item, indent="    ")
        if len(rec["evolutions"]) > 12:
            lines.append(f"... {len(rec['evolutions']) - 12} more")
        lines.append("")
        lines.append("-- line --")
        lines += wrap(rec.get("line") or "roster")
        sources = [s for s in rec["sources"] if "roster" not in s]
        if sources:
            lines.append("")
            lines.append("-- sources --")
            lines += wrap(", ".join(sources))

        target = OUT / f"{slug(rec['name'])}.txt"
        target.write_text("\n".join(lines) + "\n", encoding="utf-8")
        written += 1

    total = sum(p.stat().st_size for p in OUT.glob("*.txt"))
    print(f"wrote {written} reference sheets, {total/1024:.0f} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
