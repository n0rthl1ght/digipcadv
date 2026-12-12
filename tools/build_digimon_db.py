#!/usr/bin/env python3
"""Build the unified Digimon database for the DigiADV reconstruction.

Four sources feed one record per species, and every field keeps its provenance
so nothing here is silently invented:

  dmweb-roster     1139 species (name, stage, attribute) from the staged DigiADV
                   roster manifest, currently living only in the generated
                   reconstructed/include/digiadv_species_catalog.h header.
  dmc-v1           Digital Monster Color Ver.1 records with real evolution
                   requirements, extracted to live-catalog-extract.json.
  digiad-line      The seven-form line proven to exist inside digiad.bin, with
                   its sprites.
  digiflip         An independent DM20 implementation used as a cross-check for
                   stage/attribute/power naming.

Usage:
  build_digimon_db.py                 write data/digimon-db.json + coverage report
  build_digimon_db.py --check-header  verify the C header matches the database
  build_digimon_db.py --emit-header   regenerate the C header from the database

The header is a derived artifact that may have been edited by hand, so --check
is the default-safe route: it reports differences instead of overwriting.
"""

from __future__ import annotations

import argparse
import json
import re
import statistics
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "data"
CATALOG_HEADER = ROOT / "reconstructed/include/digiadv_species_catalog.h"
ORIGINAL_LINE_HEADER = ROOT / "cardputer-test-app-idf/main/digiadv_original_line.h"
# The Digital Monster Color extract ships with the repository; older working
# trees kept it under resource-staging, so both locations are accepted.
_LIVE_CATALOG_CANDIDATES = (
    ROOT / "data/sources/dmc-v1/live-catalog-extract.json",
    ROOT / "resource-staging/dmweb-live-20261115/live-catalog-extract.json",
)
LIVE_CATALOG = next((p for p in _LIVE_CATALOG_CANDIDATES if p.exists()),
                    _LIVE_CATALOG_CANDIDATES[0])
DIGIFLIP_DATA = DATA / "sources/digiflip/digiflip_roster_data.inc"
HUMULOS_PAGES = {
    "humulos-dmc": DATA / "sources/humulos/dmc.json",
    "humulos-penc": DATA / "sources/humulos/penc.json",
}
DB_PATH = DATA / "digimon-db.json"
REPORT_PATH = DATA / "reports/coverage.md"

STAGE_NAMES = {
    0: "Digitama",
    1: "Baby I",
    2: "Baby II",
    3: "Child",
    4: "Adult",
    5: "Perfect",
    6: "Ultimate",
    7: "Super Ultimate",
    8: "Super Ultimate+",
}


def slug(name: str) -> str:
    """Stable id: lowercase, punctuation and spacing collapsed to dashes."""
    s = re.sub(r"[^a-z0-9]+", "-", name.lower()).strip("-")
    return s or "unnamed"


ALIASES_PATH = DATA / "digimon-aliases.json"


def load_alias_canonical() -> dict[str, str]:
    """strict key -> the canonical display spelling that the database keeps."""
    if not ALIASES_PATH.exists():
        return {}
    raw = json.loads(read_text(ALIASES_PATH))
    return {strict_key(k): v for k, v in raw.items() if not k.startswith("_")}


def load_aliases() -> dict[str, str]:
    """Explicit, verified name equivalences across sources.

    Automatic merging is deliberately avoided: "Agumon (2006)" and "Agumon
    (Black)" are distinct species, and folding parentheticals together silently
    deleted 40 roster entries in the first draft of this builder.
    """
    if not ALIASES_PATH.exists():
        return {}
    raw = json.loads(read_text(ALIASES_PATH))
    return {strict_key(k): strict_key(v) for k, v in raw.items() if not k.startswith("_")}


def strict_key(name: str) -> str:
    """Identity key: spacing and punctuation are ignored, content is not.

    "Baby I" and "Baby  I" collapse together, while "Agumon", "Agumon (Black)"
    and "Agumon (2006)" stay three separate species. Cross-source spellings that
    genuinely differ are listed by hand in data/digimon-aliases.json.
    """
    spaced = re.sub(r"\s+", " ", name.strip().lower())
    return re.sub(r"[^a-z0-9 ]+", "", spaced)


def read_text(path: Path) -> str:
    if not path.exists():
        raise SystemExit(f"missing source: {path}")
    return path.read_text(encoding="utf-8", errors="replace")


def load_roster() -> list[dict]:
    text = read_text(CATALOG_HEADER)
    rows = re.findall(r'\{"([^"]+)",\s*(\d+),\s*"([^"]+)"\}', text)
    if not rows:
        raise SystemExit("no species matched in the catalog header")
    return [
        {"name": name, "stage": int(stage), "attribute": attr, "source": "dmweb-roster"}
        for name, stage, attr in rows
    ]


def load_original_line() -> list[dict]:
    text = read_text(ORIGINAL_LINE_HEADER)
    block = re.search(r"kOriginalLineNames\[\d+\]\s*=\s*\{(.*?)\};", text, re.S)
    if not block:
        raise SystemExit("kOriginalLineNames not found")
    names = re.findall(r'"([^"]+)"', block.group(1))
    # The seven-form line is stored in stage order, so the array index *is* the
    # stage — that ordering is what the reconstruction already relies on
    # (kOriginalLineNames[stage]). No attribute is claimed: the device image
    # does not encode one per form, and inventing it would be worse than leaving
    # the field empty.
    return [
        {
            "name": name,
            "index": i,
            "stage": i,
            "source": "digiad-line",
            "sprite": f"original-line-sprites.json#{i}",
        }
        for i, name in enumerate(names)
    ]


def load_dmc() -> list[dict]:
    payload = json.loads(read_text(LIVE_CATALOG))
    dmc = payload.get("dmcV1") or {}
    records = []
    for entry in dmc.get("digimonData") or []:
        records.append(
            {
                "name": entry.get("name", ""),
                "stage": entry.get("stage"),
                "attribute": entry.get("attribute"),
                "source": "dmc-v1",
                "deviceName": dmc.get("deviceName"),
                "detail": {
                    "basePower": entry.get("basePower"),
                    "minWeight": entry.get("minWeight"),
                    "stomachCapacity": entry.get("stomachCapacity"),
                    "sleepTime": entry.get("sleepTime"),
                    "lifeExpectancy": entry.get("lifeExpectancy"),
                    "timeToEvolveMinutes": entry.get("timeToEvolve"),
                    "type": entry.get("type"),
                    "asset": entry.get("asset"),
                    "skill": entry.get("skill"),
                    "skillId": entry.get("skillId"),
                },
                "evolutions": entry.get("nextEvolutions") or [],
            }
        )
    return records


DEFLIP_RE = re.compile(
    r'\{"([^"]+)",\s*"([^"]+)",\s*DigiflipStage(\w+),\s*DigiflipAttribute(\w+),\s*(-?\d+),\s*(-?\d+)\}'
)

DEFLIP_STAGES = {
    "Egg": 0,
    "BabyI": 1,
    "BabyII": 2,
    "Child": 3,
    "Adult": 4,
    "Perfect": 5,
    "Ultimate": 6,
    "SuperUltimate": 7,
}


def load_digiflip() -> list[dict]:
    if not DIGIFLIP_DATA.exists():
        return []
    text = read_text(DIGIFLIP_DATA)
    out = []
    for key, name, stage, attr, power, sleep in DEFLIP_RE.findall(text):
        out.append(
            {
                "name": name,
                "stage": DEFLIP_STAGES.get(stage),
                "attribute": attr,
                "source": "digiflip",
                "detail": {"key": key, "power": int(power), "sleepSeconds": int(sleep)},
            }
        )
    return out


# "M" is how the Pendulum roster marks a Mode form. Those sit above Ultimate, so
# they map onto our Super Ultimate tier (7). Leaving it unmapped let the old
# manifest fill the gap with a wrong value — a Drunk Mode listed as Baby II.
ROMAN_STAGE = {"I": 1, "II": 2, "III": 3, "IV": 4, "V": 5, "VI": 6, "VI+": 7, "M": 7}


def stage_from_text(text: str | None) -> int | None:
    """Map humulos stage wording ("Stage III (Child)") onto our stage index."""
    if not text:
        return None
    m = re.search(r"Stage\s+([IVX]+\+?)", text)
    if not m:
        return 0 if "Digitama" in text or "Egg" in text else None
    return ROMAN_STAGE.get(m.group(1))


def load_rosters() -> list[dict]:
    """The authoritative device rosters from the /list/ pages.

    These define SCOPE: the database is the union of these rosters plus our own
    device line. The 1139-entry manifest and Digiflip are only allowed to
    annotate species that are already in scope, never to add new ones — mixing
    every product together produced 1178 species, most of which the two target
    devices do not have.
    """
    out = []
    for source, path in HUMULOS_PAGES.items():
        if not path.exists():
            continue
        payload = json.loads(read_text(path))
        for row in payload.get("roster") or []:
            out.append(
                {
                    "source": source,
                    "page": payload.get("label", source),
                    "device": row.get("device"),
                    "version": row.get("version"),
                    "key": row.get("key"),
                    "name": row.get("name", ""),
                    "stageRoman": row.get("stageRoman"),
                    "attribute": row.get("attribute"),
                    "power": row.get("power"),
                    "number": row.get("number"),
                }
            )
    return out


RELEASE_TO_ANCHOR = {
    "ver.1": "c1", "ver.2": "c2", "ver.3": "c3", "ver.4": "c4", "ver.5": "c5",
    "nspc": "nspc", "dsac": "dsac", "nsoc": "nsoc", "wguc": "wguc", "memc": "memc",
    "vbuc": "vbuc", "swac": "swac", "tbrc": "tbrc", "cwac": "cwac", "asec": "asec",
}
# Owner decision (2026-11-17): the CWaC and ASeC eggs are included as well, so
# every release ships a complete chain from its Digitama. Their Ultimate-tier
# exclusives stay unreachable and therefore opponent-only, because nothing leads
# to them — ownership is computed by reachability, not by which eggs exist.
NO_EGG_ANCHORS: set[str] = set()


def load_digitamas() -> dict[str, str]:
    """anchor -> egg display name, from the chart pages."""
    out = {}
    for _source, path in HUMULOS_PAGES.items():
        if not path.exists():
            continue
        payload = json.loads(read_text(path))
        out.update(payload.get("digitamas") or {})
    return out


def load_roster_releases() -> dict[str, list[str]]:
    """anchor -> species names that ship on that device version."""
    out: dict[str, list[str]] = {}
    for _source, path in HUMULOS_PAGES.items():
        if not path.exists():
            continue
        payload = json.loads(read_text(path))
        for row in payload.get("roster") or []:
            release = (row.get("release") or "").strip()
            if not release:
                continue
            # "Ver.1 | Ver.2" means the species ships on both.
            for part in [p.strip() for p in release.split("|")]:
                anchor = RELEASE_TO_ANCHOR.get(part.lower())
                if anchor:
                    out.setdefault(anchor, []).append(row["name"])
    return out


def load_humulos() -> list[dict]:
    """Load whatever humulos pages have been scraped so far."""
    out = []
    for source, path in HUMULOS_PAGES.items():
        if not path.exists():
            continue
        payload = json.loads(read_text(path))
        for row in payload.get("species") or []:
            details = row.get("details") or {}
            out.append(
                {
                    "source": source,
                    "page": payload.get("label", source),
                    "device": row.get("device"),
                    "version": row.get("version"),
                    "key": row.get("key"),
                    "name": row.get("name", ""),
                    "stage": row.get("stageFromColumn") or stage_from_text(details.get("stageText")),
                    # The card's own stage, kept separately: it outranks both the
                    # chart column and the roster when they disagree.
                    "cardStage": stage_from_text(details.get("stageText")),
                    "attribute": details.get("attribute"),
                    "stats": details.get("stats") or {},
                    "animations": row.get("animations") or [],
                    "evolutions": details.get("evolvesTo") or [],
                }
            )
    return out


# ---------------------------------------------------------------------------
# Requirement prose -> structure
#
# The charts state conditions in words ("4+ Care Mistakes, 5-15 Training").
# The mapping below is a closed vocabulary drawn from every string actually
# present in the scraped data, not from guesswork. Anything unrecognised is kept
# verbatim in `unparsed` so a partial parse is visible instead of silently
# turning into a wrong number.
# ---------------------------------------------------------------------------

UNBOUNDED = 999
RANGE_LABELS = (
    (r"care mistakes?", "careMistakes"),
    (r"training", "trainingCount"),
    (r"overfeed", "overfeedCount"),
    (r"sleep disturbances?", "sleepDisturbances"),
    (r"battles?", "currentStageBattles"),
    (r"condition hearts?", "conditionHearts"),
    (r"effort hearts?", "effortHearts"),
)


