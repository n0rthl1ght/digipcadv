# SD card layout

The card is optional for booting (built-in line art stands in), but everything
that makes the game look like the game lives there.

## Tree

```
/DigiADV/
  sprites/<slug>.bin     388 files, 4096 bytes each (2 frames × 32×32 RGB565)
  ref/<slug>.txt         388 reference sheets, wrapped to 38 columns
  save/pet0.bin          save mirror, written by the device
  save/pet1.bin          second slot, when a partner exists
  logs/session.log       event log, appended by the device
  logs/saveinfo.txt      written by SYSTEM → Save info
```

Everything is created by the device except `sprites/` and `ref/`.

## Format

**Sprites.** Little-endian RGB565, two 32×32 frames back to back (4096 bytes).
The colour key `0xF81F` (magenta) means transparent. The frame is drawn at 2× on
the home screen and elsewhere as needed.

**Slug rule.** Both the build tools and the firmware derive the same filename
from a species name: lowercase, every run of characters outside `[a-z0-9]`
becomes a single dash, no trailing dash.

```
Metal Greymon            -> metal-greymon.bin
Nature Spirits Digitama  -> nature-spirits-digitama.bin
Astral Sentinel Digitama -> astral-sentinel-digitama.bin
```

The firmware does not embed a name→file table; it computes the slug and tries the
file, falling back to built-in art.

**Card requirements.** FAT32 (exFAT is not mounted by the firmware), SDHC,
MBR partition table. Long filenames require `CONFIG_FATFS_LFN_HEAP=y`, which the
shipped defaults set.

## Generating the assets

The generated files are already committed under `data/sprites/sd/` and
`data/ref/`, so a fresh clone can stage a card immediately:

```bash
./tools/prepare_sd.sh          # -> build/sd-card, ready to copy
```

Rebuild them only when the catalogue or the art changes:

```bash
# 1. cache the roster pages (creates data/sources/...)
python3 tools/scrape_humulos.py

# 2. rebuild the database and the generated headers
python3 tools/build_digimon_db.py
python3 tools/build_digimon_db.py --emit-header

# 3. reference sheets from the database
python3 tools/build_reference.py

# 4. sprite frames -> RGB565 (input folder documented in the script header)
python3 tools/convert_sprites.py

# 5. lay them out with the slug names the firmware computes
python3 tools/build_sd_sprites.py

# 6. stage a ready-to-copy tree in build/sd-card
./tools/prepare_sd.sh
```

`prepare_sd.sh` also fails when the file count is below the number of species in
the database, which is how a half-built asset set gets caught.

Copy the **contents** of `build/sd-card` to the card root, so the card ends up
with `/DigiADV` at the top level. A common mistake is copying the folder itself
and ending up with `/DigiADV/DigiADV/...`.

## Self-check on the device

After a card change, power-cycle the device: the boot log and the session log
in `/DigiADV/logs/` report the mounted card and the sprite root:

```
card ok @25MHz | card absent
FAT16/FAT32 only
388 .bin files
first: astral-sentinel-digitama.bin
bg ok | bg missing
load <species>: ok | fail
```

Twenty-five MHz is tried first, ten as a fallback, because some cards dislike the
faster clock.

## Backgrounds and animations

`data/backdrops/sd/` holds the DAR1 backdrop pack: seventy-four files for the
forty-two scenes, all copied to `/DigiADV/backgrounds/`. `tools/build_backdrops.py`
downloads the published scene art, renders it with the chosen fit and writes both
the pack and the scene table the firmware compiles in
(`cardputer-test-app-idf/main/digiadv_backdrops.h`); `tools/check_backdrops.py`
validates every container and cross-checks the table against the pack, and
`run_all_checks.sh` fails the sweep if either disagrees.

The older DAJ1 set in `data/backgrounds/` (five hand-built scenes, sixteen colours,
four bits per pixel) still loads, so a card that already has it keeps working;
`tools/build_backgrounds.py` and `tools/check_backgrounds.py` cover it unchanged.

Fit: the sources are 96×96 and the panel is 240×135. The owner compared an integer
×2 centred on the panel against ×2.5 and chose ×2.5 — the scene is scaled to 240
wide and the middle 135 rows are kept, so the art fills the screen and twenty-one
source rows are dropped above and below.

Day and night follow the pet, not the clock: an awake pet shows the scene's day art
(a scene with only dusk and night still reads as daytime), a sleeping pet shows the
night art. Scenes that publish no night file are darkened while the pet sleeps, so
every backdrop has a night look without inventing art the source does not ship. The
owner's rule, after the clock-based version was judged meaningless.

`data/animations/` holds the frame sets used by the evolution and battle screens.

## Why not put sprites in flash

388 species × 4096 bytes ≈ 1.5 MB of RGB565, and the app partition is 1.5 MB
total with the image already at 1.47 MB. The card is the only place they fit,
which is also why the firmware degrades to built-in art instead of refusing to
boot without it.
