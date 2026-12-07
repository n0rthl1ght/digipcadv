#!/usr/bin/env python3
"""Can an ordinary player actually reach every evolution branch?

`audit_evolutions.py` checks the data for internal consistency and
`branch_conditions_test` proves each condition is *evaluated*. Neither answers the
owner's question: given the game's own resources — the DP a life can spend and the
staged timers — is the branch reachable by a player, or does it
sit behind a budget that cannot exist?

Each edge is judged against the hard limits:

* trainings  : no cumulative cap; energy is spent per attempt and restored by sleep,
               so the count is limited by time/energy pacing, not a fixed meter.
* battles    : each battle costs DP; DP is only reachable if a win pays back at
               least its cost, otherwise a life has a fixed budget.
* condition  : hearts equal care mistakes, capped at 4.
* effort     : hearts are (trainings + battles) / 10, capped at 4.
* overfeed   : the field is 8 bits.
* link       : needs a second device — a documented exception, reported apart.
"""
from __future__ import annotations

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
HEADER = ROOT / "reconstructed/include/digiadv_evolutions.h"
CATALOG = ROOT / "reconstructed/include/digiadv_species_catalog.h"

# Read from the model, so this audit cannot drift away from the game it describes.
SOURCE = ROOT / "reconstructed/src/digiadv_local.cpp"
_header = SOURCE.read_text()
DP_START = int(re.search(r"std::uint16_t dp = (\d+);",
                         (ROOT / "reconstructed/include/digiadv_local.h").read_text()).group(1))
DP_WIN_REWARD = int(re.search(r"constexpr std::uint16_t kDpPerWin = (\d+);", _header).group(1))


def stage_of() -> dict[str, int]:
    text = CATALOG.read_text()
    out = {}
    for name, stage in re.findall(r'\{"([^"]+)",\s*(\d+)', text):
        out.setdefault(name, int(stage))
    return out


def rules():
    text = HEADER.read_text()
    for m in re.finditer(r'\{"([^"]+)", "([^"]+)", (\d+), ([^}]+)\}', text):
        frm, to, flags = m.group(1), m.group(2), int(m.group(3))
        nums = [int(x) for x in m.group(4).split(",")]
        yield {
            "from": frm, "to": to, "flags": flags,
            "care": nums[0:2], "train": nums[2:4], "battle": nums[4:6],
            "disturb": nums[6:8], "overfeed": nums[8:10], "link": nums[10:12],
            "condition": nums[12:14], "effort": nums[14:16], "win": nums[16],
            "slot": (nums[17], nums[18]),
        }


FLAG = {"care": 1 << 0, "train": 1 << 1, "battle": 1 << 2, "disturb": 1 << 3,
        "condition": 1 << 4, "effort": 1 << 5, "win": 1 << 6, "blocked": 1 << 7,
        "overfeed": 1 << 8, "link": 1 << 9}


def main() -> int:
    stages = stage_of()
    rows = list(rules())
    unreachable: list[tuple[str, str, str]] = []
    needs_second_device: list[tuple[str, str]] = []
    reachable = 0
    for r in rows:
        f = r["flags"]
        if f & FLAG["blocked"]:
            unreachable.append((r["from"], r["to"], "marked blocked"))
            continue
        stage = stages.get(r["from"])
        problems = []
        if f & FLAG["battle"]:
            budget = DP_START if DP_WIN_REWARD <= 1 else 10 ** 6
            if r["battle"][0] > budget:
                problems.append(f"needs {r['battle'][0]} battles, DP budget {budget}")
        if f & FLAG["condition"] and r["condition"][0] > 4:
            problems.append(f"needs {r['condition'][0]} condition hearts, cap 4")
        if f & FLAG["effort"] and r["effort"][0] > 4:
            problems.append(f"needs {r['effort'][0]} effort hearts, cap 4")
        if f & FLAG["overfeed"] and r["overfeed"][0] > 255:
            problems.append(f"needs {r['overfeed'][0]} overfeeds, field is 8 bits")
        if f & FLAG["link"] and r["link"][0] > 0:
            needs_second_device.append((r["from"], r["to"]))
            continue
        if problems:
            unreachable.append((r["from"], r["to"], "; ".join(problems)))
        else:
            reachable += 1

    # --- graph reachability ------------------------------------------------
    # An edge is only reachable if its `from` form can be reached at all. Bounds
    # alone say nothing about that: a perfect condition on a species nobody can
    # evolve into is decoration.
    # Roots are the eggs the player can pick AND the forms they hatch into; the egg
    # names themselves appear in the table as the first edge of a line.
    roots = ["Relemon", "Mokumon", "Pitchmon", "Choromon", "Bubbmon", "Fukamon",
             "Tomorimon", "Botamon", "Punimon", "Poyomon", "Yuramon", "Zurumon",
             "Nyaromon", "Nyokimon",
             "Digi-Egg", "Ver.1 Digitama", "Ver.2 Digitama", "Ver.3 Digitama",
             "Ver.4 Digitama", "Ver.5 Digitama", "Deep Savers Digitama",
             "Metal Empire Digitama", "Nature Spirits Digitama",
             "Nightmare Soldiers Digitama", "Saiyu Warriors Digitama",
             "Toho Braves Digitama", "Virus Busters Digitama",
             "Wind Guardians Digitama", "Astral Sentinel Digitama",
             "Celestial Walker Digitama"]
    by_from: dict[str, list[dict]] = {}
    for r in rows:
        by_from.setdefault(r["from"], []).append(r)
    seen = set(roots)
    frontier = list(roots)
    while frontier:
        current = frontier.pop()
        for r in by_from.get(current, []):
            f = r["flags"]
            if f & FLAG["blocked"]:
                continue
            if r["to"] not in seen:
                seen.add(r["to"])
                frontier.append(r["to"])
    forms = {r["from"] for r in rows} | {r["to"] for r in rows}
    stranded_forms = sorted(f for f in forms if f not in seen)
    stranded_edges = [(r["from"], r["to"]) for r in rows
                      if r["from"] not in seen or r["to"] not in seen]
    print(f"forms in the table: {len(forms)}  reachable from an egg: {len(seen & forms)}")
    print(f"stranded forms (no path from any egg): {len(stranded_forms)}")
    if stranded_forms:
        print("  " + ", ".join(stranded_forms))
    print(f"edges whose from or to is stranded: {len(stranded_edges)}")

    print(f"rules: {len(rows)}  reachable by one player: {reachable}")
    print(f"needs a second device (documented exception): {len(needs_second_device)}")
    print(f"unreachable for a budget reason: {len(unreachable)}")
    for frm, to, why in unreachable[:20]:
        print(f"  {frm} -> {to}: {why}")
    return 1 if unreachable else 0


if __name__ == "__main__":
    raise SystemExit(main())