def clean_text(text: str) -> str:
    return re.sub(r"\s+", " ", text.replace("&nbsp;", " ")).strip()


def parse_range(part: str) -> tuple[str, list[int]] | None:
    """Turn "4+ Care Mistakes" / "5-15 Training" / "0 Overfeed" into a field."""
    m = re.match(r"^(\d+)\s*\+\s*(.*)$", part)
    if m:
        low, rest = int(m.group(1)), m.group(2)
        span = [low, UNBOUNDED]
    else:
        m = re.match(r"^(\d+)\s*-\s*(\d+)\s*(.*)$", part)
        if m:
            low, high, rest = int(m.group(1)), int(m.group(2)), m.group(3)
            span = [low, high]
        else:
            m = re.match(r"^(\d+)\s+(.*)$", part)
            if not m:
                return None
            low = int(m.group(1))
            rest = m.group(2)
            span = [low, low]
    label = rest.strip().lower()
    for pattern, field in RANGE_LABELS:
        if re.fullmatch(pattern, label):
            return field, span
    return None


JOGPRESS_ATTRS = {"vaccine": 1, "virus": 2, "data": 4, "free": 8}
JOGPRESS_STAGE = {"iv": 4, "v": 5, "vi": 6, "vi+": 7}
JOGPRESS_PATTERN = re.compile(
    r"^(?:jogress with\s+)?([a-z]+(?:\s+(?:or|/)\s+[a-z]+)*)\s+stage\s+([ivx\+]+)$", re.I
)


def parse_jogress_rule(text: str) -> dict | None:
    """Structure a Jogress requirement.

    Two shapes occur in the data:
      "Vaccine Stage IV" / "Data or Virus Stage V"  -> the partner only has to be
          of that attribute at that stage, which is how Pendulum Color pairs pets;
      "Mugendramon from Ver.5"                      -> a named partner from a
          specific product.
    """
    cleaned = clean_text(text)
    m = JOGPRESS_PATTERN.match(cleaned)
    if m:
        attrs = [a.strip().lower() for a in re.split(r"\s+(?:or|/)\s+", m.group(1))]
        mask = 0
        for attr in attrs:
            mask |= JOGPRESS_ATTRS.get(attr, 0)
        stage = JOGPRESS_STAGE.get(m.group(2).lower())
        if mask and stage:
            return {"kind": "attribute", "attributes": attrs, "attributeMask": mask, "stage": stage}
    named = re.match(r"^(?:jogress with\s+)?(.+?)\s+from\s+(.+)$", cleaned, re.I)
    if named:
        return {"kind": "partner", "partner": named.group(1).strip(), "product": named.group(2).strip()}
    return None


def parse_requirements(text: str) -> dict:
    """Parse one requirement sentence into structured fields."""
    cleaned = clean_text(text)
    result: dict = {"all": {}, "anyOf": [], "jogress": None, "unparsed": []}
    if cleaned.lower() in ("no requirements", ""):
        return result

    # "Jogress with X" is a single clause, and the partner matters more than the
    # rest of the sentence, so it is captured whole before splitting.
    m = re.match(r"^jogress with (.+)$", cleaned, re.I)
    if m:
        result["jogress"] = m.group(1).strip()
        result["jogressRule"] = parse_jogress_rule(cleaned)
        return result

    clause = re.sub(r"\([^)]*\)", "", cleaned)
    for part in (p.strip() for p in clause.split(",")):
        if not part:
            continue
        lowered = part.lower()
        if "win ratio" in lowered:
            pct = re.search(r"(\d+)\s*%", lowered)
            result["all"]["winRatioChance"] = True
            if pct:
                result["all"]["winRatioMinPercent"] = int(pct.group(1))
            continue
        slot = re.match(r"^slot (\d+)\s*(not )?unlocked$", lowered)
        if slot:
            result["all"]["slotUnlocked"] = None if slot.group(2) else int(slot.group(1))
            result["all"]["slotNotUnlocked"] = int(slot.group(1)) if slot.group(2) else None
            result["all"] = {k: v for k, v in result["all"].items() if v is not None}
            continue
        if "jogress" in lowered:
            result["jogress"] = part
            result["jogressRule"] = parse_jogress_rule(part)
            continue
        # Device features rather than stat thresholds. They are structured so a
        # caller can tell "needs Quest Mode area F" from an unparsed mystery.
        # Some source rows are truncated to "Clear Area F of Quest Mode as", so the
        # partner name is optional and the area alone still records the condition.
        quest = re.match(r"^clear area ([a-z0-9]+) of quest mode(?: as\s*(.*))?$", lowered)
        if quest:
            result["all"]["questModeArea"] = quest.group(1).upper()
            if quest.group(2):
                result["all"]["questModeAs"] = quest.group(2).strip().title()
            continue
        if lowered == "mode change":
            result["all"]["modeChange"] = True
            continue
        parsed = parse_range(part)
        if parsed:
            field, span = parsed
            result["all"][field] = span
        else:
            result["unparsed"].append(part)
    return result


def parse_edge(options: list[str]) -> dict:
    """Parse every alternative of one evolution edge.

    A single clause is `all`; several clauses are genuine alternatives and must
    stay separate, matching the `anyOf` shape DMC Ver.1 already uses.
    """
    parsed = [parse_requirements(o) for o in options if o]
    if not parsed:
        return {}
    if len(parsed) == 1:
        return {"all": parsed[0]["all"], "jogress": parsed[0]["jogress"],
                "jogressRule": parsed[0].get("jogressRule"),
                "unparsed": parsed[0]["unparsed"]}
    merged = {"anyOf": [{"all": p["all"], "jogress": p["jogress"],
                         "jogressRule": p.get("jogressRule"), "unparsed": p["unparsed"]}
                        for p in parsed]}
    merged["unparsed"] = [u for p in parsed for u in p["unparsed"]]
    return merged


PRODUCT_OF_SOURCE = {
    "dmc-v1": "dmc",
    "humulos-dmc": "dmc",
    "humulos-penc": "penc",
}


CURATED_EDGES = DATA / "curated-evolutions.json"


def load_curated_edges() -> list[dict]:
    """Curated edges for species whose own product card is a stub.

    Each edge carries a tier: two-sources (humulos Vital Bracelet and Digiflip
    agree), humulos-vb (one humulos product card) or line-inference (continuity
    inside one release, needs review). They are stored under their own product so
    the Pendulum rules stay untouched.
    """
    if not CURATED_EDGES.exists():
        return []
    raw = json.loads(read_text(CURATED_EDGES))
    return [e for e in raw.get("edges", []) if not e["from"].startswith("_")]


# Egg ids follow egg_name_at() in the firmware: 0..4 are Digital Monster Color Ver.1-5,
# then the ten Pendulum Color versions (EGG_ANCHOR_ORDER). A roster release maps to
# exactly one of them, which is what lets a curated edge say WHICH Digitama it belongs
# to instead of leaking onto every pet that shares the same Baby I form.
def load_species_eggs() -> dict[str, set[int]]:
    """Species -> egg ids it ships on, by reuse of the anchor mapping above.

    Mokumon appears in both Nightmare Soldiers (3-00) and Celestial Walker (8-00), so a
    bare name lookup cannot say which line a Baby I belongs to; the caller has to prefer
    the endpoint that resolves to one egg.
    """
    out: dict[str, set[int]] = {}
    for anchor, names in load_roster_releases().items():
        if anchor not in EGG_ANCHOR_ORDER:
            continue
        egg = EGG_ANCHOR_ORDER.index(anchor)
        for name in names:
            out.setdefault(name, set()).add(egg)
    return out


SPECIES_EGGS: dict[str, set[int]] = {}


def release_egg_index(name: str) -> int | None:
    """The single egg a species' roster release belongs to, or None."""
    eggs = SPECIES_EGGS.get(name) or set()
    return next(iter(eggs)) if len(eggs) == 1 else None


def curated_egg_scope(src: str, dst: str, tier: str = "") -> int:
    """Egg id a curated edge belongs to, or 0 when the data cannot say.

    The source species decides: Sunmon only exists in Celestial Walker, so Mokumon ->
    Sunmon is that egg's route even though Mokumon itself is shared with Nightmare
    Soldiers. When the source is ambiguous, the target is used instead; when neither
    side resolves to one release the edge stays unbound rather than guessed.
    """
    # A humulos Vital Bracelet card describes the product it ships on, which is the
    # target's line; a continuity edge (line inference, two sources) is about the release
    # the chain lives in, which is the source's. Coronamon -> Leomon is a VB fusion, so it
    # belongs to Leomon's release and not to Coronamon's Celestial Walker egg, where it
    # used to leave a pet on a form that had no route forward at all.
    order = (dst, src) if tier == "humulos-vb" else (src, dst)
    for name in order:
        egg = release_egg_index(name)
        if egg is not None:
            return egg
    return 0


def load_curated_extra() -> tuple[list[dict], list[dict]]:
    """Owner-specified Jogress routes and Mode Changes, from the curated file."""
    if not CURATED_EDGES.exists():
        return [], []
    raw = json.loads(read_text(CURATED_EDGES))
    return list(raw.get("jogress") or []), list(raw.get("modeChanges") or [])


def add_evolution(rec: dict, to_name: str, source: str,
                  requirements: dict | None = None,
                  options: list[str] | None = None,
                  cross_check_only: bool = False) -> None:
    """Merge one evolution edge, keyed by target AND product.

    The same transition carries different rules on different devices: on DMC,
    Agumon reaches Greymon with "0-3 Care Mistakes, 32+ Training", while on
    Pendulum Color the same step needs "1+ Condition Hearts, 4 Effort Hearts".
    Folding those into one `anyOf` would claim "either condition works", which is
    simply false. Each product therefore keeps its own requirement set, and
    `anyOf` is only ever used for genuine alternatives inside a single product.
    """
    key = strict_key(to_name)
    for edge in rec["evolutions"]:
        if strict_key(edge["to"]) == key:
            break
    else:
        edge = {"to": to_name, "byProduct": {}}
        rec["evolutions"].append(edge)
    product = PRODUCT_OF_SOURCE.get(source, source)
    slot = edge["byProduct"].setdefault(
        product,
        {"requirementsText": [], "requirementsParsed": None, "crossCheck": None, "sources": []},
    )
    if source not in slot["sources"]:
        slot["sources"].append(source)
    if requirements:
        if cross_check_only:
            # Owner rule (2026-11-17): evolution conditions come from humulos
            # only. DMC Ver.1 structured ranges are retained purely to verify the
            # humulos prose parser against an independent authority — they must
            # never become the condition used by the engine.
            slot["crossCheck"] = requirements
        else:
            slot["requirements"] = requirements
    for option in options or []:
        if option and option not in slot["requirementsText"]:
            slot["requirementsText"].append(option)


