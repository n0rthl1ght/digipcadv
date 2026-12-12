#!/usr/bin/env bash
# Comprehensive health check for the digipcadv reconstruction.
#
# Runs every gate in one pass and stops at the first failure, so "it works" means
# all of: host suites, data audit, catalog reproduction, sprite coverage, SD
# layout and a firmware build.
set -uo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
PY="${PY:-python3}"
fails=0
step() { printf '\n=== %s ===\n' "$1"; }
ok()   { printf '  OK   %s\n' "$1"; }
bad()  { printf '  FAIL %s\n' "$1"; fails=$((fails + 1)); }

step "1. host model suites"
if "$ROOT/reconstructed/run_host_tests.sh" >/tmp/check_suites.log 2>&1; then
  ok "$(grep -c ' ok$' /tmp/check_suites.log) suites passed"
else
  bad "host suites"; tail -20 /tmp/check_suites.log
fi

step "2. evolution audit"
if $PY tools/audit_evolutions.py >/tmp/check_audit.log 2>&1; then
  ok "all eight invariants hold"
  sed -n 's/^  - /  · /p' /tmp/check_audit.log
else
  bad "evolution audit"; tail -10 /tmp/check_audit.log
fi

step "2b. evolution table matches the database"
# The screen and the model read digiadv_evolutions.h; a row that lost a condition, or a
# branch that never reached the table, is a gameplay bug. Compare it with the database
# the reference cards are built from, so the two can never disagree.
if "$PY" tools/audit_evolution_table.py >/tmp/check_evotable.log 2>&1; then
  ok "$(grep -oE 'table rows: *[0-9]+' /tmp/check_evotable.log | head -1), no missing or extra rows"
else
  bad "evolution table vs database"; sed -n '1,12p' /tmp/check_evotable.log
fi

step "2c. every branch can actually be chosen"
# A row can match and still lose every time: next_species_for picks by priority and
# specificity, so an equal row later in the table never fired and the card advertised a
# route that could not happen. The audit searches a witness state per branch; the
# baseline in data/reports/branch-selection-known-dead.txt records the gaps that need
# source data we do not have (humulos publishes stub cards for some releases).
if $PY tools/audit_branch_selection.py >/tmp/check_selection.log 2>&1; then
  ok "$(grep -oE 'automatic branches: [0-9]+ +\| +selectable by some player state: [0-9]+' /tmp/check_selection.log | head -1)"
else
  bad "branch selection"; sed -n '1,12p' /tmp/check_selection.log
fi

step "2d. every reachable form can still advance"
# The Garurumon bug was one shape of this: a form whose rows into the next stage are not
# allowed for the egg the pet came from, so the card lists branches and none can be taken.
if $PY tools/audit_automatic_routes.py >/tmp/check_routes.log 2>&1; then
  ok "no form is stranded on its own Digitama"
else
  bad "stranded forms"; sed -n '1,12p' /tmp/check_routes.log
fi

step "3. catalog reproduces from the database"
# --from-db compares the generated headers against the committed catalogue, which
# is the check a clone can run: rebuilding from upstream sources needs the optional
# third-party source tree that this repository does not ship.
if $PY tools/build_digimon_db.py --check-header --from-db >/tmp/check_header.log 2>&1; then
  ok "no data loss"
  sed -n 's/^/  · /p' /tmp/check_header.log | head -6
else
  bad "catalog check"; tail -10 /tmp/check_header.log
fi

step "4. sprite coverage"
$PY - <<'PY'
import json, pathlib, sys
root = pathlib.Path('.')
manifest = json.loads((root / 'data/sprites/manifest.json').read_text())['species']
db = json.loads((root / 'data/digimon-db.json').read_text())['species']
missing = [n for n in (r['name'] for r in db) if n not in manifest]
bad_size = []
for name, info in manifest.items():
    path = root / info['file']
    if not path.exists():
        bad_size.append((name, 'missing file'))
        continue
    expected = 4096 if info.get('frames', 2) == 2 else 2048
    if path.stat().st_size != expected:
        bad_size.append((name, f"{path.stat().st_size} != {expected}"))
print(f"  · species: {len(db)} | in manifest: {len(manifest)}")
print(f"  · without sprite: {len(missing)} {missing[:3]}")
print(f"  · wrong size: {len(bad_size)} {bad_size[:3]}")
print(f"  · placeholders: {sum(1 for i in manifest.values() if i.get('placeholder'))}")
sys.exit(1 if (missing or bad_size) else 0)
PY
if [ $? -eq 0 ]; then ok "every species has a correctly sized sprite"; else bad "sprite coverage"; fi

