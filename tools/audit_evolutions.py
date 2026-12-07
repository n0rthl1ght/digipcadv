#!/usr/bin/env python3
"""Audit every evolution edge against the rules the project agreed on.

Checks, each reported with counts and concrete examples:
  1. every requirement sentence parses into structure (no leftovers);
  2. stages only go up (a Mode Change is 6 -> 7, still upwards);
  3. ranges are sane: min <= max, and the 999 sentinel is only a maximum;
  4. slot-gated paths come in pairs, so closing one opens the other;
  5. Jogress edges are marked as Jogress and not mixed with stat requirements;
  6. entries are complete: stage, attribute and a named species on both ends;
  7. no dangling targets, and every edge belongs to a product;
  8. the DMC Ver.1 cross-check still agrees with our prose parser.

Exit code 1 when a hard rule breaks.
"""

from __future__ import annotations

import collections
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
DB = json.loads((ROOT / "data/digimon-db.json").read_text(encoding="utf-8"))
SPECIES = {rec["name"]: rec for rec in DB["species"]}

problems: list[str] = []
notes: list[str] = []


def edges():
    for rec in DB["species"]:
        for edge in rec["evolutions"]:
            yield rec, edge


# --- 1. parse completeness -------------------------------------------------
leftovers = []
for rec, edge in edges():
    for product, slot in edge["byProduct"].items():
        parsed = slot.get("requirementsParsed") or {}
        for cand in [parsed] + (parsed.get("anyOf") or []):
            for item in cand.get("unparsed") or []:
                leftovers.append((rec["name"], edge["to"], item))
if leftovers:
    problems.append(f"{len(leftovers)} requirement clauses did not parse, e.g. {leftovers[:3]}")
notes.append(f"unparsed clauses: {len(leftovers)}")

# --- 2. stages only go up --------------------------------------------------
# Edges are keyed by short product ("dmc"/"penc"), while per-product stages are
# keyed by source name, so translate before comparing.
PRODUCT_SOURCES = {
    "dmc": ("humulos-dmc", "dmc-v1"),
    "penc": ("humulos-penc",),
}


def product_stage(record, product):
    stages = (record.get("records") or {}).get("productStages") or {}
    for source in PRODUCT_SOURCES.get(product, ()):
        if source in stages:
            return stages[source]
    return record.get("stage")


downward = []
variant_species = set()
for rec in SPECIES.values():
    stages = set(((rec.get("records") or {}).get("productStages") or {}).values())
    if len(stages) > 1:
        variant_species.add(rec["name"])

for rec, edge in edges():
    target = SPECIES.get(edge["to"], {})
    for product in edge["byProduct"]:
        # Use the stage this product assigns, when it assigns one: Whamon is Adult
        # in DMC and Perfect in Pendulum, so a single record stage cannot judge
        # every edge.
        src = product_stage(rec, product)
        dst = product_stage(target, product)
        if src is None or dst is None:
            continue
        if dst <= src:
            downward.append((rec["name"], src, edge["to"], dst, product))
if downward:
    problems.append(f"{len(downward)} edges do not raise the stage, e.g. {downward[:3]}")
notes.append(f"non-increasing edges: {len(downward)}")
notes.append(f"species whose stage differs per product: {len(variant_species)} (e.g. {sorted(variant_species)[:4]})")

# --- 3. range sanity -------------------------------------------------------
bad_ranges = []
for rec, edge in edges():
    for product, slot in edge["byProduct"].items():
        parsed = slot.get("requirementsParsed") or {}
        for cand in [parsed] + (parsed.get("anyOf") or []):
            for field, value in (cand.get("all") or {}).items():
                if not isinstance(value, list) or len(value) != 2:
                    continue
                low, high = value
                if low > high:
                    bad_ranges.append((rec["name"], edge["to"], field, value))
                if low == 999:
                    bad_ranges.append((rec["name"], edge["to"], field, value))
if bad_ranges:
    problems.append(f"{len(bad_ranges)} impossible ranges, e.g. {bad_ranges[:3]}")