def build() -> dict:
    roster = load_roster()
    line = load_original_line()
    dmc = load_dmc()
    digiflip = load_digiflip()

    species: dict[str, dict] = {}

    aliases = load_aliases()

    canonical = load_alias_canonical()

    def entry(name: str) -> dict:
        key = strict_key(name) or slug(name)
        # An aliased spelling must not become the record's display name: the
        # device writes "MetalGreymon", but the canonical spelling is "Metal
        # Greymon", and the battle lookup matches the canonical one exactly.
        name = canonical.get(key, name)
        key = aliases.get(key, key)
        rec = species.get(key)
        if rec is None:
            rec = {
                "id": slug(name),
                "name": name,
                "names": [],
                "stage": None,
                "attribute": None,
                "stageName": None,
                "line": None,
                "sources": [],
                "spelling": {},
                "provenance": {"stage": None, "attribute": None},
                "device": {"inOriginalLine": False, "originalLineIndex": None, "sprite": None},
                "records": {},
                "evolutions": [],
                "inScope": False,
            }
            species[key] = rec
        return rec

    def note(rec: dict, name: str, source: str) -> None:
        if source not in rec["sources"]:
            rec["sources"].append(source)
        rec["spelling"].setdefault(source, name)
        if name not in rec["names"]:
            rec["names"].append(name)

    # Scope first: the /list/ rosters decide who exists on the two target
    # devices. Everything else may only annotate these species.
    for row in load_rosters():
        if not row["name"]:
            continue
        rec = entry(row["name"])
        note(rec, row["name"], row["source"] + ":roster")
        rec["inScope"] = True
        # A species can sit on BOTH rosters (the same Digimon appears in DMC and
        # in Pendulum Color). setdefault kept only the first entry, which threw
        # away the other one's Power value and made 60 species look stat-less;
        # both rows are kept as a list instead.
        rec["records"].setdefault("roster", []).append({
            "page": row["page"],
            "device": row["device"],
            "version": row["version"],
            "key": row["key"],
            "number": row["number"],
            "power": row["power"],
        })
        roman = (row.get("stageRoman") or "").upper()
        stage = ROMAN_STAGE.get(roman)
        if rec["stage"] is None and stage is not None:
            rec["stage"] = stage
            rec["provenance"]["stage"] = row["source"] + ":roster"
        if rec["attribute"] is None and row["attribute"]:
            rec["attribute"] = row["attribute"]
            rec["provenance"]["attribute"] = row["source"] + ":roster"

    for row in roster:
        existing = species.get(aliases.get(strict_key(row["name"]), strict_key(row["name"])))
        if existing is None:
            continue  # out of scope: the manifest must not add species
        rec = existing
        note(rec, row["name"], "dmweb-roster")
        # The device roster is authoritative for stage and attribute. The manifest
        # may only fill them in for species the rosters do not carry at all.
        on_roster = bool(rec["records"].get("roster"))
        if rec["stage"] is None and not on_roster:
            rec["stage"] = row["stage"]
            rec["provenance"]["stage"] = "dmweb-roster"
        if rec["attribute"] is None and not on_roster:
            rec["attribute"] = row["attribute"]
            rec["provenance"]["attribute"] = "dmweb-roster"

    for row in line:
        rec = entry(row["name"])
        rec["inScope"] = True  # the reconstructed device line is always in scope
        note(rec, row["name"], "digiad-line")
        rec["device"] = {
            "inOriginalLine": True,
            "originalLineIndex": row["index"],
            "sprite": row["sprite"],
        }
        if rec["stage"] is None:
            rec["stage"] = row["stage"]
            rec["provenance"]["stage"] = "digiad-line (array index = stage order)"
        if rec["line"] is None:
            rec["line"] = "agumon-original"

    # The seven-form line is a proven chain: the device stores it in stage order,
    # so form i evolves into form i+1. That is ground truth from digiad.bin and
    # fills the one device form the rosters do not cover (Metal Greymon), whose
    # DMC counterpart is only "Metal Greymon (Virus)".
    for i in range(len(line) - 1):
        src_key = aliases.get(strict_key(line[i]["name"]), strict_key(line[i]["name"]))
        dst_key = aliases.get(strict_key(line[i + 1]["name"]), strict_key(line[i + 1]["name"]))
        source_rec = species.get(src_key)
        target_rec = species.get(dst_key)
        if source_rec is not None and target_rec is not None:
            # Use the record's canonical name, not the raw device spelling, or the
            # edge points at a name no species has ("MetalGreymon" vs "Metal Greymon").
            add_evolution(source_rec, target_rec["name"], "digiad-line")

    for row in dmc:
        rec = species.get(aliases.get(strict_key(row["name"]), strict_key(row["name"])))
        if rec is None:
            continue
        note(rec, row["name"], "dmc-v1")
        if rec["stage"] is None:
            rec["stage"] = row["stage"]
            rec["provenance"]["stage"] = "dmc-v1"
        if rec["attribute"] is None:
            rec["attribute"] = row["attribute"]
            rec["provenance"]["attribute"] = "dmc-v1"
        rec["records"]["dmcV1"] = {
            "deviceName": row["deviceName"],
            **row["detail"],
        }
        for edge in row["evolutions"]:
            if edge.get("name"):
                add_evolution(rec, edge["name"], "dmc-v1",
                              requirements=edge.get("requirements") or {},
                              cross_check_only=True)

    for row in digiflip:
        rec = species.get(aliases.get(strict_key(row["name"]), strict_key(row["name"])))
        if rec is None:
            continue
        note(rec, row["name"], "digiflip")
        rec["records"]["digiflip"] = row["detail"]
        if rec["stage"] is None and row["stage"] is not None:
            rec["stage"] = row["stage"]
            rec["provenance"]["stage"] = "digiflip (cross-reference, not ground truth)"
        if rec["attribute"] is None and row["attribute"]:
            rec["attribute"] = row["attribute"]
            rec["provenance"]["attribute"] = "digiflip (cross-reference, not ground truth)"

    for row in load_humulos():
        if not row["name"]:
            continue
        rec = species.get(aliases.get(strict_key(row["name"]), strict_key(row["name"])))
        if rec is None:
            continue  # locked-slot rows are not on the roster
        note(rec, row["name"], row["source"])
        # The species card is the detail page and outranks the roster's stage code.
        # Whamon is the case that forced this: DMC lists it as IV while the card
        # says Stage V (Perfect), and four Adults evolve into it, so IV cannot be
        # right. The roster still wins when the card has no stage (stub cards).
        card_stage = row.get("cardStage")
        if card_stage is not None:
            if rec["stage"] is not None and rec["stage"] != card_stage:
                rec.setdefault("stageConflicts", []).append(
                    {"kept": card_stage, "dropped": rec["stage"],
                     "source": rec["provenance"]["stage"]}
                )
            rec["stage"] = card_stage
            rec["provenance"]["stage"] = row["source"] + " (card)"
        elif rec["stage"] is None and row["stage"] is not None:
            rec["stage"] = row["stage"]
            rec["provenance"]["stage"] = row["source"]
        if rec["attribute"] is None and row["attribute"]:
            rec["attribute"] = row["attribute"]
            rec["provenance"]["attribute"] = row["source"]
        # Record local animation files when they have been downloaded, so the
        # database can be used offline without re-fetching the site.
        local = []
        for i in range(len(row["animations"])):
            rel = Path("data/animations") / row["source"].replace("humulos-", "") / row["key"] / f"frame{i}.gif"
            if (ROOT / rel).exists():
                local.append(str(rel))
        # Some species really are listed at different stages by different
        # products: Whamon is Adult in DMC and Perfect in Pendulum. The record keeps
        # one primary stage, but each product's own value is kept so the audit and
        # any product-aware caller can use the right one.
        source_stage = row.get("cardStage") or row.get("stage")
        if source_stage is not None:
            stages = rec["records"].setdefault("productStages", {})
            if row["source"] in stages and stages[row["source"]] != source_stage:
                rec.setdefault("stageVariants", {})[row["source"]] = [stages[row["source"]], source_stage]
            stages[row["source"]] = source_stage

        rec["records"].setdefault(row["source"], []).append(
            {
                "page": row["page"],
                "device": row["device"],
                "version": row["version"],
                "key": row["key"],
                "stats": row["stats"],
                "animations": row["animations"],
                "animationsLocal": local,
                "cardMissing": bool(row.get("cardMissing")),
            }
        )
        for edge in row["evolutions"]:
            if edge.get("to"):
                add_evolution(rec, edge["to"], row["source"], options=edge.get("options") or [])

    # Eggs for the branches a player can raise. The rosters carry no egg rows, so
    # the names come from each version's Digitama image on the chart pages, and
    # each egg is linked to the Baby-tier forms that ship on the same version.
    digitamas = load_digitamas()
    releases = load_roster_releases()
    for anchor, members in sorted(releases.items()):
        if anchor in NO_EGG_ANCHORS:
            continue
        egg_name = digitamas.get(anchor)
        if not egg_name:
            continue
        egg = entry(egg_name)
        egg["inScope"] = True
        egg["stage"] = 0
        egg["provenance"]["stage"] = f"humulos:{anchor} Digitama"
        egg["line"] = egg.get("line") or f"humulos-{anchor}"
        if egg["attribute"] is None:
            egg["attribute"] = "Free"
            egg["provenance"]["attribute"] = f"humulos:{anchor} Digitama"
        egg["sources"].append(f"humulos:{anchor}:digitama")
        # The version's own Digitama sprite, when it was downloaded.
        gif = DATA / "animations" / ("dmc" if anchor.startswith("c") else "penc") / f"{anchor}-digitama.gif"
        if gif.exists():
            egg["records"]["digitama"] = {
                "anchor": anchor,
                "animationsLocal": [str(gif.relative_to(ROOT))],
            }
        # `species` is keyed by normalised key, so resolve each roster spelling
        # through the alias table before looking the record up. Without that,
        # "Yukimibotamon" (the roster spelling) never matched "Yukimi Botamon"
        # (the canonical name) and the Virus Busters egg silently skipped its
        # Baby I form and hatched straight into Baby II.
        def member_record(name: str):
            key = aliases.get(strict_key(name), strict_key(name))
            return species.get(key)

        babies = [
            n for n in members
            if (rec := member_record(n)) is not None and (rec["stage"] or 0) == 1
        ]
        if not babies:
            babies = [
                n for n in members
                if (rec := member_record(n)) is not None and (rec["stage"] or 0) == 2
            ]
        for baby in babies:
            # Canonical name, not the device spelling: the edge has to land on a
            # species record or the integrity gate rejects the whole build.
            add_evolution(egg, member_record(baby)["name"], f"humulos:{anchor}:digitama")

    # Evolution targets on neither roster still exist as Digimon, so they are kept
    # as reference stubs (inScope false) rather than dropped: dropping would break
    # the graph, and inventing stats would be worse. Stubs never enter the catalog.
    for rec in list(species.values()):
        for edge in rec["evolutions"]:
            key = aliases.get(strict_key(edge["to"]), strict_key(edge["to"]))
            if key in species:
                continue
            stub = entry(edge["to"])
            stub["inScope"] = False
            stub["note"] = "referenced by an evolution edge but absent from the device rosters"

    # Integrity gate: every evolution edge must land on a species in the
    # database. A dangling target means a name mismatch upstream, which would
    # silently break the evolution graph.
    known = {r["name"] for r in species.values()}
    dangling = [
        (rec["name"], edge["to"])
        for rec in species.values()
        for edge in rec["evolutions"]
        if edge["to"] and edge["to"] not in known
    ]
    if dangling:
        for src, dst in dangling[:10]:
            print(f"dangling evolution target: {src} -> {dst}", file=sys.stderr)
        raise SystemExit(f"{len(dangling)} evolution edges point at unknown species")

    # Curated edges last, so every endpoint already exists in scope.
    by_name = {rec["name"]: rec for rec in species.values()}
    for edge in load_curated_edges():
        src = by_name.get(edge["from"])
        dst = by_name.get(edge["to"])
        if src is None or dst is None:
            print(f"  ! curated edge skipped, endpoint not in scope: {edge['from']} -> {edge['to']}")
            continue
        add_evolution(src, dst["name"], f"curated:{edge['tier']}")
        src["curatedEdges"] = src.get("curatedEdges", 0) + 1

    # `species` is keyed by slug, so the lookup has to be by display name.
    gone_keys = [k for k, rec in species.items() if rec["name"] in EXCLUDED_SPECIES]
    for k in gone_keys:
        print(f"  excluded by decision: {species[k]['name']}")
        species.pop(k)
    # Edges into or out of a removed species cannot survive it.
    for rec in species.values():
        rec["evolutions"] = [ev for ev in rec["evolutions"]
                             if ev["to"] not in EXCLUDED_SPECIES]

    ordered = sorted(species.values(), key=lambda r: (r["stage"] if r["stage"] is not None else 99, r["name"]))
    # Attach the derived fallback here, during the build, so it lands in the JSON
    # database as well as in the generated header (the header used to compute it
    # after the JSON had already been written).
    db_so_far = {"species": ordered}
    medians = stage_power_medians(db_so_far)
    for rec in ordered:
        power, _source = species_power(rec)
        if power is None:
            fallback = derived_power(rec, medians)
            if fallback is not None:
                rec["records"]["derivedPower"] = {
                    "value": fallback,
                    "method": "stage-median",
                    "stage": rec["stage"],
                }

    # Ownership split, computed here so it is part of the written database (doing
    # it in the header writer meant the JSON never carried it).
    by_name = {rec["name"]: rec for rec in ordered}
    roots = [n for n, rec in by_name.items() if (rec["stage"] or 0) <= 2]
    if not roots:
        raise SystemExit("no line starts found: every species is at Child or above")
    reachable = set(roots)
    stack = list(roots)
    while stack:
        current = stack.pop()
        for edge in by_name[current]["evolutions"]:
            target = edge["to"]
            if target in by_name and target not in reachable:
                reachable.add(target)
                stack.append(target)
    # A fusion and a Mode Change are played by the player too: the Partner screen and the
    # M key. Counting only plain edges marked Grace Novamon and Apollomon Whispered as
    # opponent-only even after their routes existed.
    for entry in load_curated_extra()[0] + load_curated_extra()[1]:
        for name in (entry.get("from"), entry.get("to")):
            if name in by_name and name not in reachable:
                reachable.add(name)
                stack.append(name)
    while stack:
        current = stack.pop()
        for edge in by_name[current]["evolutions"]:
            target = edge["to"]
            if target in by_name and target not in reachable:
                reachable.add(target)
                stack.append(target)
    battle_only_names = [
        rec["name"] for rec in sorted(ordered, key=lambda r: r["name"])
        if rec["name"] not in reachable
    ]
    babies_battle_only = [n for n in battle_only_names if (by_name[n]["stage"] or 0) <= 2]
    if babies_battle_only:
        raise SystemExit(f"a Baby-tier species ended up opponent-only: {babies_battle_only}")
    ownership = {
        "rule": "reachable from an egg or Baby-tier line start",
        "playable": len(reachable),
        "battleOnly": len(battle_only_names),
        "battleOnlyNames": battle_only_names,
    }
    print(f"  ownership: playable={len(reachable)} battleOnly={len(battle_only_names)}")

    for rec in ordered:
        rec["stageName"] = STAGE_NAMES.get(rec["stage"], "unknown")
        # Evolution targets are resolved to ids so lookups need no name matching,
        # and the prose requirements are parsed into machine-readable form.
        for evo in rec["evolutions"]:
            evo["toId"] = slug(evo["to"]) if evo.get("to") else None
            for product, slot in evo["byProduct"].items():
                slot["requirementsParsed"] = parse_edge(slot.get("requirementsText") or [])

    return {
        "schemaVersion": 1,
        "generatedBy": "tools/build_digimon_db.py",
        "sources": {
            "dmweb-roster": {
                "path": str(CATALOG_HEADER.relative_to(ROOT)),
                "upstream": "https://dmweb.digitallink.games/ roster manifest",
                "fields": ["name", "stage", "attribute"],
            },
            "dmc-v1": {
                "path": str(LIVE_CATALOG.relative_to(ROOT)),
                "device": "Digital Monster Color Ver. 1",
                "fields": [
                    "stage",
                    "attribute",
                    "basePower",
                    "minWeight",
                    "stomachCapacity",
                    "sleepTime",
                    "lifeExpectancy",
                    "timeToEvolveMinutes",
                    "evolutions[].requirements",
                ],
            },
            "digiad-line": {
                "path": str(ORIGINAL_LINE_HEADER.relative_to(ROOT)),
                "note": "seven forms proven inside digiad.bin at 0x3c134384",
                "fields": ["name", "sprite"],
            },
            "digiflip": {
                "path": str(DIGIFLIP_DATA.relative_to(ROOT)),
                "upstream": "https://github.com/itsTylerIRL/Digiflip",
                "fields": ["name", "stage", "attribute", "power", "sleepSeconds"],
                "role": "independent cross-check, not ground truth",
            },
        },
        "derived": {"ownership": ownership},
        "species": ordered,
    }


