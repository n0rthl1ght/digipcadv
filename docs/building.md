# Building

Everything you need to go from a clone to a running Cardputer, plus the details
that are easy to get wrong.

## 1. Host tests (no hardware)

```bash
./reconstructed/run_host_tests.sh
```

The model is libc-free by design: the suites link against a tiny shim instead of
libc so the exact same code can run on the device and on a PC.

* **Normal machine:** the script uses `g++` from `PATH`.
* **Machine without multilib libstdc++** (what this project was developed on):
  build a sysroot'd g++, then point `HOST_GCC_ROOT` at it:

```bash
HOST_GCC_ROOT=/opt/host-gcc-root ./reconstructed/run_host_tests.sh
```

Expected output ends with `all suites passed`.

## 2. ESP-IDF

ESP-IDF **5.3.x**. Any 5.x that supports ESP32-S3 should work; the project was
developed against 5.3.2.

```bash
git clone -b v5.3.2 --recursive https://github.com/espressif/esp-idf.git
cd esp-idf && ./install.sh esp32s3 && cd -
. $PWD/esp-idf/export.sh
```

The Python environment used for `idf.py` must be the one IDF installed; a
mismatched `python3` is the most common cause of a confusing `idf.py` failure.

## 3. Build

```bash
cd cardputer-test-app-idf
idf.py set-target esp32s3      # first time only
idf.py build
```

The first build fetches `arduino-esp32`, `M5Unified` and `M5Cardputer` from
`main/idf_component.yml`. They land in `managed_components/`, which is ignored by
git. Offline builds work once that folder exists.

Sizes to watch:

* app image ≈ 1.47 MB, app partition 1.5 MB → about 4 % headroom;
* bootloader is tiny, the partition table is 3 KB.

`idf.py size-components` when you need to know what grew.

## 4. Flashing

### Full flash (first time, and after any partition change)

```bash
idf.py -p /dev/ttyACM0 flash
```

This writes bootloader + partition table + app. It is required because the
project uses the 1.5 MB single-app layout (`CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE`),
and an app-only write against an old 1 MB table is refused by esptool.

### App-only (routine updates)

```bash
esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  write_flash --flash_mode dio --flash_freq 80m --flash_size 8MB \
  0x10000 build/digipcadv.bin

esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  verify_flash 0x10000 build/digipcadv.bin
```

Always verify. A "Hash of data verified" during the write covers the transfer,
not the flash content; `verify_flash` reads it back.

### Windows / WSL

The device is a USB-Serial/JTAG interface. In WSL it has to be forwarded:

```powershell
usbipd list
usbipd bind --busid <BUSID>        # once per device
usbipd attach --wsl --busid <BUSID>
```

It appears as `/dev/ttyACM0` (sometimes `ttyACM1` after a reset). If the port
disappears, re-attach — replugging alone does not forward it.

### Serial console

```bash
idf.py -p /dev/ttyACM0 monitor
```

Boot lines worth seeing: `digiadv: board=...` (which board was detected),
`digiadv: sd sck=... cs=...`, and the SD self-check.

## 5. Single-file image for M5 Launcher / M5Burner

```bash
./tools/make_launcher_bin.sh           # -> cardputer-test-app-idf/build/digipcadv-launcher.bin
```

The merge is bootloader at `0x0`, partition table at `0x8000`, app at `0x10000`,
8 MB / dio / 80 MHz — the layout those installers expect.

Install it from the Launcher's SD browser or its WebUI.

### The Launcher caveat (read this before installing)

Launcher keeps its own partition table and its own NVS. Measured on a Cardputer
after a Launcher install:

```
nvs        @0x9000  0x5000
otadata    @0xe000  0x2000
app0       @0x10000 0x150000
coredump   @0x160000 0x10000
digiad     @0x170000 0x170000     <- this firmware's slot
```

Two consequences:

1. **Saves do not carry over between schemes.** The old NVS lives elsewhere (or
   was reformatted), so the app sees an empty store and starts from a fresh egg.
   The SD mirror (`/DigiADV/save/pet*.bin`) is exactly the fix: it survives
   partition-table changes, and the app restores from it on boot.
2. **The app must fit the app slot.** It is 1.47 MB, so the Launcher scheme needs
   an app partition of at least that size (Launcher allocates one per firmware).

To go back to a plain (non-Launcher) device, do a full `idf.py flash`; the boot
loader and table come back, and the SD mirror still has your pet.

## 6. Data pipeline

Only needed when the catalogue or the art changes:

```bash
python3 tools/scrape_humulos.py        # cache the public roster pages
python3 tools/build_digimon_db.py      # rebuild data/digimon-db.json
python3 tools/build_digimon_db.py --emit-header   # regenerate the C++ tables
python3 tools/build_digimon_db.py --check-header --from-db  # CI guard: tables match the db
python3 tools/audit_evolutions.py      # 8 invariants over the evolution graph
python3 tools/audit_reachability.py    # every branch reachable by a player
```

`--emit-header` rewrites:

```
reconstructed/include/digiadv_species_catalog.h
reconstructed/include/digiadv_evolutions.h
reconstructed/include/digiadv_jogress.h
reconstructed/include/digiadv_battle_stats.h
reconstructed/include/digiadv_mode_changes.h
```

Never hand-edit those; the next emit overwrites them.

## 7. Troubleshooting

| Symptom | Cause |
| --- | --- |
| `app partition is too small` | You are app-only flashing an image built for the 1.5 MB layout. Do a full flash. |
| `boot:0x23 (DOWNLOAD(USB/UART0))` forever | The chip is held in download mode; press RST, or power-cycle instead of replugging. |
| Blank screen, silent serial | Check the partition table on the device matches the build, and verify the app with `verify_flash`. |
| Sprites missing, built-in art shown | SD not mounted (exFAT?), wrong folder (`/DigiADV/sprites`), or files unpacked one level deeper. The session log in `/DigiADV/logs/` reports the mounted card and sprite root. |
| Pet reset after installing via Launcher | Expected once: NVS moved. Restore comes from the SD mirror if the card is present. |
| `monitor` resets the board into download mode | Use `idf.py monitor --no-reset`, or open the port with DTR/RTS deasserted. |
