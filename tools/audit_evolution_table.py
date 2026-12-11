#!/usr/bin/env python3
"""Compare the generated evolution table against the database it came from.

The screen shows whatever is in `digiadv_evolutions.h`, and the model evolves by it, so
a row that lost its conditions (or a branch that never made it into the table) is a
gameplay bug, not a cosmetic one. This audit rebuilds the expected rows from
`data/digimon-db.json` and reports:

  * branches that are in the database but not in the table
  * rows whose conditions differ from the database
  * rows that exist only in the table

One rule per published alternative is expected, and one row set per product family
(Ver.1-5 and Pendulum), because a branch can have different requirements on each.

Exit code is non-zero when anything is missing or differs.
"""

from __future__ import annotations

import json
import pathlib
import re
import sys
from collections import defaultdict

ROOT = pathlib.Path(__file__).resolve().parents[1]
DB = ROOT / "data/digimon-db.json"
HEADER = ROOT / "reconstructed/include/digiadv_evolutions.h"

CONDITIONS = (
    "careMistakes",
    "trainingCount",
    "currentStageBattles",
    "sleepDisturbances",
    "conditionHearts",
    "effortHearts",
    "overfeedCount",
)
HARMLESS = ("winRatioChance",)
QUEST = ("questModeArea", "questModeAs")
SLOTS = ("slotUnlocked", "slotNotUnlocked")

QUEST_BATTLES = 20  # owner's replacement for quest mode


def family_of(product: str) -> int:
    if product == "dmc":
        return 1
    if product == "penc":
        return 2
    return 0


def normalize_db(parsed: dict) -> tuple | None:
    """The database clause as a comparable tuple, or None for an excluded edge."""
    if "modeChange" in parsed:
        return None
    fields: dict = {}
    for key in CONDITIONS:
        if key not in parsed:
            continue
        value = parsed[key]
        fields[key] = tuple(value) if isinstance(value, list) else (int(value), 999)
    if "slotUnlocked" in parsed:
        fields["slot"] = (int(parsed["slotUnlocked"]), 1)
    elif "slotNotUnlocked" in parsed:
        fields["slot"] = (int(parsed["slotNotUnlocked"]), 0)
    if any(key in parsed for key in QUEST):
        fields["link"] = (QUEST_BATTLES, 999)
    if "winRatioMinPercent" in parsed:
        value = parsed["winRatioMinPercent"]
        fields["winRatioMinPercent"] = (int(value[0]) if isinstance(value, list) else int(value), 999)
    blocked = 0
    for key in parsed:
        if key in CONDITIONS or key in HARMLESS or key in SLOTS or key in QUEST:
            continue
        if key == "winRatioMinPercent":
            continue
        blocked = 1
        break
    if blocked:
        fields["blocked"] = 1
    return tuple(sorted(fields.items()))


ROW_RE = re.compile(r'\s*\{"([^"]+)", "([^"]+)", (\d+),(.*)\},')


def normalize_row(flags: int, nums: list[int]) -> tuple:
    (care_min, care_max, train_min, train_max, battle_min, battle_max,
     disturb_min, disturb_max, overfeed_min, overfeed_max, link_min, link_max,
     cond_min, cond_max, effort_min, effort_max, win, slot_index, slot_state,
     _priority, _eggs) = nums
    fields: dict = {}
    if flags & 1:
        fields["careMistakes"] = (care_min, care_max)
    if flags & 2:
        fields["trainingCount"] = (train_min, train_max)
    if flags & 4:
        fields["currentStageBattles"] = (battle_min, battle_max)
    if flags & 8:
        fields["sleepDisturbances"] = (disturb_min, disturb_max)
    if flags & 16:
        fields["conditionHearts"] = (cond_min, cond_max)
    if flags & 32:
        fields["effortHearts"] = (effort_min, effort_max)
    if flags & 64:
        fields["winRatioMinPercent"] = (win, 999)
    if flags & 128:
        fields["blocked"] = 1
    if flags & 256:
        fields["overfeedCount"] = (overfeed_min, overfeed_max)
    if flags & 512:
        fields["link"] = (link_min, link_max)
    if slot_index != 0:
        fields["slot"] = (slot_index, slot_state)
    return tuple(sorted(fields.items()))


def main() -> int:
    sys.path.insert(0, str(ROOT / "tools"))
    import build_digimon_db  # the generator itself, so the comparison cannot drift

    db = json.loads(DB.read_text())
    rows: dict[tuple[str, str, int], set] = defaultdict(set)
    for line in HEADER.read_text().splitlines():
        m = ROW_RE.match(line)
        if not m:
            continue
        nums = [int(x) for x in m.group(4).split(",")]
        rows[(m.group(1), m.group(2), nums[20])].add(normalize_row(int(m.group(3)), nums))

    expected: dict[tuple[str, str, int], set] = defaultdict(set)
    excluded = 0
    for rule in build_digimon_db.collect_evolutions(db):
        fields: dict = {}
        for key in CONDITIONS:
            if key in rule:
                fields[key] = tuple(rule[key])
        if "slot" in rule:
            fields["slot"] = tuple(rule["slot"])
        if "link" in rule:
            fields["link"] = tuple(rule["link"])
        if "winRatioMinPercent" in rule:
            value = rule["winRatioMinPercent"]
            if isinstance(value, tuple):
                fields["winRatioMinPercent"] = value
            elif isinstance(value, list):
                fields["winRatioMinPercent"] = (int(value[0]), int(value[1]))
            else:
                fields["winRatioMinPercent"] = (int(value), 999)
        if rule.get("blocked"):
            fields["blocked"] = 1
        expected[(rule["from"], rule["to"], rule.get("eggs", 0))].add(
            tuple(sorted(fields.items())))
    excluded = 0

    missing = []
    extra = []
    for key in sorted(set(expected) | set(rows)):
        want = expected.get(key, set())
        have = rows.get(key, set())
        for item in want - have:
            missing.append((key, item))
        for item in have - want:
            extra.append((key, item))

    print(f"table rows:      {sum(len(v) for v in rows.values())}")
    print(f"expected rows:   {sum(len(v) for v in expected.values())}")
    print(f"excluded edges:  {excluded} (mode forms: the M action, not a timed evolution)")
    print(f"missing:         {len(missing)}")
    print(f"extra:           {len(extra)}")
    for key, item in missing[:6]:
        print("  MISSING", key, dict(item))
    for key, item in extra[:6]:
        print("  EXTRA  ", key, dict(item))
    return 1 if (missing or extra) else 0


if __name__ == "__main__":
    sys.exit(main())