def header_candidates(db: dict) -> tuple[list[dict], list[dict]]:
    """Split species that can go into the runtime catalog from those that cannot.

    The C header is a runtime table (stage + attribute). A record missing either
    field must not enter it: defaulting to stage 0 / "Free" produced a
    MetalGreymon ranked as an egg in the first draft. Such records stay in the
    JSON database instead.
    """
    ready, incomplete = [], []
    for rec in sorted(db["species"], key=lambda r: r["name"]):
        if rec["stage"] is None or not rec["attribute"]:
            incomplete.append(rec)
        else:
            ready.append(rec)
    return ready, incomplete


def dmc_hunger_loss_minutes(rec: dict) -> int:
    """Published DMC heart-loss interval, or 0 when its card has no numeric value."""
    for card in (rec.get("records", {}).get("humulos-dmc") or []):
        value = (card.get("stats") or {}).get("hungerLoss", "")
        match = re.fullmatch(r"(\d+) Minutes?", value.strip())
        if match:
            return int(match.group(1))
    return 0


def write_hunger_header(db: dict) -> int:
    # Use one representative hunger interval per stage for every species.
    # Stage medians are derived from the published numeric DMC card values.
    by_stage: dict[int, list[int]] = {}
    for rec in db["species"]:
        value = dmc_hunger_loss_minutes(rec)
        if value and rec.get("stage") is not None:
            by_stage.setdefault(rec["stage"], []).append(value)
    stage_medians = {
        stage: int(statistics.median(values) + 0.5)
        for stage, values in by_stage.items()
    }
    stage_rows = [f"    {{{stage}, {minutes}}}," for stage, minutes in sorted(stage_medians.items())]
    path = ROOT / "reconstructed/include/digiadv_hunger_loss.h"
    path.write_text(
        "#pragma once\n\n#include <cstddef>\n#include <cstdint>\n\n"
        "namespace digiadv {\n"
        "// GENERATED by tools/build_digimon_db.py from data/digimon-db.json.\n"
        "// Every Digimon uses the rounded median of published DMC hunger-loss\n"
        "// values for its stage; exact per-species values are intentionally ignored.\n"
        "struct StageHungerLossRule { std::uint8_t stage; std::uint8_t minutes; };\n"
        "constexpr StageHungerLossRule kStageHungerLossRules[] = {\n"
        + "\n".join(stage_rows)
        + "\n};\n"
        "constexpr std::size_t stage_hunger_loss_rule_count() {\n"
        "  return sizeof(kStageHungerLossRules) / sizeof(kStageHungerLossRules[0]);\n"
        "}\n"
        "} // namespace digiadv\n",
        encoding="utf-8",
    )
    return len(stage_rows)


def header_lines(db: dict) -> list[str]:
    ready, _ = header_candidates(db)
    return [
        f'    {{"{rec["name"]}", {rec["stage"]}, "{rec["attribute"]}"}},'
        for rec in ready
    ]


def current_header_entries() -> list[str]:
    text = read_text(CATALOG_HEADER)
    return [
        f'    {{"{name}", {stage}, "{attr}"}},'
        for name, stage, attr in re.findall(r'\{"([^"]+)",\s*(\d+),\s*"([^"]+)"\}', text)
    ]


def write_header(db: dict) -> None:
    ready, incomplete = header_candidates(db)
    body = "\n".join(header_lines(db))
    skipped = (
        "// {0} database records are not in this table because they lack a confirmed\n"
        "// stage or attribute; they live in data/digimon-db.json instead.\n".format(len(incomplete))
        if incomplete
        else ""
    )
    text = f"""#pragma once

#include <cstddef>
#include <cstdint>

namespace digiadv {{

struct SpeciesDefinition {{ const char* name; std::uint8_t stage; const char* attribute; }};

// GENERATED by tools/build_digimon_db.py from data/digimon-db.json.
// Edit the database, not this header, then run --emit-header.
// Names are kept in English.
{skipped}
constexpr SpeciesDefinition kSpeciesCatalog[] = {{
{body}
}};

constexpr std::size_t species_count() {{ return sizeof(kSpeciesCatalog) / sizeof(kSpeciesCatalog[0]); }}

}} // namespace digiadv
"""
    CATALOG_HEADER.write_text(text, encoding="utf-8")


MODE_HEADER = ROOT / "reconstructed/include/digiadv_mode_changes.h"


def collect_mode_changes(db: dict) -> list[dict]:
    """Mode Change edges: a device action, not a raised-state gate.

    Canon lists these with the condition text "Mode Change" alone — no counters,
    no time, no battles — and the target is always a Super Ultimate form, so the
    transition is stage 6 -> 7 taken on demand rather than by raising.
    """
    by_name = {r["name"]: r for r in db["species"]}
    out = []
    for rec in db["species"]:
        for edge in rec["evolutions"]:
            for product, slot in edge["byProduct"].items():
                parsed = slot.get("requirementsParsed") or {}
                clauses = parsed.get("anyOf") or [parsed]
                if not any((c.get("all") or {}).get("modeChange") for c in clauses):
                    continue
                target = by_name.get(edge["to"])
                out.append(
                    {
                        "from": rec["name"],
                        "to": edge["to"],
                        "fromStage": rec["stage"],
                        "toStage": target["stage"] if target else None,
                        "product": product,
                    }
                )
    # Owner-specified Mode Changes: the published card for these releases is a stub, so
    # the route comes from the owner instead of a source that never printed it.
    for entry in load_curated_extra()[1]:
        source = by_name.get(entry.get("from") or "")
        target = by_name.get(entry.get("to") or "")
        if source is None or target is None:
            print(f"  ! curated mode change skipped, unknown form: {entry}")
            continue
        out.append({"from": source["name"], "to": target["name"],
                    "fromStage": source["stage"], "toStage": target["stage"],
                    "product": "curated:owner"})
    return sorted(out, key=lambda r: r["from"])


def write_mode_header(db: dict) -> list[dict]:
    rules = collect_mode_changes(db)
    rows = []
    for rule in rules:
        if rule["fromStage"] is None or rule["toStage"] is None:
            print(f"  ! mode change without stages, skipped: {rule['from']} -> {rule['to']}")
            continue
        rows.append(
            f'    {{"{rule["from"]}", "{rule["to"]}", {rule["fromStage"]}, {rule["toStage"]}}},'
        )
    body = "\n".join(rows)
    MODE_HEADER.write_text(
        f"""#pragma once

#include <cstddef>
#include <cstdint>

#include "digiadv_local.h"  // ModeChangeRule lives in the model

namespace digiadv {{

// A Mode Change is a device action, not a raised-state gate: the canon lists it
// as "Mode Change" with no counters, no time and no battles, and it always leads
// to a Super Ultimate form. GENERATED by tools/build_digimon_db.py from
// data/digimon-db.json — do not edit by hand. `ModeChangeRule` itself lives in
// the model; this header only carries the table.
constexpr ModeChangeRule kModeChanges[] = {{
{body}
}};

constexpr std::size_t mode_change_count() {{
  return sizeof(kModeChanges) / sizeof(kModeChanges[0]);
}}

}} // namespace digiadv
""",
        encoding="utf-8",
    )
    return rules


BATTLE_HEADER = ROOT / "reconstructed/include/digiadv_battle_stats.h"
LINK_BUILD_HEADER = ROOT / "reconstructed/include/digiadv_link_build.h"
LINK_BUILD_JSON = ROOT / "data/link-build.json"
EVOLUTION_HEADER = ROOT / "reconstructed/include/digiadv_evolutions.h"
EXCLUDED_EVOLUTIONS = ROOT / "data/reports/excluded-evolutions.md"

# Species removed from the game by owner decision. Dropped from the database, the
# roster, the catalogue and the sprite set, and every edge touching them goes with
# them.
#
# Yukimi Botamon was excluded on 2026-11-18 and restored on 2026-12-10: the
# owner pointed out that the Virus Busters Digitama hatches into it before
# Nyaromon (humulos card: Stage I (Baby I), "Evolves To Nyaromon, no
# requirements"), so dropping it left that egg with no Baby I form at all.
EXCLUDED_SPECIES: set[str] = set()
# Canon base HP is 24 for every Digimon in the reference implementations, and no
# source publishes a per-species HP. Owner asked for per-form health, so HP is
# derived as BASE + power/10 and clamped. This is OUR rule, marked as such in the
# generated header; power stays real data.
BASE_HP = 24
MAX_HP = 48


POWER_OVERRIDES = DATA / "power-overrides.json"


def load_power_overrides() -> dict[str, int]:
    """Hand-entered power values for species no source publishes.

    Kept in a separate file so real data and manual additions never blur: the
    builder labels these as "manual" and the report says how many are in use.
    """
    if not POWER_OVERRIDES.exists():
        return {}
    raw = json.loads(read_text(POWER_OVERRIDES))
    out = {}
    for name, value in raw.items():
        if name.startswith("_") or value is None:
            continue
        try:
            out[name] = int(value)
        except (TypeError, ValueError):
            print(f"  ! power override is not a number: {name} = {value!r}")
    return out


def stage_power_medians(db: dict) -> dict[int, int]:
    """Median power per stage, from species that have a real value."""
    import statistics

    buckets: dict[int, list[int]] = {}
    for rec in db["species"]:
        power, _ = species_power(rec)
        if power is None or rec["stage"] is None:
            continue
        buckets.setdefault(rec["stage"], []).append(power)
    return {stage: int(statistics.median(values)) for stage, values in buckets.items()}


def derived_power(rec: dict, medians: dict[int, int]) -> int | None:
    """Fallback power for species no source publishes, marked as derived.

    Owner asked for the roster to be complete. A stage median is the least
    inventive rule available: it comes from real values of the same tier, it is
    recorded as `derived-stage-median` everywhere, and `power-overrides.json`
    still wins whenever a real number turns up.
    """
    if rec["stage"] is None:
        return None
    return medians.get(rec["stage"])


