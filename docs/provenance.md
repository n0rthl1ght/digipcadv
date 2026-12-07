# Provenance and licensing

## This project

A virtual pet for the M5Stack Cardputer and Cardputer ADV. The code is released
under the MIT licence in `LICENSE`. Digimon and Digital Monster are trademarks of
their respective owners; this is a fan project, not affiliated with, endorsed by,
or sponsored by Bandai, Toei, or M5Stack.

## What ships in this repository

| Path | What it is |
| --- | --- |
| `reconstructed/` | The game model. Original code. |
| `cardputer-test-app-idf/` | The firmware shell. Original code. |
| `data/digimon-db.json` | Species catalogue: names, stages, attributes, evolution conditions, jogress pairs. |
| `data/curated-evolutions.json`, `data/power-overrides.json`, `data/items.json` | Curated overrides and the item table. |
| `data/sources/` | The parsed roster and requirement data the catalogue is built from. |
| `data/sprites/sd/*.bin` | 388 sprite frames for the SD card. |
| `data/ref/*.txt` | 388 reference sheets for the catalogue screen. |
| `tools/` | Data pipeline, SD staging, flashing, the link relay, the art generator. |

## Art in the firmware

`cardputer-test-app-idf/main/digiadv_original_line.h`,
`digiadv_original_home_icons.h` and `digiadv_embedded_sprite.h` hold the fallback
art compiled into the image: the seven-form line (egg → WarGreymon), the seven
menu icons of the home strip, and one 16×16 frame. They are drawn when the SD
card is missing or a species has no file, so the device is never blank.

The owner of this project decided to ship that art. If you fork this and would
rather not carry it, `tools/make_placeholder_art.py` rewrites the same three
headers with neutral silhouettes and glyphs, keeping every symbol the firmware
needs; the game then has a plain fallback and the SD sprites do the real work.
`git checkout` on those files brings the originals back.

## Where the rules and the data came from

Rosters, evolution requirements, stages, attributes and power values were taken
from the public documentation at **[humulos.com](https://humulos.com/)** — the
Digital Monster Color and Digimon Pendulum Color device pages, together with the
sprite sheets those pages publish. The app therefore contains the evolution
branches published for **Digimon Color** (Digital Monster Color) and **Digimon
Pendulum Color**.

Fusions are version-bound in the sources: a Jogress exists only on the eggs whose
chart publishes it, so each rule carries the eggs it belongs to and the app offers
it to a pet hatched from one of them. That is why Greymon fuses into Cyberdramon and
Big Mamemon on the Metal Empire egg and into Asuramon and Metal Mamemon on Virus
Busters, while a plain Digital Monster Color egg has neither route.

Each record in `data/digimon-db.json` carries its source. Where the two devices
state different requirements for the same transition, both are kept and tagged
per product rather than merged, because merging them would claim that either rule
works, which is false. Requirements that no published source states are marked as
unknown instead of being invented.

**Some conditions were changed on purpose.** The published rules were standardised
in two ways. First, consistency: when the same transition is described differently
by the two devices, or a branch asks for a counter in units this model does not
use, the rule was restated in the terms every other branch uses. Second,
reachability: a few transitions are stated but cannot be reached by any pet a
player can actually raise — the counters they demand reset with each form, or the
sequence they require is not buildable — so their conditions were relaxed until
the branch is genuinely playable. Those edits live under `data/curated-*.json`
and are named in the catalogue; they are never mixed silently into scraped data,
so a reader can tell a published requirement from an adjusted one.

## Where the original binary came from

The original firmware this project studies was published as a bare binary by an
unknown Chinese author. Nothing else was published with it: no source code, no
build scripts, no notes, and no contact details. The release carries no licence
and no attribution, so there is nobody to ask about intentions and nothing to
cite beyond the binary itself.

That is why every statement in this repository is labelled by how it was
obtained — measured from the binary, taken from a published guide, or our own
design — instead of being presented as recovered truth. Where a value could not
be measured, it is marked as unknown rather than guessed.

## What is not in this repository

* The original device firmware, and any decrypted image or extraction dump of it.
* Third-party source trees used during research as cross-checks.
* Scraped HTML caches; only the parsed JSON the catalogue is built from ships.

## How the knowledge in the code is labelled

Comments distinguish three kinds of claim, because blurring them is how a
reconstruction quietly becomes fiction:

1. **Recovered from the original binary** — the stage-gate table, item list, sprite
   file format, training-field geometry, home-screen layout, and the built-in line
   art. These carry offsets or measurement notes.
2. **Published rules** — rosters, evolution conditions, jogress pairs, care and
   death limits; each record in the catalogue names its source.
3. **Our design** — battle coefficients, Condition/Effort derivation, proficiency
   step, the SD save mirror, the evolution queue and the quality-of-life touches.
   Marked `[OUR IMPROVEMENT]` or explained in place.

Unknown values are labelled as unknown instead of being invented: gate values are
measured, the proficiency step is marked approximate, the battle formula is marked
as our mapping.

## Third-party code

| Component | Licence |
| --- | --- |
| ESP-IDF | Apache-2.0 |
| arduino-esp32 (Espressif) | Apache-2.0 |
| M5Unified, M5GFX, M5Cardputer (M5Stack) | MIT |

Components are fetched by `idf.py` from `main/idf_component.yml`; they are not
vendored here.

## Corrections

If something here is wrong — a name, a condition, an attribution — an issue with
the source that contradicts it is the fastest way to get it fixed.

## Backdrop art

The backdrop scenes are the published ones from the device manuals:
`humulos.com/digimon/images/dot/dmc/ui/bg_*.png` and
`humulos.com/digimon/images/dot/penc/ui/bg_*.png`. Two Digital Monster Color scenes
are used — Abandoned Office (`bg_mess`) and The Grid (`bg_grid`, the default) —
because the rest of that set is already published for the Pendulum Color device; every
other scene comes from the Pendulum Color library.

The art itself is Bandai's, republished here with attribution the same way the sprites
are. The container, the fit and the time-of-day choice are ours, not recovered from the
original image.

## The source image, fingerprinted

| Item | Value |
| --- | --- |
| Flash dump | `flash.bin`, 8 MiB, SHA-256 `60c4f3d89716a88475d7be39f640b4502d85e9da43481e903e83e38195cd9603` |
| Capture method | `esptool 5.6.0 read-flash 0 ALL` from the device, read-only |
| `app0` | `0x010000`, 1.3 MiB, ESP32-S3 image, IDF 5.5.4-dirty |
| `digiad` (game payload) | `0x2c0000`, 2.1 MiB, ESP32-S3 image, IDF 4.4.7, SHA-256 `df8da96c53e9ff030175f192e68228397eeedcbd8582155fa000284a886cd55b` |
| Other partitions | `nvs` 0x9000, `otadata` 0xe000, `coredump` 0x160000, `spiffs` 0x170000, `audios` 0x1e0000 |

The image is not distributed with this repository and no decrypted payload is shipped.
Bundled assets in `data/` are the separately published ones from humulos, not extracted
sprite sheets from this flash.
