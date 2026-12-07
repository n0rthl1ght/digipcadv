#!/usr/bin/env bash
# Assembles everything the Cardputer reads from its SD card, in the exact tree the
# firmware expects.
#
#   /DigiADV/sprites/<slug>.bin   one file per species, RGB565, two 32x32 frames
#   /DigiADV/ref/<slug>.txt       reference sheets, one per species
#   /DigiADV/backgrounds/*.bin    42 scenes as 74 DAR1 files (day/dusk/night splits)
#                                 plus the five legacy DAJ1 scenes
#   /DigiADV/logs/                created by the device itself on first boot
#
# The result is a plain folder: copy its CONTENTS to the card root, so the card
# ends up with /DigiADV at its top level.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/build/sd-card"
cd "$ROOT"

rm -rf "$OUT"
mkdir -p "$OUT/DigiADV/sprites" "$OUT/DigiADV/ref" "$OUT/DigiADV/backgrounds"

cp data/sprites/sd/*.bin "$OUT/DigiADV/sprites/"
cp data/ref/*.txt "$OUT/DigiADV/ref/"
# The firmware loads backdrops from the card and falls back to a flat colour without
# them, so they belong in the staged tree rather than in a manual step. The DAR1 pack is
# the real scene set; the old five DAJ1 files are copied too because cards in the wild
# still reference them by name.
cp data/backdrops/sd/*.bin "$OUT/DigiADV/backgrounds/"
cp data/backgrounds/sd/*.bin "$OUT/DigiADV/backgrounds/"

sprites=$(ls "$OUT/DigiADV/sprites" | wc -l)
refs=$(ls "$OUT/DigiADV/ref" | wc -l)
size=$(du -sh "$OUT" | cut -f1)

printf 'staged %s sprites, %s reference sheets and %s backdrops (%s)\n' "$sprites" "$refs" "$(ls "$OUT/DigiADV/backgrounds" | wc -l)" "$size"
printf 'source tree: %s\n' "$OUT"
printf '\ncopy the contents of that folder to the root of the SD card, then the card holds:\n'
printf '  /DigiADV/sprites/*.bin\n  /DigiADV/ref/*.txt\n  /DigiADV/backgrounds/*.bin\n'

# A cheap guard: the count follows the database, so removing a species by
# decision does not look like a missing file.
expected=$(python3 - <<'PY'
import json, pathlib
print(len(json.loads(pathlib.Path("data/digimon-db.json").read_text())["species"]))
PY
)
if [ "$sprites" -lt "$expected" ] || [ "$refs" -lt "$expected" ]; then
  printf '\nWARNING: fewer files than species (%s species, %s sprites, %s sheets)\n' \
    "$expected" "$sprites" "$refs" >&2
  exit 1
fi
printf 'every species has a sprite and a sheet (%s)\n' "$expected"
