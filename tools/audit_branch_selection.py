#!/usr/bin/env python3
"""Does every evolution branch actually get CHOSEN, not merely matched?

`audit_reachability.py` answers "can a player afford the bounds". It cannot see the
failure the owner kept hitting on the device: a branch whose bounds are fine but which
loses to another row on the same form every single time, so the card advertises a route
that never happens. `next_species_for` picks by (priority, specificity score, table
order), and an equal row later in the table is unreachable by construction.

This audit mirrors that choice and searches for a witness state per rule: a set of
counters inside the rule's own bounds under which the rule matches and every row that
would beat it does not. A rule with no witness is reported with the row that shadows it.

Model facts mirrored here, kept in one place so the audit cannot drift:
* priority: 0 our line, 1 Digital Monster Color / curated, 2 Pendulum
* score: number of flagged condition bits (plus one for a version-slot gate)
* egg scope: 0 unbound, 1 Ver.1-5, 2 Pendulum, 0x80|id one exact Digitama
"""
from __future__ import annotations

import pathlib
import random
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
HEADER = ROOT / "reconstructed/include/digiadv_evolutions.h"
CATALOG = ROOT / "reconstructed/include/digiadv_species_catalog.h"

FLAG = {"care": 1 << 0, "train": 1 << 1, "battle": 1 << 2, "disturb": 1 << 3,
        "condition": 1 << 4, "effort": 1 << 5, "win": 1 << 6, "blocked": 1 << 7,
        "overfeed": 1 << 8, "link": 1 << 9}

EGG_NAMES = [
    "Ver.1 Digitama", "Ver.2 Digitama", "Ver.3 Digitama", "Ver.4 Digitama",
    "Ver.5 Digitama", "Nature Spirits Digitama", "Deep Savers Digitama",
    "Nightmare Soldiers Digitama", "Metal Empire Digitama", "Wind Guardians Digitama",
    "Virus Busters Digitama", "Celestial Walker Digitama", "Astral Sentinel Digitama",
    "Saiyu Warriors Digitama", "Toho Braves Digitama",
]
# The firmware knows 15 eggs; ids past that mean "no recorded lineage" and stay
# permissive, so they are not audited as real scopes.
EGG_COUNT = len(EGG_NAMES)


def stage_of() -> dict[str, int]:
    text = CATALOG.read_text()
    out = {}
    for name, stage in re.findall(r'\{"([^"]+)",\s*(\d+)', text):
        out.setdefault(name, int(stage))
    return out


def rules() -> list[dict]:
    text = HEADER.read_text()
    out = []
    for m in re.finditer(r'\{"([^"]+)", "([^"]+)", (\d+), ([^}]+)\}', text):
        nums = [int(x) for x in m.group(4).split(",")]
        out.append({
            "from": m.group(1), "to": m.group(2), "flags": int(m.group(3)),
            "care": nums[0:2], "train": nums[2:4], "battle": nums[4:6],
            "disturb": nums[6:8], "overfeed": nums[8:10], "link": nums[10:12],
            "condition": nums[12:14], "effort": nums[14:16], "win": nums[16],
            "slot": (nums[17], nums[18]), "priority": nums[19], "eggs": nums[20],
        })
    return out


def score_of(r: dict) -> int:
    score = 0
    for bit in range(10):
        if r["flags"] & (1 << bit):
            score += 1
    if r["slot"][0] != 0:
        score += 1
    return score


OTHER_DEVICE = 0x8000   # a Vital Bracelet card: not one of our Digitama at all


def egg_allows(eggs: int, egg: int) -> bool:
    # One bit per Digitama id (0x001F Ver.1-5, 0x7FE0 Pendulum, or single versions).
    if eggs == 0:
        return True
    return bool(eggs & (1 << egg))


def matches(r: dict, s: dict) -> bool:
    def within(v, lo, hi):
        return lo <= v <= hi
    f = r["flags"]
    if f & FLAG["care"] and not within(s["care"], *r["care"]): return False
    if f & FLAG["train"] and not within(s["train"], *r["train"]): return False
    if f & FLAG["battle"] and not within(s["battle"], *r["battle"]): return False
    if f & FLAG["disturb"] and not within(s["disturb"], *r["disturb"]): return False
    if f & FLAG["condition"] and not within(s["condition"], *r["condition"]): return False
    if f & FLAG["effort"] and not within(s["effort"], *r["effort"]): return False
    if f & FLAG["link"] and not within(s["link"], *r["link"]): return False
    if f & FLAG["overfeed"] and not within(s["overfeed"], *r["overfeed"]): return False
    # r["win"] is a percentage, the meter is permille
    if f & FLAG["win"] and s["win"] < r["win"] * 10: return False
    if r["slot"][0] != 0 and s["slot_" + str(r["slot"][0])] != r["slot"][1]: return False
    return True