def species_power(rec: dict) -> tuple[int | None, str | None]:
    """Best available power for a species, with the source that provided it.

    Priority: a manual override, then the roster Power column (the device's own
    published number), then the chart card, then DMC Ver.1, then Digiflip.
    """
    overrides = load_power_overrides()
    if rec["name"] in overrides:
        return overrides[rec["name"]], "manual"
    for entry in rec["records"].get("roster") or []:
        if entry.get("power") is not None:
            return int(entry["power"]), "roster"
    values = []
    for product, recs in rec["records"].items():
        if not isinstance(recs, list):
            continue
        for entry in recs:
            raw = (entry.get("stats") or {}).get("power")
            if raw in (None, ""):
                continue
            try:
                values.append(int(str(raw).strip()))
            except ValueError:
                pass
    if values:
        return max(values), "humulos"
    dmc = (rec["records"].get("dmcV1") or {}).get("basePower")
    if dmc is not None:
        return int(dmc), "dmc-v1"
    flip = (rec["records"].get("digiflip") or {}).get("power")
    if flip is not None:
        return int(flip), "digiflip"
    return None, None


def derive_hp(power: int) -> int:
    hp = BASE_HP + power // 10
    return max(BASE_HP, min(MAX_HP, hp))


def battle_form_rows(db: dict) -> tuple[list[tuple], list[str]]:
    """The stat table as data, in the order it is written.

    Shared by the C++ header and the fingerprint so the two can never disagree
    about ordering: a fingerprint over a different order would reject every peer.
    """
    medians = stage_power_medians(db)
    fields: list[tuple] = []
    text: list[str] = []
    for rec in sorted(db["species"], key=lambda r: r["name"]):
        power, source = species_power(rec)
        if power is None:
            fallback = derived_power(rec, medians)
            if fallback is None:
                continue
            power, source = fallback, "derived"
        attr = (rec["attribute"] or "Free").lower()
        attr_id = {"vaccine": 0, "virus": 1, "data": 2}.get(attr, 3)
        stage = rec["stage"] if rec["stage"] is not None else 0
        hp = derive_hp(power)
        fields.append((rec["name"], stage, attr_id, power, hp))
        text.append(f'    {{"{rec["name"]}", {stage}, {attr_id}, {power}, {hp}}},')
    return fields, text


LINK_PROTOCOL_VERSION = 8  # fingerprints the active battle-rule set as well


def link_build_fingerprint(fields: list[tuple]) -> int:
    """FNV-1a over names, stages, attributes, power and health, in table order.

    Must stay byte-for-byte identical to link_build_fingerprint() in
    reconstructed/src/digiadv_link.cpp; a host test compares the two, so a drift
    here fails the build rather than silently splitting the player base.
    """
    hash_value = 2166136261
    def mix(byte: int) -> None:
        nonlocal hash_value
        hash_value ^= byte & 0xFF
        hash_value = (hash_value * 16777619) & 0xFFFFFFFF
    mix(LINK_PROTOCOL_VERSION)
    for name, stage, attr_id, power, hp in fields:
        for ch in name.encode("utf-8"):
            mix(ch)
        mix(0)
        mix(stage)
        mix(attr_id)
        mix(power & 0xFF)
        mix((power >> 8) & 0xFF)
        mix(hp & 0xFF)
        mix((hp >> 8) & 0xFF)
    return hash_value


def write_link_build(fields: list[tuple]) -> int:
    """Records the fingerprint for the firmware and for the relay."""
    fingerprint = link_build_fingerprint(fields)
    LINK_BUILD_HEADER.write_text(
        f"""#pragma once

#include <cstdint>

namespace digiadv {{

// GENERATED by tools/build_digimon_db.py -- do not edit by hand.
//
// Fingerprint of the stat table and link protocol this build was compiled with.
// Incompatible builds are rejected at the handshake instead of desyncing.
constexpr std::uint32_t kExpectedBuildFingerprint = 0x{fingerprint:08X}u;

}}  // namespace digiadv
""",
        encoding="utf-8",
    )
    LINK_BUILD_JSON.write_text(
        f'{{"fingerprint": {fingerprint}, "fingerprint_hex": "0x{fingerprint:08X}", '
        f'"forms": {len(fields)}}}\n',
        encoding="utf-8",
    )
    return fingerprint


def write_battle_header(db: dict) -> dict:
    rows = []
    missing = 0
    stats = {"roster": 0, "humulos": 0, "dmc-v1": 0, "digiflip": 0, "manual": 0}
    medians = stage_power_medians(db)
    for rec in sorted(db["species"], key=lambda r: r["name"]):
        power, source = species_power(rec)
        if power is None:
            fallback = derived_power(rec, medians)
            if fallback is None:
                missing += 1
                continue
            power, source = fallback, "derived"
        if source not in stats:
            stats[source] = 0
        stats[source] += 1
        attr = (rec["attribute"] or "Free").lower()
        attr_id = {"vaccine": 0, "virus": 1, "data": 2}.get(attr, 3)
        rows.append(
            f'    {{"{rec["name"]}", {rec["stage"] if rec["stage"] is not None else 0}, '
            f"{attr_id}, {power}, {derive_hp(power)}}},"
        )
    body = "\n".join(rows)
    # Battle-only roster: no outgoing evolution and not a terminal form.
    # Reachability decides ownership. A line start is an egg or any Baby-tier
    # form, because the rosters carry no egg rows of their own; everything the
    # graph can reach from one of those is obtainable by the player, and the rest
    # is opponent-only. Derived from the data, so it cannot drift by hand.
    battle_only_rows = [
        f'    "{name}",' for name in db["derived"]["ownership"]["battleOnlyNames"]
    ]
    fighter_rows = [
        f'    "{rec["name"]}",'
        for rec in sorted(db["species"], key=lambda r: r["name"])
        if 3 <= (rec["stage"] or 0) <= 7
    ]
    BATTLE_HEADER.write_text(
        f"""#pragma once

#include <cstddef>
#include <cstdint>

namespace digiadv {{

// Combat stats per species. GENERATED by tools/build_digimon_db.py from
// data/digimon-db.json — do not edit by hand.
//
// `power` is real data (humulos charts, DMC Ver.1 basePower, Digiflip power).
// `hp` is NOT published by any source: reference implementations use a flat 24
// for every Digimon. Per-form health is an explicit project decision, so hp is
// derived as {BASE_HP} + power/10 clamped to [{BASE_HP}, {MAX_HP}] and must be
// treated as tuning, not as recovered data.
enum BattleAttribute : std::uint8_t {{ kAttrVaccine = 0, kAttrVirus = 1, kAttrData = 2, kAttrFree = 3 }};

struct BattleForm {{
  const char* name;
  std::uint8_t stage;
  std::uint8_t attribute;
  std::uint16_t power;
  std::uint16_t hp;
}};

constexpr BattleForm kBattleForms[] = {{
{body}
}};

constexpr std::size_t battle_form_count() {{
  return sizeof(kBattleForms) / sizeof(kBattleForms[0]);
}}

// Species that exist ONLY as local battle opponents: no chain in our data leads
// to them from a line start (an egg or a Baby-tier form), which is exactly the
// owner's rule — "unavailable to the user are the ones with no version that
// begins at an egg". GENERATED from the graph by reachability, not hand-listed.
constexpr const char* kBattleOnlyNames[] = {{
{chr(10).join(battle_only_rows)}
}};

constexpr std::size_t battle_only_count() {{
  return sizeof(kBattleOnlyNames) / sizeof(kBattleOnlyNames[0]);
}}

// Every species that may appear in a local battle: Child through Super Ultimate.
// Generated from the stage of each species, so any Digimon in the database is a
// fighter — including the opponent-only ones — while Baby I and Baby II never
// fight. Owner decision (2026-11-17).
constexpr const char* kFighterNames[] = {{
{chr(10).join(fighter_rows)}
}};

constexpr std::size_t fighter_count() {{
  return sizeof(kFighterNames) / sizeof(kFighterNames[0]);
}}

}} // namespace digiadv
""",
        encoding="utf-8",
    )
    return {"with_power": len(rows), "missing": missing, **stats}


MISSING_POWER_REPORT = DATA / "reports/missing-power.md"
REPORT_EVOLUTIONS = DATA / "reports/missing-evolutions.md"


def write_missing_evolution_report(db: dict) -> int:
    """Species that exist on a roster but have no outgoing evolution edge.

    Terminal stages are expected to have none; anything below Ultimate is a real
    gap in the source. Digiflip rules are listed only as leads — its graph is a
    different product and must not be imported as humulos data.
    """
    flips = {}
    for rec in db["species"]:
        entry = rec["records"].get("digiflip") or {}
        if entry.get("key"):
            flips[rec["name"]] = entry["key"]
    gaps = [r for r in db["species"] if not r["evolutions"] and (r["stage"] or 0) < 6]
    terminal = [r for r in db["species"] if not r["evolutions"] and (r["stage"] or 0) >= 6]

    lines = [
        "# Species without an outgoing evolution",
        "",
        f"- terminal forms with no further evolution (expected): **{len(terminal)}**",
        f"- forms below Ultimate with no outgoing edge (real gap): **{len(gaps)}**",
        "",
        "## Real gaps",
        "",
        "The source card for these species lists no Evolves To. Digiflip has an entry",
        "for some of them; those keys are shown as leads only, because that graph",
        "belongs to a different product and must be confirmed before import.",
        "",
        "| stage | species | attribute | Digiflip lead |",
        "|---|---|---|---|",
    ]
    for rec in sorted(gaps, key=lambda r: (r["stage"] or 0, r["name"])):
        lead = flips.get(rec["name"], "—")
        lines.append(f"| {rec['stageName']} | {rec['name']} | {rec['attribute'] or '—'} | {lead} |")
    REPORT_EVOLUTIONS.parent.mkdir(parents=True, exist_ok=True)
    REPORT_EVOLUTIONS.write_text("\n".join(lines) + "\n", encoding="utf-8")
    return len(gaps)


def write_missing_power_report(db: dict) -> int:
    overrides = load_power_overrides()
    missing = [r for r in db["species"] if species_power(r)[0] is None]
    by_stage: dict[str, list[dict]] = {}
    for rec in missing:
        by_stage.setdefault(rec["stageName"], []).append(rec)

    lines = [
        "# Species without a published power value",
        "",
        "No source publishes `power` for these species. They still fight: the build",
        "falls back to the **median power of their stage**, recorded as",
        "`derived-stage-median` so it is never mistaken for real data. To replace a",
        "fallback with a real number, add it to `data/power-overrides.json` (one entry",
        "per species name, exactly as written below) and rerun",
        "`tools/build_digimon_db.py`. Manual values are labelled `manual`.",
        "",
        f"- species with NO power and no derivable stage median: **{len(missing)}** of {len(db['species'])}",
        f"- stage medians used as fallback, marked `derived-stage-median`: measured below",
        f"- manual overrides currently loaded: **{len(overrides)}**",
        "",
    ]
    for stage in sorted(by_stage, key=lambda s: (s == "unknown", s)):
        group = by_stage[stage]
        lines.append(f"## {stage} ({len(group)})")
        lines.append("")
        for rec in sorted(group, key=lambda r: r["name"]):
            attr = rec["attribute"] or "attribute unknown"
            lines.append(f"- {rec['name']} — {attr}")
        lines.append("")

    lines += [
        "## Template",
        "",
        "```json",
        "{",
    ]
    for rec in sorted(missing, key=lambda r: r["name"])[:40]:
        lines.append(f'  "{rec["name"]}": null,')
    if len(missing) > 40:
        lines.append(f'  "… {len(missing) - 40} more, see the sections above"')
    lines += ["}", "```", ""]

    MISSING_POWER_REPORT.parent.mkdir(parents=True, exist_ok=True)
    MISSING_POWER_REPORT.write_text("\n".join(lines), encoding="utf-8")
    return len(missing)


JOGPRESS_HEADER = ROOT / "reconstructed/include/digiadv_jogress.h"


# Egg ids in the order the firmware exposes them: the five Digital Monster Color
# versions, then the themed Pendulum and later eggs. A jogress route is bound to an
# egg when the source and the target ship on the same device version, which is how the
# charts publish them: Greymon fuses into Cyberdramon and Big Mamemon on Metal Empire
# and into Asuramon and Metal Mamemon on Virus Busters, and a plain Digital Monster
# Color egg has none of those.
EGG_ANCHOR_ORDER = (
    "c1", "c2", "c3", "c4", "c5",
    "nspc", "dsac", "nsoc", "memc", "wguc", "vbuc",
    "cwac", "asec", "swac", "tbrc",
)