step "4b. reference sheets"
ref_files=$(ls data/ref/*.txt 2>/dev/null | wc -l)
biggest=$(wc -L data/ref/*.txt 2>/dev/null | sort -n | tail -1 | awk '{print $1}')
# The expected count comes from the database, not a hard-coded 390: a species
# removed by decision must not read as a missing sheet.
species_count=$("$PY" -c "
import json, pathlib
print(len(json.loads(pathlib.Path('data/digimon-db.json').read_text())['species']))")
if [ "$ref_files" -ge "$species_count" ] && [ "${biggest:-0}" -le 38 ]; then
  ok "$ref_files sheets for $species_count species, widest line ${biggest:-0} cols"
else
  bad "reference sheets: $ref_files files, widest line ${biggest:-?}"
fi

step "5. SD layout"
sd_files=$(ls data/sprites/sd/*.bin 2>/dev/null | wc -l)
# Same reason as the sheets: the count follows the database, so removing a species
# by decision does not look like a missing file.
species_count=$("$PY" -c "
import json, pathlib
print(len(json.loads(pathlib.Path('data/digimon-db.json').read_text())['species']))")
if [ "$sd_files" -ge "$species_count" ]; then
  ok "$sd_files files ready for /DigiADV/sprites/"
else
  bad "SD layout has only $sd_files files"
fi

step "5b. link protocol over a real socket and the relay"
if timeout 180 "$ROOT/reconstructed/run_socket_link_test.sh" >/tmp/check_link.log 2>&1; then
  ok "$(grep -oE 'after [0-9]+ exchanges over the relay' /tmp/check_link.log | tail -1)"
else
  bad "socket link test"; tail -15 /tmp/check_link.log
fi

step "5c. relay forwards bytes unchanged"
if timeout 120 python3 tools/test_link_relay.py >/tmp/check_relay.log 2>&1; then
  ok "pairing, both directions, cleanup"
else
  bad "relay test"; tail -15 /tmp/check_relay.log
fi

step "5d. background containers"
if "$PY" tools/check_backgrounds.py >/tmp/check_bg.log 2>&1; then
  ok "$(grep -c 'OK ' /tmp/check_bg.log) legacy DAJ1 backgrounds valid"
else
  bad "legacy background containers"; cat /tmp/check_bg.log
fi
if "$PY" tools/check_backdrops.py >/tmp/check_bd.log 2>&1; then
  ok "$(grep -oE '[0-9]+/[0-9]+ DAR1 backdrops valid' /tmp/check_bd.log), $(grep -oE 'scenes in the firmware table: [0-9]+' /tmp/check_bd.log)"
else
  bad "backdrop pack"; cat /tmp/check_bd.log
fi

step "5e. every branch reachable by a player"
if "$PY" tools/audit_reachability.py >/tmp/check_reach.log 2>&1; then
  ok "$(grep -o 'reachable by one player: [0-9]*' /tmp/check_reach.log), $(grep -o 'second device (documented exception): [0-9]*' /tmp/check_reach.log)"
else
  bad "evolution branches that no player can reach"; cat /tmp/check_reach.log
fi

step "6. firmware build"
if ( cd cardputer-test-app-idf && idf.py build >/tmp/check_build.log 2>&1 ); then
  size=$(grep -oE 'digipcadv.bin binary size 0x[0-9a-f]+' /tmp/check_build.log | tail -1)
  ok "firmware built: ${size:-unknown size}"
else
  bad "firmware build"; tail -15 /tmp/check_build.log
fi

step "6a. the image fits its slot"
# The M5Launcher slot is 0x170000 bytes. The table grew past it once (a 16-bit egg mask)
# and every check still passed, because nothing compared the size with the partition.
size=$(stat -c %s cardputer-test-app-idf/build/digipcadv.bin)
limit=$((0x170000))
if [ "$size" -le "$limit" ]; then
  ok "image $size of $limit bytes (free $((limit - size)))"
else
  bad "image is $((size - limit)) bytes larger than the slot"
fi

step "6b. launcher image"
# M5 Launcher installs ONE merged image, and that file is produced by a separate
# script. It is not part of idf.py build, so every archive that shipped after a change
# carried the launcher from the day it was last merged — which is exactly how a fixed
# app kept running old code on the device. Rebuild it here and prove it carries the
# current app before the sweep can pass.
APP=cardputer-test-app-idf/build/digipcadv.bin
if ./tools/make_launcher_bin.sh >/tmp/check_launcher.log 2>&1; then
  app_size=$(stat -c%s "$APP")
  if cmp -s <(dd if=cardputer-test-app-idf/build/digipcadv-launcher.bin bs=1 \
                skip=$((0x10000)) count="$app_size" status=none) "$APP"; then
    ok "merged image carries the current app ($app_size bytes)"
  else
    bad "merged image does not carry the current app"
  fi
else
  bad "launcher merge"; tail -8 /tmp/check_launcher.log
fi

printf '\n===================================\n'
if [ "$fails" -eq 0 ]; then
  echo "RESULT: all checks passed"
else
  echo "RESULT: $fails check(s) failed"
fi
exit "$fails"
