#!/usr/bin/env python3
"""Can a pet on a given Digitama advance at all?

The Garurumon bug was one instance of a shape: a form whose only rows into the next
stage are not available to the egg the pet came from. The symptom on the device is an
EVOLUTION card that lists branches and marks all of them "not on your Digitama" (or
lists only Jogress routes), so the pet can never change form again.

This audit walks every species on every egg it can actually be reached on and asks
whether at least one automatic row into the next stage is allowed there. A form that
can be reached but has no allowed route is reported: either a missing source branch or
a scope that closed too far.
"""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
HEADER = ROOT / "reconstructed/include/digiadv_evolutions.h"
CATALOG = ROOT / "reconstructed/include/digiadv_species_catalog.h"

EGG_NAMES = [
    "Ver.1 Digitama", "Ver.2 Digitama", "Ver.3 Digitama", "Ver.4 Digitama",
    "Ver.5 Digitama", "Nature Spirits Digitama", "Deep Savers Digitama",
    "Nightmare Soldiers Digitama", "Metal Empire Digitama", "Wind Guardians Digitama",
    "Virus Busters Digitama", "Celestial Walker Digitama", "Astral Sentinel Digitama",
    "Saiyu Warriors Digitama", "Toho Braves Digitama",
]
BLOCKED = 1 << 7
JOGROW = 1 << 10


def dual_stage() -> dict[str, tuple[int, int]]:
    out = {}
    text = HEADER.read_text()
    for m in re.finditer(r'\{"([^"]+)", (\d+), (\d+)\},', text.split("kDualStageSpecies")[1]):
        out[m.group(1)] = (int(m.group(2)), int(m.group(3)))
    return out


def stage_of() -> dict[str, int]:
    out = {}
    for name, stage in re.findall(r'\{"([^"]+)",\s*(\d+)', CATALOG.read_text()):
        out.setdefault(name, int(stage))
    return out


def rows() -> list[dict]:
    out = []
    for m in re.finditer(r'\{"([^"]+)", "([^"]+)", (\d+), ([^}]+)\}', HEADER.read_text()):
        nums = [int(x) for x in m.group(4).split(",")]
        out.append({"from": m.group(1), "to": m.group(2), "flags": int(m.group(3)),
                    "eggs": nums[20]})
    return out


def egg_allows(eggs: int, egg: int) -> bool:
    if eggs == 0:
        return True
    if eggs & 0x80:
        return egg == (eggs & 0x7F)
    return egg < 5 if eggs == 1 else 5 <= egg < 15


def main() -> int:
    stages = stage_of()
    dual = dual_stage()

    def stage_for(name: str, egg: int) -> int | None:
        if name in dual:
            return dual[name][0] if egg < 5 else dual[name][1]
        return stages.get(name)
    table = rows()
    by_from: dict[str, list[dict]] = {}
    for r in table:
        by_from.setdefault(r["from"], []).append(r)

    # Which (form, egg) pairs a pet can actually stand in.
    reachable: set[tuple[str, int]] = set()
    for egg in range(len(EGG_NAMES)):
        # Only this Digitama's own line: seeding every egg made every Baby look
        # reachable from every egg and buried the real gaps under noise.
        seen = {EGG_NAMES[egg]}
        frontier = list(seen)
        while frontier:
            current = frontier.pop()
            for r in by_from.get(current, []):
                if r["flags"] & (BLOCKED | JOGROW):
                    continue
                if not egg_allows(r["eggs"], egg):
                    continue
                if r["to"] not in seen:
                    seen.add(r["to"])
                    frontier.append(r["to"])
        for name in seen:
            reachable.add((name, egg))

    stuck: list[tuple[str, int]] = []
    for (name, egg) in sorted(reachable):
        stage = stage_for(name, egg)
        if stage is None or stage == 0 or stage >= 6:
            continue
        next_stage = stage + 1
        automatic = [r for r in by_from.get(name, [])
                     if stage_for(r["to"], egg) == next_stage
                     and not (r["flags"] & (BLOCKED | JOGROW))
                     and egg_allows(r["eggs"], egg)]
        if not automatic:
            stuck.append((name, egg))

    print(f"forms x eggs a pet can stand in: {len(reachable)}")
    print(f"of those with no automatic route forward: {len(stuck)}")
    for name, egg in stuck[:60]:
        print(f"  {name} on {EGG_NAMES[egg]}")
    return 1 if stuck else 0


if __name__ == "__main__":
    raise SystemExit(main())