def releases_by_species() -> dict[str, set[str]]:
    """species name -> the device versions (anchors) it ships on."""
    out: dict[str, set[str]] = {}
    for anchor, names in load_roster_releases().items():
        for name in names:
            out.setdefault(name, set()).add(anchor)
    return out


# Egg ids in the order the firmware exposes them (egg_name_at). A row's `eggs` is now a
# 16-bit mask of these ids, because a route can belong to one version, several, or a
# whole family: Garurumon's Mammon fusion is Nightmare Soldiers only, while its Were
# Garurumon branch is published on both Nightmare Soldiers and Virus Busters.
ANCHOR_EGG_ID = {
    "c1": 0, "c2": 1, "c3": 2, "c4": 3, "c5": 4,
    "nspc": 5, "dsac": 6, "nsoc": 7, "memc": 8, "wguc": 9,
    "vbuc": 10, "cwac": 11, "asec": 12, "swac": 13, "tbrc": 14,
}
VER15_EGG_MASK = 0x001F
PENDULUM_EGG_MASK = 0x7FE0

EDGE_VERSIONS: dict = {}
PENC_KEY_BY_NAME: dict[str, str] = {}
EGG_NAME_TO_INDEX: dict[str, int] = {}


def load_egg_names() -> dict[str, int]:
    """Digitama display name -> egg id, from the chart pages' own list."""
    out: dict[str, int] = {}
    for _source, path in HUMULOS_PAGES.items():
        if not path.exists():
            continue
        payload = json.loads(read_text(path))
        for anchor, name in (payload.get("digitamas") or {}).items():
            egg = ANCHOR_EGG_ID.get(anchor)
            if egg is not None and name:
                out[name] = egg
    return out


def load_edge_versions() -> dict:
    """Per species key, the versions that publish each target (tools/parse_penc_versions.py)."""
    path = DATA / "sources/humulos/edge-versions.json"
    if not path.exists():
        return {}
    return json.loads(read_text(path))


def penc_egg_mask(src: str, dst: str) -> int | None:
    """Egg mask from the versions whose chart section publishes this edge, or None."""
    rows = EDGE_VERSIONS.get(PENC_KEY_BY_NAME.get(src, ""), {}).get("out", [])
    mask = 0
    for row in rows:
        if row.get("name") != dst:
            continue
        egg = ANCHOR_EGG_ID.get(row.get("anchor") or "")
        if egg is not None:
            mask |= 1 << egg
    return mask or None


def egg_mask_for_pair(by_name: dict[str, set[str]], source: str, target: str) -> int:
    """Bitmask of eggs on which this fusion exists, or 0 when it is not egg-bound.

    The chart's own sections decide first: a fusion printed under Virus Busters belongs
    to that Digitama and not to the whole Pendulum family. Only when the page carries no
    section for the pair does the roster overlap answer instead.
    """
    published = penc_egg_mask(source, target)
    if published:
        # Digital Monster Color has no Jogress at all, so a fusion never applies to a
        # Ver.1-5 egg even when both ends ship on one.
        return published & PENDULUM_EGG_MASK
    shared = by_name.get(source, set()) & by_name.get(target, set())
    mask = 0
    for egg_id, anchor in enumerate(EGG_ANCHOR_ORDER):
        if anchor in shared:
            mask |= 1 << egg_id
    return mask & PENDULUM_EGG_MASK


def collect_jogress(db: dict) -> list[dict]:
    """Every Jogress rule, with the shape it has in the data."""
    by_name = releases_by_species()
    out = []
    for rec in db["species"]:
        for edge in rec["evolutions"]:
            for product, slot in edge["byProduct"].items():
                parsed = slot.get("requirementsParsed") or {}
                for cand in [parsed] + (parsed.get("anyOf") or []):
                    rule = cand.get("jogressRule")
                    if not rule:
                        continue
                    out.append({"from": rec["name"], "to": edge["to"],
                                "eggs": egg_mask_for_pair(by_name, rec["name"], edge["to"]),
                                **rule})
    for entry in load_curated_extra()[0]:
        eggs = 0
        for anchor in entry.get("eggs") or []:
            egg = ANCHOR_EGG_ID.get(str(anchor).lower())
            if egg is not None:
                eggs |= 1 << egg
        out.append({
            "from": entry["from"], "to": entry["to"],
            "kind": 1, "attributes": 0, "stage": 0,
            "partner": entry.get("partner"),
            "eggs": eggs or PENDULUM_EGG_MASK,
        })
    return out


# Which product's conditions describe a form when several exist. Our device is the
# DiGiADV line, so the reconstructed line comes first; Digital Monster Color is the
# closest published rule set, then the curated layer, then Pendulum.
# Owner decision (2026-11-18): quest mode is cut, so "Clear Area F of Quest Mode as
# <species>" becomes "at least this many battles against a real person".
QUEST_LINK_BATTLES_REQUIRED = 20

EVOLUTION_PRODUCT_ORDER = (
    "digiad-line",
    "dmc",
    "curated:two-sources",
    "curated:humulos-vb",
    "curated:line-inference",
    "penc",
)

# Conditions the model can evaluate and therefore emits as bounds.
EVOLUTION_CONDITIONS = (
    "careMistakes",
    "trainingCount",
    "currentStageBattles",
    "sleepDisturbances",
    "winRatioMinPercent",
    # Owner definitions (2026-11-18) made these computable: Condition derives from
    # the care-mistake count, Effort from trainings plus battles.
    "conditionHearts",
    "effortHearts",
    # Owner decision to implement the counter: a feed given while the hunger meter
    # is full increments it, per form. That makes the 20 Digital Monster Color
    # branches that gate on overfeeding reachable.
    "overfeedCount",
)

# Conditions that carry a meaning the model has no faithful field for. An edge with
# any of these is marked BLOCKED rather than silently stripped: dropping the term
# would turn a conditional branch into an unconditional one, and an unconditional
# branch is chosen as the fallback whenever nothing else matches. That is precisely
# how a form could be reached through conditions that were never checked.
#
#   conditionHearts / effortHearts — the model has hunger/strength hearts and EV
#                                    pools, but neither is the same counter.
#   overfeedCount                  — overfeeding is not modelled.
#   questModeArea / questModeAs    — replaced by the owner's rule: 20+ battles
#                                    against a real person (link_min/max).
#   modeChange                     — a Mode form is a device action, not a timed
#                                    evolution.
#   winRatioChance                 — not a threshold: it says the ratio is rolled,
#                                    which the model already does, so it is ignored
#                                    on purpose and does NOT block the edge.
EVOLUTION_HARMLESS = ("winRatioChance",)


def collect_evolutions(db: dict) -> list[dict]:
    """Evolution edges with the conditions our model can check.

    A branch can be published by more than one product family, with different
    requirements on each: Garurumon asks for care mistakes and training on the Ver.1-5
    eggs and for Condition/Effort hearts on the Pendulum ones. Keeping only the
    highest-priority product threw the other family's rule away, and once branches are
    scoped to an egg family that turned into a branch the pet simply could not take.
    So every family that publishes conditions gets its own rows, each carrying its egg
    scope; identical rows are collapsed.

    A branch published as alternatives ("0-3 Care Mistakes, 32+ Training OR 4+ ...")
    becomes one rule per alternative: collapsing them into one row used to drop every
    bound, which made the branch unconditional in the model and printed "no extra
    terms" while the card listed several.
    """
    by_pair: dict[tuple[str, str], list[dict]] = {}
    excluded_edges: list[tuple[str, str]] = []
    global SPECIES_EGGS, EDGE_VERSIONS, PENC_KEY_BY_NAME, EGG_NAME_TO_INDEX
    SPECIES_EGGS = load_species_eggs()
    if not EGG_NAME_TO_INDEX:
        EGG_NAME_TO_INDEX = load_egg_names()
    if not EDGE_VERSIONS:
        EDGE_VERSIONS = load_edge_versions()
        PENC_KEY_BY_NAME.clear()
        roster = json.loads(read_text(HUMULOS_PAGES["humulos-penc"])).get("species") or []
        for row in roster:
            PENC_KEY_BY_NAME.setdefault(row.get("name") or "", row.get("key") or "")

    def fields_from(parsed: dict) -> dict | None:
        fields: dict = {}
        for key in EVOLUTION_CONDITIONS:
            if key not in parsed:
                continue
            value = parsed[key]
            if isinstance(value, list) and len(value) == 2:
                fields[key] = (int(value[0]), int(value[1]))
            elif isinstance(value, int):
                fields[key] = (int(value), 999)
        if "slotUnlocked" in parsed:
            fields["slot"] = (int(parsed["slotUnlocked"]), 1)
        elif "slotNotUnlocked" in parsed:
            fields["slot"] = (int(parsed["slotNotUnlocked"]), 0)
        # Quest mode is replaced by the owner's rule: 20 or more battles against a
        # real person stand in for "clear Area F".
        if any(key in parsed for key in ("questModeArea", "questModeAs")):
            fields["link"] = (QUEST_LINK_BATTLES_REQUIRED, 999)
        if "modeChange" in parsed:
            return None
        blocked = 0
        for key in parsed:
            if key in EVOLUTION_CONDITIONS or key in EVOLUTION_HARMLESS:
                continue
            if key in ("slotUnlocked", "slotNotUnlocked"):
                continue
            if key in ("questModeArea", "questModeAs"):
                continue
            blocked = 1
            break
        fields["blocked"] = blocked
        return fields

    def family_of(product: str) -> int:
        if product == "dmc":
            return VER15_EGG_MASK
        if product == "penc":
            return PENDULUM_EGG_MASK
        return 0            # our own line and the curated layer: unbound

    def egg_scope(product: str, src: str, dst: str) -> int:
        """`eggs` bits: the Digitama ids that publish this route, 0 when unbound.

        A Pendulum row is narrowed to the versions its chart section names, because the
        published routes differ per version: Garurumon fuses into Mammon on Nightmare
        Soldiers and into Metal Mamemon on Virus Busters, and a family-wide mask let a
        Nightmare Soldiers pet take the Virus Busters fusion. A curated edge is narrower
        still and names the single release it is continuity inside.
        """
        if product.startswith("humulos:") and product.endswith(":digitama"):
            # An egg-to-baby row belongs to that one Digitama. Unbound meant "every egg",
            # so Yukimi Botamon hatched from nine of them and had to be pruned back.
            anchor = product.split(":")[1]
            return 1 << ANCHOR_EGG_ID[anchor] if anchor in ANCHOR_EGG_ID else 0
        if product == "penc":
            # A row out of a Digitama itself belongs to that egg, whatever product key the
            # chart used for it: a family-wide mask let Yukimi Botamon hatch from nine
            # eggs it has nothing to do with.
            if src in EGG_NAME_TO_INDEX:
                return 1 << EGG_NAME_TO_INDEX[src]
            mask = penc_egg_mask(src, dst)
            if mask:
                return mask
            # No chart section for the pair (the species page is not cached), so fall back
            # to the one Pendulum version the source ships on; the family mask came first
            # and let a VBuC baby hatch from nine eggs.
            egg = release_egg_index(src)
            if egg is not None:
                return 1 << egg
            return PENDULUM_EGG_MASK
        if product.startswith("curated:"):
            tier = product.split(":", 1)[1]
            if tier == "humulos-vb":
                # A Vital Bracelet card is a different device, not one of our Digitama:
                # the fusion it describes (Coronamon -> Leomon) is not a route any of our
                # eggs publish. Bit 15 names that, so the row stays listed for the record
                # but no pet can take it. Its old home was the Species egg, where the pet
                # landed on a form with no route forward.
                return 0x8000
            egg = curated_egg_scope(src, dst, tier)
            return (1 << egg) if egg is not None else 0
        return family_of(product)

    def priority_of(product: str) -> int:
        return 0 if product == "digiad-line" else (2 if product == "penc" else 1)

    for rec in sorted(db["species"], key=lambda r: r["name"]):
        for edge in rec.get("evolutions", []):
            target = edge.get("to")
            if not target:
                continue
            products = edge.get("byProduct", {})
            pair = (rec["name"], target)
            bucket = by_pair.setdefault(pair, [])
            stated = False
            # A Jogress row stays in this table on purpose: the EVOLUTION card lists
            # fusions by scanning it for pairs `evolution_requires_jogress` accepts, and
            # next_species_for refuses them, so they can never be taken as an automatic
            # branch. They carry no conditions because the partner is the requirement.
            # Egg-to-baby edges carry a product key of their own
            # ("humulos:vbuc:digitama"), which is not in the priority order; they still
            # publish a real route and must not be skipped.
            ordered = [p for p in EVOLUTION_PRODUCT_ORDER if p in products]
            ordered += sorted(p for p in products if p not in EVOLUTION_PRODUCT_ORDER)
            for product in ordered:
                if product not in products:
                    continue
                parsed_doc = (products[product].get("requirementsParsed") or {})
                is_jogress_clause = bool(parsed_doc.get("jogress") or parsed_doc.get("jogressRule")) \
                    and not (parsed_doc.get("anyOf") or parsed_doc.get("all"))
                clauses = [c.get("all") or {} for c in (parsed_doc.get("anyOf") or [])]
                if len(clauses) <= 1:
                    clauses = [parsed_doc.get("all") or {}]
                # A product that lists the branch but prints no conditions still
                # publishes the route: it has to exist for pets from that egg family,
                # otherwise the other family's row is the only one and it does not
                # apply to them. Our own line is the exception: its bare edge is only a
                # fallback, and keeping it unconditionally made every other Agumon
                # branch unreachable because the line wins on priority.
                if product == "digiad-line" and not any(clauses):
                    continue
                stated = True
                for parsed in clauses:
                    fields = fields_from(parsed)
                    if fields is None:
                        excluded_edges.append(pair)
                        break
                    if is_jogress_clause:
                        # The row exists so the card can list the fusion, but it is not an
                        # automatic branch: a partner is not a counter the stage clock can
                        # satisfy. Marked here because one pair can be BOTH (Garurumon ->
                        # Metal Mamemon is a Ver.2 evolution by battles and a fusion), and
                        # a name lookup hid the evolution too.
                        fields["jogress"] = True
                    fields["priority"] = priority_of(product)
                    fields["eggs"] = egg_scope(product, rec["name"], target)
                    if fields not in bucket:
                        bucket.append(fields)
            if not stated and not bucket:
                # Nobody states conditions: keep one unconditional row so the branch
                # still exists, tagged with the highest-priority product that lists it.
                for product in EVOLUTION_PRODUCT_ORDER:
                    if product not in products:
                        continue
                    fields = fields_from({})
                    if fields is None:
                        excluded_edges.append(pair)
                        break
                    fields["priority"] = priority_of(product)
                    fields["eggs"] = egg_scope(product, rec["name"], target)
                    if fields not in bucket:
                        bucket.append(fields)
                    break
    if excluded_edges:
        EXCLUDED_EVOLUTIONS.write_text(
            "# Evolution edges excluded by decision\n\n"
            "Mode forms are not timed evolutions: they are the M action, produced\n"
            "from kModeChanges. Jogress routes stay here because the EVOLUTION card\n"
            "lists them from this table; they are never taken automatically.\n"
            "Quest-mode edges are NOT here — they were replaced by the owner's rule\n"
            "(20+ battles against a real person).\n\n"
            + "\n".join(f"- {a} -> {b}" for a, b in sorted(set(excluded_edges)))
            + "\n",
            encoding="utf-8",
        )
    out = []
    for (src, dst) in sorted(by_pair):
        for fields in by_pair[(src, dst)]:
            out.append({"from": src, "to": dst, **fields})
    dual = {}
    for rec in db["species"]:
        product_stages = (rec.get("records") or {}).get("productStages") or {}
        dmc_stage = product_stages.get("humulos-dmc")
        pend_stage = product_stages.get("humulos-penc")
        if dmc_stage is not None and pend_stage is not None and dmc_stage != pend_stage:
            dual[rec["name"]] = (dmc_stage, pend_stage)
    # Owner-specified fusions need a row here too: the EVOLUTION card lists the Jogress
    # block by scanning this table for the flagged rows.
    for entry in load_curated_extra()[0]:
        eggs = 0
        for anchor in entry.get("eggs") or []:
            egg = ANCHOR_EGG_ID.get(str(anchor).lower())
            if egg is not None:
                eggs |= 1 << egg
        out.append({"from": entry["from"], "to": entry["to"], "blocked": 0,
                    "priority": 1, "eggs": eggs or PENDULUM_EGG_MASK, "jogress": True})
    prune_dead_end_versions(out, {rec["name"]: rec["stage"] for rec in db["species"]}, dual)
    return out


