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


def condition_text(slot: dict) -> str:
    """Turn one product's requirement set into one readable sentence."""
    parsed = slot.get("requirementsParsed") or {}

    def describe(allf: dict) -> list[str]:
        parts = []
        # "winRatioChance" only says the card rolls a win ratio; when the minimum is
        # also parsed, "80%+ win" says the same thing and reads better alone.
        has_win_min = "winRatioMinPercent" in (allf or {})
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
                if not has_win_min:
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

    # Alternatives are joined, not stacked: "anyOf" means either set works, and two
    # bare lines under one egg read as if both were required at once.
    alternatives: list[str] = []
    for cand in [parsed] + (parsed.get("anyOf") or []):
        pieces: list[str] = []
        if cand.get("jogress"):
            pieces.append("jogress with " + str(cand["jogress"]))
        parts = describe(cand.get("all") or {})
        if parts:
            pieces.append(", ".join(parts))
        if cand.get("unparsed"):
            pieces.append(" ".join(str(u) for u in cand["unparsed"]))
        if pieces:
            alternatives.append(" or ".join(pieces))
    if len(alternatives) > 1:
        return " or ".join(alternatives)
    return alternatives[0] if alternatives else ""


def egg_label(product: str) -> str:
    """Which Digitama the requirement set belongs to, in plain words.

    The owner asked for no line and no source on the card: what matters is that the
    same species may need different things depending on the egg it was raised from.
    """
    if product == "dmc":
        return "Ver.1-5 Digitama"
    if product == "penc":
        return "Pendulum Digitama"
    if product == "digiad-line":
        return "Digi-Egg"
    if product.startswith("curated"):
        return "CWaC/ASeC Digitama"
    if product.endswith(":digitama"):
        return "Digitama"
    return "any Digitama"


def edge_lines(target: str, by_product: dict) -> list[str]:
    lines = [f"> {target}"[:WIDTH]]
    printed = False
    for product, slot in by_product.items():
        body = condition_text(slot) or "no requirements"
        printed = True
        lines += wrap(f"{egg_label(product)}: {body}", indent="  ")
    if not printed:
        lines.append("  no requirements")
    return lines


def main() -> int:
    db = json.loads(DB.read_text(encoding="utf-8"))
    OUT.mkdir(parents=True, exist_ok=True)
    for stale in OUT.glob("*.txt"):
        stale.unlink()

    species = db["species"]
    name_of = {rec["name"]: rec for rec in species}

    # Reverse index: who evolves into this species, with that edge's own requirements.
    comes_from: dict[str, list[tuple[str, dict]]] = {rec["name"]: [] for rec in species}
    for rec in species:
        for edge in rec.get("evolutions", []):
            target = edge.get("to")
            if target in comes_from:
                comes_from[target].append((rec["name"], edge.get("byProduct") or {}))

    written = 0
    for rec in species:
        lines: list[str] = []
        lines.append(rec["name"][:WIDTH])
        lines += wrap(f"{rec.get('stageName') or '?'} | {rec.get('attribute') or '?'}")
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

        sources = comes_from.get(rec["name"], [])
        lines.append("")
        lines.append("-- evolves from --")
        if not sources:
            lines.append("(none recorded)")
        else:
            for from_name, by_product in sorted(sources):
                lines += edge_lines(from_name, by_product)

        lines.append("")
        lines.append("-- evolves to --")
        if not rec["evolutions"]:
            lines.append("(none recorded)")
        for edge in rec["evolutions"][:12]:
            lines += edge_lines(edge["to"], edge.get("byProduct") or {})
        if len(rec["evolutions"]) > 12:
            lines.append(f"... {len(rec['evolutions']) - 12} more")

        target = OUT / f"{slug(rec['name'])}.txt"
        target.write_text("\n".join(lines) + "\n", encoding="utf-8")
        written += 1

    total = sum(p.stat().st_size for p in OUT.glob("*.txt"))
    print(f"wrote {written} reference sheets, {total/1024:.0f} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main())
