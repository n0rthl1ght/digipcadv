#!/usr/bin/env bash
# Flashes the firmware to a Cardputer over USB.
#
# A FULL flash is required, not an app-only one: the app no longer fits the 1 MB
# single-app partition, so the image uses the 1.5 MB layout, and the partition
# table has to be written with it. idf.py flash writes bootloader, partition table
# and app together, which is exactly what is needed here.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
PROJECT="$ROOT/cardputer-test-app-idf"

# The device appears as /dev/ttyACM0 through usbipd, or as a USB serial bridge.
PORT="${PORT:-}"
if [ -z "$PORT" ]; then
  for candidate in /dev/ttyACM0 /dev/ttyACM1 /dev/ttyUSB0 /dev/ttyUSB1; do
    if [ -e "$candidate" ]; then PORT="$candidate"; break; fi
  done
fi

if [ -z "$PORT" ]; then
  cat >&2 <<'MSG'
no serial device found.

In an ADMIN PowerShell on Windows:
    usbipd list
    usbipd bind --busid <X-Y>        # once per device
    usbipd attach --wsl --busid <X-Y>

Then run this script again. The Cardputer shows up as a USB JTAG/serial device.
MSG
  exit 1
fi

echo "flashing $PROJECT to $PORT"
cd "$PROJECT"
# Build environment: any ESP-IDF that exports idf.py works. Set IDF_EXPORT to the
# export.sh of your installation if it is not already active in this shell.
if [ -n "${IDF_EXPORT:-}" ] && [ -f "$IDF_EXPORT" ]; then
  # shellcheck disable=SC1090
  source "$IDF_EXPORT" >/dev/null 2>&1
fi
if ! command -v idf.py >/dev/null 2>&1; then
  echo "idf.py not found: run the ESP-IDF export.sh first, or set IDF_EXPORT=/path/to/esp-idf/export.sh" >&2
  exit 1
fi
idf.py -p "$PORT" flash

cat <<MSG

flashed. first boot checklist on the serial console:
  digiadv: board=...        must name your board (Cardputer or Cardputer ADV)
  digiadv: sd sck=... cs=...  pins from the board table
  digiadv: board=... flash=8MB psram=...

watch it with:  idf.py -p $PORT monitor
MSG