def prune_dead_end_versions(rules: list[dict], stages: dict[str, int],
                            dual: dict[str, tuple[int, int]] | None = None) -> int:
    """Drop a version from a row when that version has no continuation for the target.

    Narrowing to the published versions exposed a gap the flat data hid: the Celestial
    Walker chart publishes Mokumon -> Peti Meramon but its own card for Peti Meramon is a
    stub, so a pet taking that route on Celestial Walker would sit on a form with no way
    forward. Rather than inventing the missing rows, the route is withdrawn for that
    version only (it stays on the versions that publish a continuation) and the decision
    is written to a report. Nothing is widened: widening a row back to its family is what
    let a Nightmare Soldiers pet take Virus Busters routes in the first place.
    """
    egg_names = [
        "Ver.1 Digitama", "Ver.2 Digitama", "Ver.3 Digitama", "Ver.4 Digitama",
        "Ver.5 Digitama", "Nature Spirits Digitama", "Deep Savers Digitama",
        "Nightmare Soldiers Digitama", "Metal Empire Digitama", "Wind Guardians Digitama",
        "Virus Busters Digitama", "Celestial Walker Digitama", "Astral Sentinel Digitama",
        "Saiyu Warriors Digitama", "Toho Braves Digitama",
    ]
    dual = dual or {}

    def stage_for(name: str, egg: int) -> int | None:
        # A dual-stage species counts differently per family (Whamon is IV on Ver.1-5 and
        # V on the Pendulum), and judging it by the catalog value pruned real routes.
        if name in dual:
            return dual[name][0] if egg < 5 else dual[name][1]
        return stages.get(name)
    pruned: list[tuple[str, str, str]] = []
    for _round in range(8):
        by_from: dict[str, list[dict]] = {}
        for r in rules:
            by_from.setdefault(r["from"], []).append(r)
        changed = False
        for egg, egg_name in enumerate(egg_names):
            bit = 1 << egg
            for r in rules:
                if not (r.get("eggs") & bit):
                    continue
                if r.get("blocked") or r.get("jogress"):
                    continue
                stage = stage_for(r["to"], egg)
                if stage is None or stage < 1 or stage >= 6:
                    continue
                following = [x for x in by_from.get(r["to"], [])
                             if stage_for(x["to"], egg) == stage + 1
                             and not x.get("blocked") and not x.get("jogress")]
                if not following:
                    continue      # nothing published at all: a final form, not a gap
                if any((not x.get("eggs")) or (x["eggs"] & bit) for x in following):
                    continue
                r["eggs"] &= ~bit
                pruned.append((r["from"], r["to"], egg_name))
                changed = True
        if not changed:
            break
    if pruned:
        path = DATA / "reports/pruned-by-version.md"
        lines = ["# Routes withdrawn for one version", "",
                 "The chart publishes the route but its card for the target is a stub, so",
                 "that version has no continuation. Withdrawn there only; still listed for",
                 "the versions that do continue.", ""]
        lines += sorted(f"- {a} -> {b} on {egg}" for a, b, egg in set(pruned))
        path.write_text("\n".join(lines) + "\n", encoding="utf-8")
        print(f"  withdrew {len(set(pruned))} route/version pairs (see {path.name})")
    return len(pruned)


def write_evolution_header(db: dict) -> list[dict]:
    rules = collect_evolutions(db)
    rows = []
    for rule in rules:
        def bound(key: str) -> tuple[int, int]:
            return rule.get(key, (0, 0))

        def present(key: str) -> int:
            return 1 if key in rule else 0

        care = bound("careMistakes")
        train = bound("trainingCount")
        battles = bound("currentStageBattles")
        disturb = bound("sleepDisturbances")
        overfeed = bound("overfeedCount")
        link = rule.get("link", (0, 0))
        cond = bound("conditionHearts")
        effort = bound("effortHearts")
        win = bound("winRatioMinPercent")
        jogress_bit = 1 << 10 if rule.get("jogress") else 0
        flags = (present("careMistakes") | present("trainingCount") << 1 |
                 present("currentStageBattles") << 2 | present("sleepDisturbances") << 3 |
                 present("conditionHearts") << 4 | present("effortHearts") << 5 |
                 present("winRatioMinPercent") << 6 | rule.get("blocked", 0) << 7 |
                 present("overfeedCount") << 8 | (1 if "link" in rule else 0) << 9 |
                 jogress_bit)
        slot = rule.get("slot", (0, 0))
        priority = rule.get("priority", 1)
        rows.append(
            f'    {{"{rule["from"]}", "{rule["to"]}", {flags}, '
            f'{care[0]}, {care[1]}, {train[0]}, {train[1]}, '
            f'{battles[0]}, {battles[1]}, {disturb[0]}, {disturb[1]}, '
            f'{overfeed[0]}, {overfeed[1]}, {link[0]}, {link[1]}, {cond[0]}, {cond[1]}, {effort[0]}, {effort[1]}, '
            f'{win[0]}, {slot[0]}, {slot[1]}, {priority}, {rule.get("eggs", 0)}}},'
        )
    dual = []
    for rec in db["species"]:
        stages = (rec.get("records") or {}).get("productStages") or {}
        dmc_stage = stages.get("humulos-dmc")
        pend_stage = stages.get("humulos-penc")
        if dmc_stage is None or pend_stage is None or dmc_stage == pend_stage:
            continue
        dual.append(f'    {{"{rec["name"]}", {dmc_stage}, {pend_stage}}},\n')
    dual_rows = "".join(dual)
    EVOLUTION_HEADER.write_text(
        f"""#pragma once

#include <cstddef>
#include <cstdint>

namespace digiadv {{

// Evolution edges of one form into the next, with the conditions our model can
// evaluate. GENERATED by tools/build_digimon_db.py from data/digimon-db.json.
//
// `flags` says which bounds are meaningful: bit 0 care mistakes, 1 trainings,
// 2 battles in the current form, 3 sleep disturbances, 4 Condition hearts,
// 5 Effort hearts, 6 minimum win ratio in percent, 8 overfeeding, 9 battles
// against a real person. A bound that is not flagged is zero and must be
// ignored, otherwise it would read as "zero allowed".
//
// bit 7 (BLOCKED) means the source rule carried a requirement this model cannot
// check (quest mode, a Mode form). Such an edge must never be selected — not
// even as a fallback. Stripping the unknown term instead would turn a
// conditional branch into an unconditional one, and an unconditional branch wins
// exactly when nothing else matches.
//
// `slot_index`/`slot_state` are the version-slot condition (0 = no gate; a slot
// index of 6 or 7 with state 1 = must be unlocked, 0 = must be locked).
struct EvolutionRule {{
  const char* from;
  const char* to;
  std::uint16_t flags;
  std::uint16_t care_min, care_max;
  std::uint16_t train_min, train_max;
  std::uint16_t battle_min, battle_max;
  std::uint16_t disturb_min, disturb_max;
  std::uint16_t overfeed_min, overfeed_max;
  // Battles against a real person (lifetime), which is what stands in for the
  // excluded quest mode.
  std::uint16_t link_min, link_max;
  std::uint16_t condition_min, condition_max;
  std::uint16_t effort_min, effort_max;
  // A percentage (0..100): the meter it is compared against is permille, so the
  // comparison multiplies by ten. One byte keeps the table inside the app slot.
  std::uint8_t win_ratio_min;
  std::uint8_t slot_index;
  std::uint8_t slot_state;
  // 0 = the device's own line, 1 = curated / Digital Monster Color, 2 = Pendulum.
  // Lower wins when several branches match.
  std::uint8_t priority;
  // Which Digitama publishes this branch, as a mask of the egg ids egg_name_at()
  // exposes: 0 unbound, 0x001F the Ver.1-5 family, 0x7FE0 the whole Pendulum family,
  // or any set of single versions (Garurumon's Mammon fusion is Nightmare Soldiers
  // only). Broad enough to be exact, because one family-wide mask let a Nightmare
  // Soldiers pet take a Virus Busters route.
  std::uint16_t eggs;
}};

constexpr EvolutionRule kEvolutionRules[] = {{
{chr(10).join(rows)}
}};

constexpr std::size_t evolution_rule_count() {{
  return sizeof(kEvolutionRules) / sizeof(kEvolutionRules[0]);
}}

// A handful of species sit on a different stage depending on the product they ship on:
// Whamon is an Adult on Digital Monster Color Ver.2 and a Perfect on the Pendulum. One
// catalog stage cannot describe both, and a pet whose stage was raised by the other
// product's value had no row into the next stage at all (a Ver.2 Whamon could never
// evolve). The pet's Digitama decides which one applies.
struct SpeciesStageByFamily {{
  const char* name;
  std::uint8_t dmc_stage;    // Ver.1-5 eggs (ids 0..4)
  std::uint8_t pend_stage;   // Pendulum eggs (ids 5..14)
}};
constexpr SpeciesStageByFamily kDualStageSpecies[] = {{
{dual_rows}}};
constexpr std::size_t dual_stage_count() {{
  return sizeof(kDualStageSpecies) / sizeof(kDualStageSpecies[0]);
}}

}} // namespace digiadv
""",
        encoding="utf-8",
    )
    return rules