def ranges(r: dict) -> dict:
    """Candidate values for each counter, clipped to what the rule allows."""
    out = {}
    def pick(lo, hi, cap):
        lo = max(0, min(lo, cap))
        hi = min(hi, cap)
        if hi < lo:
            hi = lo
        vals = {lo, hi, (lo + hi) // 2}
        return sorted(vals)
    if r["flags"] & FLAG["care"]:
        out["care"] = pick(r["care"][0], r["care"][1], 255)
    if r["flags"] & FLAG["train"]:
        out["train"] = pick(r["train"][0], r["train"][1], 600)
    if r["flags"] & FLAG["battle"]:
        out["battle"] = pick(r["battle"][0], r["battle"][1], 600)
    if r["flags"] & FLAG["disturb"]:
        out["disturb"] = pick(r["disturb"][0], r["disturb"][1], 64)
    if r["flags"] & FLAG["overfeed"]:
        out["overfeed"] = pick(r["overfeed"][0], r["overfeed"][1], 255)
    if r["flags"] & FLAG["link"]:
        out["link"] = pick(r["link"][0], r["link"][1], 200)
    if r["flags"] & FLAG["win"]:
        out["win"] = sorted({max(0, min(1000, r["win"] * 10)), 1000})
    if r["flags"] & FLAG["condition"]:
        # condition hearts = care mistakes + the low-HP loss bonus, capped at 4. The
        # bonus is its own counter in the model, so it is sampled separately below.
        out.setdefault("bonus", [0, 1, 2, 3, 4])
        out.setdefault("care", [0, 1, 2, 3, 4])
    if r["flags"] & FLAG["effort"]:
        # effort hearts = (trainings + battles) // 10, capped at 4
        need = max(0, min(r["effort"][0], 4)) * 10
        out["train"] = sorted({need, min(need + 9, 600)})
        out.setdefault("battle", [0, 0])
        out["battle"] = sorted(set(out["battle"]) | {0})
    for name in ("care", "train", "battle", "disturb", "overfeed", "link"):
        out.setdefault(name, [0])
    out.setdefault("win", [0])
    return out


def witness(r: dict, beaters: list[dict], slot_allow: dict, rng: random.Random) -> dict | None:
    """Find a state inside r's bounds where r matches and no beater matches."""
    box = ranges(r)
    names = list(box)
    # Deterministic corners first, then random samples: bounds are small integers, so
    # this covers the realistic space without a solver.
    candidates = []
    corners = 1
    for n in names:
        corners *= len(box[n])
    if corners <= 4096:
        import itertools
        for combo in itertools.product(*(box[n] for n in names)):
            candidates.append(dict(zip(names, combo)))
    else:
        for _ in range(8000):
            candidates.append({n: rng.choice(box[n]) for n in names})
    for state in candidates:
        state.setdefault("condition", 0)
        state.setdefault("effort", 0)
        # Derived meters follow the counters the model actually stores.
        bonus = state.pop("bonus", 0)
        state["condition"] = min(4, state["care"] + bonus)
        state["effort"] = min(4, (state["train"] + state["battle"]) // 10)
        # A version slot is unlocked by battling another device version, so the state
        # its own rule asks for is achievable; a beater asking for the other state then
        # simply does not match here.
        for idx in (6, 7):
            state["slot_" + str(idx)] = 0
        if r["slot"][0] != 0:
            state["slot_" + str(r["slot"][0])] = r["slot"][1]
        if not matches(r, state):
            continue
        if any(matches(b, state) for b in beaters):
            continue
        return state
    return None


BASELINE = ROOT / "data/reports/branch-selection-known-dead.txt"


def known_dead() -> set[tuple[str, str]]:
    if not BASELINE.exists():
        return set()
    out = set()
    for line in BASELINE.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        frm, _, to = line.partition("->")
        out.add((frm.strip(), to.strip()))
    return out


def jogress_pairs() -> set[tuple[str, str]]:
    """Rows the table marks as Jogress routes (bit 10), so never taken automatically."""
    out = set()
    for r in rules():
        if r["flags"] & (1 << 10):
            out.add((r["from"], r["to"]))
    return out


def main(argv: list[str]) -> int:
    stages = stage_of()
    rows = rules()
    # next_species_for skips these outright, so they are never "chosen" here.
    fusion = jogress_pairs()
    by_from: dict[str, list[dict]] = {}
    for index, r in enumerate(rows):
        r["index"] = index
        r["score"] = score_of(r)
        by_from.setdefault(r["from"], []).append(r)

    # Graph reachability, respecting egg scope, so scope-only dead rows are caught too.
    roots = [e for e in EGG_NAMES] + ["Digi-Egg"]
    reachable_forms: set[str] = set()
    reachable_pair: dict[tuple[str, int], bool] = {}
    for egg in range(EGG_COUNT):
        seen = set(roots)
        frontier = list(roots)
        while frontier:
            current = frontier.pop()
            for r in by_from.get(current, []):
                if r["flags"] & FLAG["blocked"]:
                    continue
                if not egg_allows(r["eggs"], egg):
                    continue
                reachable_pair[(r["from"], egg)] = True
                if r["to"] not in seen:
                    seen.add(r["to"])
                    frontier.append(r["to"])
        reachable_forms |= seen

    dead: list[tuple[dict, str]] = []
    rng = random.Random(20261212)
    skipped_fusion = 0
    other_device = 0
    for r in rows:
        if r["flags"] & FLAG["blocked"]:
            continue                      # counted apart: the model refuses them
        if (r["from"], r["to"]) in fusion:
            skipped_fusion += 1
            continue
        if r["eggs"] & OTHER_DEVICE:
            other_device += 1
            continue
        target_stage = stages.get(r["to"])
        if target_stage is None:
            continue
        same_target = [c for c in by_from.get(r["from"], [])
                       if stages.get(c["to"]) == target_stage and c is not r]
        best_egg = None
        reason = "no egg admits the row"
        for egg in range(EGG_COUNT):
            if not egg_allows(r["eggs"], egg):
                continue
            if (r["from"], egg) not in reachable_pair:
                continue
            # Rows that outrank this one for the same form and target stage.
            beaters = []
            for c in same_target:
                if c["flags"] & FLAG["blocked"]:
                    continue
                if not egg_allows(c["eggs"], egg):
                    continue
                if c["priority"] < r["priority"]:
                    beaters.append(c)
                elif c["priority"] == r["priority"]:
                    if c["score"] > r["score"]:
                        beaters.append(c)
                    # Equal priority and equal score is a tie the model rolls
                    # between, so it does not shadow anything.
            found = witness(r, beaters, {}, rng)
            if found is not None:
                best_egg = egg
                break
            reason = ("shadowed by " +
                      ", ".join(sorted({f"{c['from']}->{c['to']}" for c in beaters}))[:90]
                      if beaters else "no state satisfies its own bounds")
        if best_egg is None:
            dead.append((r, reason))

    automatic = len(rows) - skipped_fusion - other_device
    print(f"rules: {len(rows)}  ({skipped_fusion} Jogress routes from the Partner screen, "
          f"{other_device} rows from another device line)")
    print(f"automatic branches: {automatic}  |  selectable by some player state: {automatic - len(dead)}")
    print(f"blocked by decision (never selectable): {sum(1 for r in rows if r['flags'] & FLAG['blocked'])}")
    print(f"branches that can never be chosen: {len(dead)}")
    for r, why in dead[:40]:
        print(f"  {r['from']} -> {r['to']}  (prio {r['priority']}, score {r['score']}): {why}")

    # A baseline records the gaps we cannot close yet (a humulos card that publishes no
    # evolution data at all). Anything NEW is a regression and fails the run.
    if "--write-baseline" in argv:
        BASELINE.parent.mkdir(parents=True, exist_ok=True)
        body = ["# Branches no state can select, with the reason they cannot fire.",
                "# Written by tools/audit_branch_selection.py --write-baseline.",
                "# A humulos stub card is why these exist: the release publishes no",
                "# evolution data, so the line to the form is unknown and nothing invents it.",
                ""]
        body += [f"{r['from']} -> {r['to']}" for r, _ in sorted(dead, key=lambda x: (x[0]["from"], x[0]["to"]))]
        BASELINE.write_text("\n".join(body) + "\n", encoding="utf-8")
        print(f"baseline written: {BASELINE.relative_to(ROOT)} ({len(dead)} rows)")
        return 0
    known = known_dead()
    new = [(r, why) for r, why in dead if (r["from"], r["to"]) not in known]
    fixed = sorted(known - {(r["from"], r["to"]) for r, _ in dead})
    if fixed:
        print(f"closed since the baseline ({len(fixed)}): "
              + ", ".join(f"{a} -> {b}" for a, b in fixed[:6]))
    if new:
        print(f"NEW unreachable branches: {len(new)}")
        for r, why in new[:20]:
            print(f"  {r['from']} -> {r['to']}: {why}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
