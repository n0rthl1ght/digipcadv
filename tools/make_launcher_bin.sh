#!/usr/bin/env bash
# Build a single merged image that M5 Launcher (and M5Burner / web.esphome.io)
# can install: bootloader at 0x0, partition table at 0x8000, app at 0x10000.
#
# Launcher's own installers expect one file starting at offset 0, not the three
# separate artifacts idf.py produces: bootloader, partition table and digipcadv.bin. Sizes come from the current build, so the
# merged file always matches the app partition in partitions_singleapp_large.csv
# (app at 0x10000, 0x177000 long, 8 MB flash).
set -euo pipefail
cd "$(dirname "$0")/.."

BUILD=cardputer-test-app-idf/build
ESP_PY=${ESP_PY:-$HOME/.espressif/python_env/idf5.3_py3.12_env/bin/python}
OUT=${1:-$BUILD/digipcadv-launcher.bin}

for f in "$BUILD/bootloader/bootloader.bin" "$BUILD/partition_table/partition-table.bin" \
         "$BUILD/digipcadv.bin"; do
  [ -f "$f" ] || { echo "missing $f -- run idf.py build first" >&2; exit 1; }
done

"$ESP_PY" -m esptool --chip esp32s3 merge_bin -o "$OUT" \
  --flash_mode dio --flash_freq 80m --flash_size 8MB \
  0x0 "$BUILD/bootloader/bootloader.bin" \
  0x8000 "$BUILD/partition_table/partition-table.bin" \
  0x10000 "$BUILD/digipcadv.bin"

ls -l "$OUT"
sha256sum "$OUT"