def write_jogress_header(db: dict) -> list[dict]:
    rules = collect_jogress(db)
    rows = []
    for rule in rules:
        if rule["kind"] == "attribute":
            rows.append(
                f'    {{"{rule["from"]}", "{rule["to"]}", 0, {rule["attributeMask"]}, '
                f'{rule["stage"]}, nullptr, {rule["eggs"]}}},'
            )
        else:
            partner = rule["partner"].replace('"', '\\"')
            rows.append(
                f'    {{"{rule["from"]}", "{rule["to"]}", 1, 0, 0, "{partner}", '
                f'{rule["eggs"]}}},'
            )
    JOGPRESS_HEADER.write_text(
        f"""#pragma once

#include <cstddef>
#include <cstdint>

#include "digiadv_local.h"  // JogressRule lives in the model, not here

namespace digiadv {{

// Jogress rules recovered from humulos. Two shapes occur:
//   kind 0 — the partner only has to match an attribute mask at a stage
//            ("Vaccine Stage IV", "Data or Virus Stage V");
//   kind 1 — a named partner from a specific product ("Mugendramon from Ver.5").
// Attribute mask bits: 1 Vaccine, 2 Virus, 4 Data, 8 Free.
// GENERATED by tools/build_digimon_db.py from data/digimon-db.json.
constexpr JogressRule kJogressRules[] = {{
{chr(10).join(rows)}
}};

constexpr std::size_t jogress_rule_count() {{
  return sizeof(kJogressRules) / sizeof(kJogressRules[0]);
}}

}} // namespace digiadv
""",
        encoding="utf-8",
    )
    return rules


def write_report(db: dict) -> None:
    sp = db["species"]
    total = len(sp)
    with_evo = sum(1 for r in sp if r["evolutions"])
    def slot_any(r, pred):
        return any(pred(slot) for e in r["evolutions"] for slot in e["byProduct"].values())

    with_required = sum(1 for r in sp if slot_any(r, lambda s: s.get("requirementsParsed"))) 
    with_text_required = sum(1 for r in sp if slot_any(r, lambda s: s.get("requirementsText")))
    with_crosscheck = sum(1 for r in sp if slot_any(r, lambda s: s.get("crossCheck")))
    with_anims = sum(
        1
        for r in sp
        for recs in r["records"].values()
        if isinstance(recs, list) and any(rec.get("animations") for rec in recs)
    )
    edges_total = sum(len(r["evolutions"]) for r in sp)
    all_edges = [e for r in sp for e in r["evolutions"]]
    slots = [slot for e in all_edges for slot in e["byProduct"].values()]
    parsed_clean = sum(
        1 for sl in slots
        if sl.get("requirementsParsed") and not sl["requirementsParsed"].get("unparsed")
    )
    parsed_partial = sum(
        1 for sl in slots
        if sl.get("requirementsParsed") and sl["requirementsParsed"].get("unparsed")
    )
    unparsed_edges = [sl for sl in slots if not sl.get("requirementsParsed")]
    with_dmc = sum(1 for r in sp if "dmcV1" in r["records"])
    with_flip = sum(1 for r in sp if "digiflip" in r["records"])
    in_line = sum(1 for r in sp if r["device"]["inOriginalLine"])
    multi = sum(1 for r in sp if len(r["sources"]) > 1)
    by_stage: dict[str, int] = {}
    for r in sp:
        by_stage[r["stageName"]] = by_stage.get(r["stageName"], 0) + 1

    lines = [
        "# Digimon database coverage",
        "",
        f"Generated by `tools/build_digimon_db.py`. Species: **{total}**.",
        "",
        "| metric | count |",
        "|---|---|",
        f"| species | {total} |",
        f"| present in more than one source | {multi} |",
        f"| with any evolution edge | {with_evo} |",
        f"| evolution edges (all sources) | {edges_total} |",
        f"| with parsed requirement structure | {with_required} |",
        f"| with written requirement text | {with_text_required} |",
        f"| with independent cross-check (DMC Ver.1) | {with_crosscheck} |",
        f"| with sprite animation frames | {with_anims} |",
        f"| product-scoped requirement sets | {len(slots)} |",
        f"| parsed into structure, complete | {parsed_clean} |",
        f"| parsed, with leftover prose | {parsed_partial} |",
        f"| with no prose to parse | {len(unparsed_edges)} |",
        f"| with DMC Ver.1 detail record | {with_dmc} |",
        f"| with Digiflip cross-reference | {with_flip} |",
        f"| in the original digiad line | {in_line} |",
        "",
        "## By stage",
        "",
        "| stage | count |",
        "|---|---|",
    ]
    for stage, count in sorted(by_stage.items(), key=lambda kv: (kv[0] == "unknown", len(kv[0]), kv[0])):
        lines.append(f"| {stage} | {count} |")

    # The roster lists some species twice under different spellings
    # ("Yukimi Botamon" and "Yukimibotamon"). They are kept as separate rows so
    # no source row is silently dropped; the report names them for a human to
    # decide about, since merging them is an editorial call, not a data one.
    squashed: dict[str, list[str]] = {}
    for r in sp:
        squashed.setdefault(re.sub(r"[^a-z0-9]+", "", r["name"].lower()), []).append(r["name"])
    dupes = {k: v for k, v in squashed.items() if len(v) > 1}

    gaps = [r["name"] for r in sp if not r["evolutions"] and r["stage"] not in (7, 8)]
    lines += ["", "## Probable duplicate spellings", ""]
    if dupes:
        lines.append("These look like one species written twice. Kept as separate rows for now:")
        lines.append("")
        for names in dupes.values():
            lines.append(f"- {' / '.join(names)}")
    else:
        lines.append("None found.")

    lines += [
        "",
        "## Where requirements come from",
        "",
        "Conditions come from humulos only, by owner rule (2026-11-17): "
        f"{with_text_required} species carry written conditions and {with_required} of them "
        "now parse into structure. DMC Ver.1 structured ranges are kept as `crossCheck` and "
        "are never used as conditions; they exist to verify the prose parser, which "
        "reproduces them on all 23 comparable product-scoped edges.",
        "",
        "Conditions are scoped per product. The same transition can read "
        "\"0-3 Care Mistakes, 32+ Training\" on DMC and \"1+ Condition Hearts, 4 Effort "
        "Hearts\" on Pendulum Color, so folding them into one alternative list would have "
        "claimed either rule works.",
        "",
        "## Largest gap",
        "",
        f"{len(gaps)} species have no evolution edge at all.",
    ]
    REPORT_PATH.parent.mkdir(parents=True, exist_ok=True)
    REPORT_PATH.write_text("\n".join(lines) + "\n", encoding="utf-8")


def refresh_ownership(db: dict) -> dict:
    """Recompute which species a player can obtain, into db["derived"]["ownership"].

    A full source build already did this inline; the --from-db path did not, so the
    battle-only roster kept whatever the last source build produced. Grace Novamon and
    Apollomon Whispered stayed marked opponent-only after their routes existed.

    Reachable = anything an egg or Baby-tier form leads to, plus what the player reaches
    through a fusion (Partner screen) or a Mode Change (M key), and everything those
    forms then evolve into.
    """
    by_name = {rec["name"]: rec for rec in db["species"]}
    roots = [n for n, rec in by_name.items() if (rec.get("stage") or 0) <= 2]
    reachable = set(roots)
    stack = list(roots)

    def walk() -> None:
        while stack:
            current = stack.pop()
            for edge in by_name[current].get("evolutions", []):
                target = edge.get("to")
                if target in by_name and target not in reachable:
                    reachable.add(target)
                    stack.append(target)

    walk()
    jogs, modes = load_curated_extra()
    for entry in jogs + modes:
        for name in (entry.get("from"), entry.get("to")):
            if name in by_name and name not in reachable:
                reachable.add(name)
                stack.append(name)
    walk()
    battle_only = [rec["name"] for rec in sorted(db["species"], key=lambda r: r["name"])
                   if rec["name"] not in reachable]
    ownership = {
        "rule": "reachable from an egg or Baby-tier line start, a fusion, or a Mode Change",
        "playable": len(reachable),
        "battleOnly": len(battle_only),
        "battleOnlyNames": battle_only,
    }
    db.setdefault("derived", {})["ownership"] = ownership
    return ownership


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--check-header", action="store_true")
    ap.add_argument("--from-db", action="store_true",
                    help="compare headers against the committed data/digimon-db.json "
                         "instead of rebuilding it from sources (CI without the "
                         "optional third-party source tree)")
    ap.add_argument("--emit-header", action="store_true")
    ap.add_argument("--emit-needs-header", action="store_true")
    args = ap.parse_args()

    if args.emit_needs_header:
        db = json.loads(read_text(DB_PATH))
        count = write_hunger_header(db)
        print(f"regenerated reconstructed/include/digiadv_hunger_loss.h ({count} stage medians)")
        return 0

    db = json.loads(read_text(DB_PATH)) if args.from_db else build()
    # Ownership decides the battle-only roster the screen reads, so it is refreshed on
    # both paths instead of only when the sources are rebuilt.
    refresh_ownership(db)
    if args.check_header:
        wanted = header_lines(db)
        have = current_header_entries()
        aliases = load_aliases()
        renamed = []
        lost = []
        for row in have:
            if row in wanted:
                continue
            name = re.match(r'\s*\{"([^"]+)"', row)
            key = strict_key(name.group(1)) if name else ""
            if key in aliases:
                renamed.append(row)  # canonical spelling changed by design
            else:
                lost.append(row)
        added = [w for w in wanted if w not in have]
        print(f"database entries: {len(db['species'])}")
        print(f"header entries:   {len(have)}")
        print(f"header rows renamed by an alias (not a loss):  {len(renamed)}")
        print(f"header rows not reproduced by db (data loss):   {len(lost)}")
        print(f"db rows not yet in header (new sources):      {len(added)}")
        for line in lost[:6]:
            print("  LOST", line.strip())
        for line in added[:6]:
            print("  NEW ", line.strip())
        # Only data loss is a failure; extra rows come from the DMC and device
        # sources, which the original header never included.
        return 0 if not lost else 1

    DATA.mkdir(parents=True, exist_ok=True)
    DB_PATH.write_text(json.dumps(db, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    write_report(db)
    if args.emit_header:
        write_header(db)
        print(f"regenerated {CATALOG_HEADER.relative_to(ROOT)}")
    rules = write_mode_header(db)
    print(f"regenerated {MODE_HEADER.relative_to(ROOT)} ({len(rules)} mode changes)")
    evo_gaps = write_missing_evolution_report(db)
    print(f"wrote {REPORT_EVOLUTIONS.relative_to(ROOT)} ({evo_gaps} non-terminal gaps)")
    missing_power = write_missing_power_report(db)
    print(f"wrote {MISSING_POWER_REPORT.relative_to(ROOT)} ({missing_power} species lack power)")
    jogress = write_jogress_header(db)
    print(f"regenerated {JOGPRESS_HEADER.relative_to(ROOT)} ({len(jogress)} jogress rules)")
    battle = write_battle_header(db)
    print(f"regenerated {BATTLE_HEADER.relative_to(ROOT)} "
          f"({battle['with_power']} forms, {battle['missing']} without power)")
    evolutions = write_evolution_header(db)
    print(f"regenerated {EVOLUTION_HEADER.relative_to(ROOT)} ({len(evolutions)} evolution edges)")
    fields, _ = battle_form_rows(db)
    fingerprint = write_link_build(fields)
    print(f"wrote {LINK_BUILD_JSON.relative_to(ROOT)} (link build fingerprint 0x{fingerprint:08X})")
    print(f"wrote {DB_PATH.relative_to(ROOT)} ({len(db['species'])} species)")
    print(f"wrote {REPORT_PATH.relative_to(ROOT)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