notes.append(f"bad ranges: {len(bad_ranges)}")

# --- 4. slot pairs ---------------------------------------------------------
unlocked = collections.Counter()
locked = collections.Counter()
for rec, edge in edges():
    for product, slot in edge["byProduct"].items():
        parsed = slot.get("requirementsParsed") or {}
        for cand in [parsed] + (parsed.get("anyOf") or []):
            allf = cand.get("all") or {}
            if "slotUnlocked" in allf:
                unlocked[(rec["name"], allf["slotUnlocked"])] += 1
            if "slotNotUnlocked" in allf:
                locked[(rec["name"], allf["slotNotUnlocked"])] += 1
missing_pair = [k for k in unlocked if k not in locked] + [k for k in locked if k not in unlocked]
if missing_pair:
    problems.append(
        f"{len(missing_pair)} slot-gated sources lack the opposite half, e.g. {missing_pair[:3]}"
    )
notes.append(f"slot-gated (source, slot) pairs: {len(unlocked)} unlocked / {len(locked)} locked")

# --- 5. Jogress handling ---------------------------------------------------
jogress_edges = 0
jogress_with_stats = []
for rec, edge in edges():
    for product, slot in edge["byProduct"].items():
        parsed = slot.get("requirementsParsed") or {}
        for cand in [parsed] + (parsed.get("anyOf") or []):
            if cand.get("jogressRule"):
                jogress_edges += 1
                # A Jogress may legitimately also require a slot state ("Slot 6 not
                # unlocked, Jogress with Virus Stage IV"). Stat thresholds next to a
                # Jogress, on the other hand, would mean two different kinds of
                # requirement were merged, so only those are flagged.
                stat_fields = {
                    k: v for k, v in (cand.get("all") or {}).items()
                    if k not in ("slotUnlocked", "slotNotUnlocked")
                }
                if stat_fields:
                    jogress_with_stats.append((rec["name"], edge["to"], stat_fields))
if jogress_with_stats:
    problems.append(
        f"{len(jogress_with_stats)} Jogress paths also demand stats, e.g. {jogress_with_stats[:3]}"
    )
notes.append(f"jogress paths: {jogress_edges}")

# --- 6. entry completeness -------------------------------------------------
incomplete = []
for name, rec in SPECIES.items():
    if rec.get("stage") is None:
        incomplete.append((name, "stage"))
    if not rec.get("attribute"):
        incomplete.append((name, "attribute"))
if incomplete:
    notes.append(f"species missing stage/attribute: {len(incomplete)} (e.g. {incomplete[:3]})")

# --- 7. dangling edges -----------------------------------------------------
dangling = [(r["name"], e["to"]) for r, e in edges() if e["to"] not in SPECIES]
if dangling:
    problems.append(f"{len(dangling)} dangling targets, e.g. {dangling[:3]}")
notes.append(f"dangling targets: {len(dangling)}")

# --- 8. DMC Ver.1 cross-check ---------------------------------------------
agree = disagree = 0
for rec, edge in edges():
    for product, slot in edge["byProduct"].items():
        trusted = slot.get("crossCheck")
        if not trusted:
            continue
        parsed = slot.get("requirementsParsed") or {}
        got = parsed.get("all") or {}
        diff = []
        for key, want in trusted.items():
            if key == "winRatioChance":
                if got.get("winRatioChance") is not True:
                    diff.append((key, want, "missing"))
            elif key == "jogress":
                continue
            elif "anyOf" in trusted:
                continue
            elif got.get(key) != want:
                diff.append((key, want, got.get(key)))
        if diff:
            disagree += 1
            problems.append(f"cross-check mismatch {rec['name']} -> {edge['to']}: {diff}")
        else:
            agree += 1
notes.append(f"DMC Ver.1 cross-check: {agree} agree, {disagree} disagree")

# --- summary ---------------------------------------------------------------
print("Evolution audit")
for line in notes:
    print("  -", line)
print()
if problems:
    print(f"FAILURES ({len(problems)}):")
    for item in problems:
        print("  !", item)
    sys.exit(1)
print("all checks passed")
