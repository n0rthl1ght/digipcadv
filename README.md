# digipcadv — a virtual pet for the M5Stack Cardputer

A complete, self-contained virtual-pet game for the **M5Stack Cardputer** and
**Cardputer ADV** (ESP32-S3, 240×135 display, 8 MB flash, microSD). You hatch a
Digitama, raise the Digimon that comes out, feed it, train it through six
minigames, fight with it, put it to bed, and watch it evolve — all on the little
keyboard handheld.

The name reads as **Digi**mon + **P**endulum **C**olor + Cardputer **ADV** — the two
roster sources and the hardware. On-card paths and the internal `digiadv_` symbol prefix
keep the older working name on purpose, so an SD card and a save prepared by an earlier
build still work: `/DigiADV/` is a location on the card, not the project title.

It is built in two clean layers:

* `reconstructed/` — a portable, libc-free **game model** (C++17): species
  catalogue, evolution engine, needs/care/death clocks, training scoring,
  battles, jogress, save serialisation. It builds and tests on a normal PC with
  no hardware at all.
* `cardputer-test-app-idf/` — the **firmware**: M5Unified display/input, sprites
  and backdrops from SD, Wi-Fi link battles, and NVS saves.

The device I/O is a thin shell around the model, which is why 25 host test
suites can cover the game rules without a Cardputer on the desk.

> **Not affiliated with Bandai, Toei or M5Stack.** Fan project. Every number in
> this game is either recovered from the original device image, taken from
> published reference pages, or our own design — and the code says which one it
> is. See [Design notes](#design-notes-and-honest-caveats) and
> [docs/provenance.md](docs/provenance.md).

---

## Table of contents

1. [What you get](#what-you-get)
2. [Hardware requirements](#hardware-requirements)
3. [Quick start](#quick-start)
4. [Building the firmware](#building-the-firmware)
5. [Preparing the SD card](#preparing-the-sd-card)
6. [Flashing](#flashing)
7. [Playing](#playing)
8. [Screens in detail](#screens-in-detail)
9. [Training minigames](#training-minigames)
10. [Game rules in detail](#game-rules-in-detail)
11. [Battles](#battles)
12. [Link battles](#link-battles)
13. [Backdrops](#backdrops)
14. [Saves and what survives](#saves-and-what-survives)
15. [Data pipeline](#data-pipeline)
16. [Tests](#tests)
17. [Repository layout](#repository-layout)
18. [Design notes and honest caveats](#design-notes-and-honest-caveats)
19. [Troubleshooting](#troubleshooting)
20. [The source binary](#the-source-binary)
21. [Provenance, licensing, trademarks](#provenance-licensing-trademarks)

---

## What you get

* **388 species** across the Digital Monster Color and Pendulum Color rosters
  plus a curated line, each with stage, attribute and battle power.
* **818 evolution rules** evaluated from real counters (care mistakes, trainings,
  battles, sleep disturbances, overfeeding, Condition and Effort hearts, win
  ratio, jogress, version slots). The branches are the published ones for
  **Digimon Color** and **Digimon Pendulum Color**, kept separate per product,
  because the two devices gate the same transition on different numbers.
* **368 jogress rules** — two pets, one device: the active pet fuses with the
  second slot's pet when the rule matches.
* **Six training minigames** with their own scoring, EV pools and stat gains.
* **Battles**: local CPU fights with a stage-weighted opponent mix, plus
  device-to-device battles over Wi-Fi or ESP-NOW.
* **Care, sleep, hunger, injuries, death and rebirth** with per-form counters.
* **Two pets in parallel**: active and partner, both ageing, both evolving; `P`
  swaps which one you are looking at.
* **42 backdrop scenes** (74 files, day/dusk/night where the source has them),
  chosen from their own screen and following the pet's sleep state.
* **Everything on SD**: 388 sprites, 388 reference sheets and the backdrop pack
  ship in `data/` and are staged to the card by one script, alongside the logs
  and the save mirror.
* **25 host test suites** that run with no hardware, plus data audits and a
  reachability proof, all wired into CI.

## Hardware requirements

| Item | Notes |
| --- | --- |
| M5Stack Cardputer | ESP32-S3, 8 MB flash, 240×135 IPS, keyboard. Original and ADV both work; the firmware detects the board at runtime. |
| microSD card | FAT32 (exFAT is **not** mounted), SDHC, 32 GB or smaller recommended. Needs roughly 9 MB free for sprites, reference sheets and backdrops. |
| USB-C cable | Data cable, not a charge-only one. |
| Host toolchain | ESP-IDF 5.3.x for the firmware; any C++17 compiler for the model tests. |

The ADV's RGB LED shares its power rail with the display backlight
(`GPIO38 = DISP_BL` + `PWR_EN`), which the firmware accounts for: while an alert
is latched the panel stays on at full brightness, because turning it off would
also cut the LED.

## Quick start

```bash
git clone <this repo> digipencoladv
cd digipencoladv

# 1. model tests, no hardware needed
./reconstructed/run_host_tests.sh

# 2. firmware
. $IDF_PATH/export.sh               # ESP-IDF 5.3.x
cd cardputer-test-app-idf
idf.py set-target esp32s3
idf.py build

# 3. full flash the first time (the partition table changes)
idf.py -p /dev/ttyACM0 flash

# 4. stage the SD tree and copy its contents to the card
cd .. && ./tools/prepare_sd.sh      # -> build/sd-card
```

Then insert the card and power on. On first boot the pet asks you to choose a
Digitama.

## Building the firmware

### Toolchain

ESP-IDF **5.3.x** (`idf.py`). The project pulls its ESP32 components from
`main/idf_component.yml` on the first build, so an internet connection is needed
once:

```yaml
espressif/arduino-esp32: "==3.1.3"
M5Stack/M5Unified: 0.2.17
M5Stack/M5Cardputer: 1.1.1
```

`managed_components/` is git-ignored on purpose.

### Build

```bash
. $IDF_PATH/export.sh
cd cardputer-test-app-idf
idf.py set-target esp32s3      # first time only
idf.py build
```

Output: `build/digipcadv.bin` (currently ≈1.48 MB, about 3 % free in
the 1.5 MB app partition — watch that headroom when adding features).

### Important build settings

`sdkconfig.defaults` carries the settings that actually matter:

* `CONFIG_PARTITION_TABLE_SINGLE_APP_LARGE=y` — the image no longer fits the
  default 1 MB single-app partition. This changes the partition table, so the
  **first** flash must be a full flash, not app-only.
* `CONFIG_ESPTOOLPY_FLASHSIZE_8MB=y`
* `CONFIG_FATFS_LFN_HEAP=y` — sprite and backdrop filenames are longer than 8.3.
* `CONFIG_FREERTOS_HZ=1000`

If you change the partition layout after a first flash, flash the bootloader and
partition table again (`idf.py flash` does all three).

### Single-file image for M5 Launcher / M5Burner

`tools/make_launcher_bin.sh` merges bootloader (`0x0`), partition table
(`0x8000`) and app (`0x10000`) into `build/digipcadv-launcher.bin`, which is the
form those installers expect. Launcher uses its **own** partition table and
reformats NVS, which is exactly why the game mirrors its save to SD — see
[docs/building.md](docs/building.md) for the caveat and the recovery path.

## Preparing the SD card

The firmware reads everything asset-like from the card:

```
/DigiADV/sprites/<slug>.bin      388 files, RGB565 32×32, two frames each
/DigiADV/ref/<slug>.txt          388 reference sheets shown in the catalogue
/DigiADV/backgrounds/*.bin       74 DAR1 scene files (42 scenes) + 5 legacy DAJ1
/DigiADV/logs/                   created by the device (session log)
/DigiADV/save/pet0.bin, pet1.bin save mirror, written by the device
```

All of it is already in `data/`, so one command stages the tree:

```bash
./tools/prepare_sd.sh                 # -> build/sd-card
```

Copy the **contents** of `build/sd-card` to the card root so the card ends up
with `/DigiADV` at its top level.

Missing art is not fatal. Without a sprite the firmware draws the seven-form
line art compiled into the image; without a backdrop it paints a flat colour;
without any card at all the game still runs and the save lives in NVS only.

## Flashing

There are two ways to get the game onto a Cardputer. They differ in what owns the flash
partitions, and that decides whether your pets survive an update.

### Way A — the firmware owns the device

Flash once over USB, then update the app partition in place. NVS belongs to the game, so
pets live in flash and are mirrored to the card as a backup.

```bash
# first time (writes bootloader, partition table and app)
idf.py -p /dev/ttyACM0 flash

# later updates: app only, ~1.48 MB, NVS untouched
esptool.py --chip esp32s3 -p /dev/ttyACM0 -b 460800 \
  write_flash --flash_mode dio --flash_freq 80m --flash_size 8MB \
  0x10000 build/digipcadv.bin
```

### Way B — M5 Launcher / M5Burner owns the device

Launcher keeps its own partition table and puts each firmware in its own slot, so you
switch games from the Launcher menu instead of reflashing. Use the single-file image:

```bash
./tools/make_launcher_bin.sh     # -> build/digipcadv-launcher.bin
```

Then either copy that file to the card and install it from the Launcher UI, or upload it
through the Launcher WebUI. Under Launcher the NVS partition belongs to Launcher and is
reformatted on install, so **pets come back from the SD mirror**, not from flash; keep the
card in the device and the game restores itself on first boot with a
`pet0 restored from SD` line in `/DigiADV/logs/session.log`.

What is different between the two ways, in one table:

| | Way A (firmware) | Way B (Launcher) |
| --- | --- | --- |
| Where the game lives | `app0` at `0x10000` | per-firmware slot (`digiad`) |
| NVS owner | the game | Launcher |
| Pets after an update | kept in NVS | restored from the SD mirror |
| Switching games | reflash | Launcher menu |
| Image to use | `digipcadv.bin` | `digipcadv-launcher.bin` |

Either way the SD card must contain `/DigiADV/...` (see
[Preparing the SD card](#preparing-the-sd-card)).

`./tools/flash.sh` wraps the same `idf.py flash` and prints the USB forwarding steps
below when it cannot find the port. The partition-scheme details, the Launcher slot
layout and the recovery procedure are in [docs/building.md](docs/building.md).

Under WSL the USB device has to be forwarded from Windows:

```powershell
usbipd list
usbipd attach --wsl --busid <BUSID>
```

## Playing

The device boots into the pet's **home screen**: three meters on top (hunger,
energy, HP — one cube per 20 points, half cube for a remainder of 10+), the pet
in the middle, and a seven-icon strip at the bottom:

```
status · feed · train · battle · sleep · database · system
```

When a second pet is present it walks the right-hand lane, so both are visible
at once; `P` swaps which one the menus act on and which one the meters show.

### Keys

Arrows are the printed directional keys (`;` up, `,` left, `.` down, `/` right);
the Cardputer's arrow caps map to them without `Fn`.

| Key | Action |
| --- | --- |
| arrows | move selection / walk the strip |
| `Enter` / `Space` | confirm, open, use |
| `Esc` | back (and `I` in some minigames) |
| `W` `S` | scroll lists (also `Up`/`Down`) |
| `A` `D` | page left/right |
| `P` | swap the displayed pet (active ↔ partner) |
| `K` | assign the partner from the catalogue |
| `J` | Jogress with the partner (when a rule matches) |
| `M` | Mode change (when the species has one) |
| `S` / `B` | shop / bag, from the feed screen |
| `C` | clean the floor from the home screen |

## Screens in detail

**HOME** — `DIGI://01` or `://02` for the slot, Wi-Fi badge, three meters,
the pet (walking, bobbing, blinking, hopping; asleep it shows `Z`s), a dirt
counter that turns into a cleaning animation on `C`, and a status line for the
last event.

**STATUS** — three pages, left/right switches page, up/down scrolls.

* `STATUS`: stage and age (`HH:MM:SS`), Battle Power, HP, the six stats,
  care counters, Condition and Effort hearts, battle record.
* `TRAINING`: the six EV pools (`n/100`) and the counters that feed Effort.
* `EVOLUTION`: the stage gate with what is still missing, every branch out of
  the current form with its conditions spelled out (`1+` for open-ended
  requirements), the mode-change entry when the species has one, and a
  `Jogress to` block naming the fusions that need the second pet.

**FEED / MEDICINE** — four items per page (Normal Meat, Large Meat, Nutrition
Meal, Healing Medicine) with counts, the hunger bar, and the effect line for the
selected item; `S` opens the shop, `B` the bag.

**TRAINING** — six modes, arrows select, `Enter` starts a run. Each run costs
**3 energy** (see *Stamina* below); the result screen prints the grade, average,
EV award, the stat gain and the pool it landed in.

**BATTLE** — `Start local battle` or `Online battle`. The fight screen shows both
health bars, `FOE HP current/max`, damage numbers, and the three commands
(`1 ATTACK`, `2 DEFENSE`, `3 SKILL`). The result screen reports the outcome, DP
earned and any injury.

**SLEEP** — puts the pet to bed immediately. No schedule and no penalty; waking
it again before it is rested costs a sleep disturbance.

**DATABASE** — the species catalogue with stage filter; `Enter` opens the
reference sheet for the selected species, `K` assigns it as the partner. A
species joins the catalogue as soon as you **meet it in a fight**, local or
online, even if you never raise it: it is listed by name but dimmed, and its
sheet stops after the header — the evolution sections stay locked until you
raise that species, or evolve into it.

**Reference sheet** — three header lines (name, `stage | attribute`, power),
then `-- evolves from --` and `-- evolves to --`. Every entry is a species with
its requirements underneath, prefixed by the Digitama that produces that branch
(`Ver.1-5 Digitama`, `Pendulum Digitama`, `Digi-Egg`, `CWaC/ASeC Digitama`):
the same form can need different things depending on the egg. Alternatives that
are each sufficient are joined with `or`; no line name and no source list is
printed.

**SYSTEM** — sound, brightness, LED, manual save, save info, debug overlay,
background picker, reset progress.

**BACKGROUND** — the backdrop chooser: six scenes per page, arrows browse,
`Enter` applies, `Esc` back. The right-hand column shows which variant the scene
will use (`day`/`night`) and `USED` for the active one.

## Training minigames

| Mode | What you do | Feeds |
| --- | --- | --- |
| Stamina | jump the obstacles with timed presses | Life |
| Strength | stop a moving cursor inside the power window | Melee ATK |
| Defense | block inside the shield window | Melee DEF |
| Shooting | shoot falling discs; `5 PERFECT / 3 GOOD` grades | Ranged ATK |
| Resist | catch the ball inside a three-lane ring | Ranged DEF |
| Agility | tilt the device (or use arrows) to land jumps | Speed |

Each mode needs a fixed number of trials (4/3/3/1/3/1). The settlement is
measured from the device and documented in the code:

* the mode's **EV pool** grows by 5 (perfect), 3 (good) or 0 (miss), capped by
  the remaining headroom to 100;
* the **stat** gains +3 on a perfect run, `round(average / 50)` on a good one,
  and nothing on a miss or when the pool is already full.

A pool is therefore worth **3/5 of a stat point per point** — the ratio the
in-game repair tool uses when it re-derives stats from the pools.

Roughly one Effort heart per 10 trainings or battles, four maximum.

## Game rules in detail

All of this lives in `reconstructed/src/digiadv_local.cpp` and is covered by the
host tests.

### Evolution

Each stage has a gate: time awake, healthy and uninjured, plus minimum trainings,
proficiency and a care-mistake ceiling.

| Gate | Time | Trainings | Proficiency | Mistakes |
| --- | --- | --- | --- | --- |
| 1 → 2 | 30 min | 0 | 0 | — |
| 2 → 3 | 1 h | 1 | 2 | ≤ 12 |
| 3 → 4 | 12 h | 3 | 6 | ≤ 5 |
| 4 → 5 | 24 h | 7 | 15 | ≤ 8 |
| 5 → 6 | 48 h | 12 | 30 | ≤ 10 |

Stage 0 → 1 is the hatch timer (60 s in this build; the original prints 2 s —
see caveats). Gate values come from the stage-gate table found in the original
image; the proficiency step (+3 per paying training, +1 otherwise) is our
approximation.

When a gate opens, branches are matched against the counters. A branch whose
conditions hold is taken; a form with no matching branch waits instead of
falling into an arbitrary species. Per-form counters reset on evolution; the win
ratio carries for life, and Mood carries half.

Late stages add real requirements from the published tables — for example
`Perfect → Ultimate` on the Ver.1 line needs **0–1 care mistakes, 15+ battles and
an 80 %+ win ratio**, so battles matter exactly where the arena is the gate.

### Counters

* **Care mistakes** — a missed hunger call adds one; a full floor of
  droppings adds one.
* **Training count** — sessions completed in the current form.
* **Proficiency** — see above.
* **Overfeed** — feeding while the hunger meter is full.
* **Sleep disturbances** — waking the pet before it finished recovering.
* **Condition hearts** — care mistakes plus low-HP battle losses, 0–4.
* **Effort hearts** — one per 10 trainings/battles, 0–4.
* **Mood** (`MOOD n`) — +2 per training that actually fed a pool, +2 per won
  battle, and food only when the meter is not already full, so it cannot be
  farmed by overfeeding. It decays **1 per waking hour** and takes **−5 per new
  care mistake**. From stage III up the next form needs **91 or more**, and a new
  form starts at half of it.
* **Win ratio** — per-form battles and wins feed the late gates and jogress.

### Care, sleep, death

* Hunger drains over time; an unanswered call gives ten minutes before it counts
  as a care mistake. Food answers the call.
* Stamina is energy; see *Stamina* below for costs and what happens at zero.
* Sleep has no schedule: put the pet to bed any time, no penalty. Needs, stage
  and death clocks pause; energy and HP recover 1 per minute; sleep ends when
  both are full. Waking early costs a sleep disturbance, not a care mistake.
  Sleep is refused at 100/100 — there is nothing to recover.
* Hunger death: 20 empty events per form. Injury death: 12 injuries through
  stage III, 20 from stage IV. Six hours continuously injured kills too. Sleep
  pauses the death timers.
* Neglect: stage IV/V with 5+ mistakes after the stage timer and no evolution
  available; stage VI+ after 48 h in the form.

### Stamina (energy)

Energy is the pet's stamina: the lightning meter on the home strip, 0–100, one
cube per 20 points. It is the only resource that limits how much a pet can do.

* **Drain.** One point per minute of waking time, on every screen, and it keeps
  draining while the app is on another page. Filling it back to 100 buys an hour
  of pause before the next point goes.
* **Costs.** A training run costs **3** energy, charged before the mini-game
  starts. A battle costs **5**, charged once when the fight opens, whether it is
  a local fight or an online one. Healing Medicine costs 5 energy and is refused
  below that; HP Potion costs none.
* **No DP is charged to fight.** DP leaves the wallet only in the shop. A won
  fight *pays* 5 DP (cap 999); a loss pays nothing.
* **At zero the pet lies down by itself.** The case flashes **blue** (350 ms on,
  350 ms off) as a notification — this is not a care mistake, and no counter is
  touched. Sleep returns one point a minute, and the pet wakes when energy and HP
  are both full. Food answers hunger; energy comes back from **Nutritious Meal**
  (+10 stamina), not from plain meat.
* **The old strength meter is gone.** It drained on its own timer, its amber call
  could not be answered by anything in the game, and accepting the call only ever
  meant another care mistake. Its save byte is still written so cards from older
  builds load unchanged, but nothing in the game reads or changes it any more.

### Jogress and mode change

* **Jogress** (`J`) fuses the active pet with the partner when the rule matches.
  Rules come in two shapes: attribute + stage of the partner, or a named partner.
  Some fusions additionally require a specific egg, because the two products
  gate them differently; the catalogue card says so (`needs Virus Busters egg`).
* **Mode change** (`M`) switches a form into its alternate mode (four rules).
  It changes the species and stage, not the earned stats.

## Battles

### Who fights

Babies never fight: the CPU picker, the partner slot and the link handshake all
refuse stage I/II, so a baby cannot be dragged into the arena. Entering a fight
costs **5 energy** and no DP; the button stays disabled below 5. A win pays
**5 DP** (cap 999); a loss pays nothing but records the loss.

### The numbers

`power` comes from the published species data. Everything below it is our
mapping, because the original computes online damage on a server and no local
formula survived in the image.

Both sides use the same health formula:

```
max HP = form hp + Life        (never below the form's own base hp)
```

The pet's `Life` is seeded from its power (`power/2 + 1`) plus training; the
opponent takes half of that seed (`power/4 + 1`), which keeps the pet ahead
without making the opponent a paper wall.

Stats are seeded from power with the same ratios a fresh pet gets, and each side
then adds what it trained:

| Stat | Pet | Opponent |
| --- | --- | --- |
| Melee ATK | `power/4` + trained | `power/4` + stage + share(trained surplus) |
| Melee DEF | `power/5` + trained | `power/5` + stage + share(trained surplus) |
| Ranged ATK | `power/5` + trained | `power/5` + stage + share(trained surplus) |
| Ranged DEF | `power/6` + trained | `power/6` + stage + share(trained surplus) |

`stage` is the opponent's own stage as a flat bonus (3…7). The **share** is the
owner-tuned difficulty knob: how much of the pet's trained surplus above its own
seed the opponent inherits.

| Pet's stage | Share of trained surplus |
| --- | --- |
| Child (III) | none |
| Adult, Perfect (IV–V) | 1/4 |
| Ultimate and above (VI–VII) | 1/3 |

Damage:

```
damage = 3 + attack/5 - defence/9 + (charge rank, or +3 for the skill)
```

A guard **doubles the defender's defence term** instead of halving the incoming
number, so blocking scales with what was trained. A hit always lands for at least
one point, and a fight that reaches 40 exchanges is decided on remaining health.

### Attribute triangle

`Vaccine → Virus → Data → Vaccine`, one direction per pair, and the winning
attribute is therefore resistant to the one it beats. Mechanically it is **±5
percentage points on the hit rate** and nothing else: no damage bonus. `Free` is
neutral in both directions. The same table is applied to the pet's roll, the
opponent's roll and both link-battle rolls.

### Opponent mix

The opponent's stage is weighted around the pet's own, so a Child mostly meets
Children and occasionally an Adult, and the spread widens with the form. A form
is then drawn uniformly from that stage's fightable species — a mirror match is
allowed and normal.

### Measured balance

400 fights per stage, the median-power form of that stage, mixed tactics, seeds
varied (the model is deterministic per seed, so this is a real sweep, not a
sample of one):

| Trained | III | IV | V | VI |
| --- | --- | --- | --- | --- |
| none | 51 % | 55 % | 75 % | 61 % |
| +15 to every stat | 90 % | 85 % | 90 % | 90 % |
| +30 to every stat | 98 % | 95 % | 98 % | 97 % |

Fights last 9–26 exchanges.

The training budget is 100 EV per form, and the EV Reset item clears the visible meter
without refunding it: `ev_earned_form` keeps counting, so a reset reopens the evolution
gates that read Effort without reopening stat growth. Measured with a second budget
allowed — what the item used to buy — a pet wins 100 % at every stage and fights last
6–13 exchanges, which is why the budget exists.

Speed is part of that: four points of Speed difference are one percentage point of hit
chance, capped at ten points either way. The EV reset item zeroes the six EV meters and
their mirrors so a pet can be retrained towards a branch that wants a low Effort, but it
keeps the battle stats already earned — so Speed keeps its hit bonus through a reset,
exactly like Melee and Ranged. An untrained pair keeps the published formula's
numbers exactly, because a form's seed Speed is a function of its power; training
Agility is what moves the odds. A link battle uses the two forms' seed values only,
since one end's trained stats do not travel and both machines have to roll the same
exchange. The sweep is a real tool, not a note in a document:

```bash
./tools/balance_sweep.sh        # prints the table above
```

It rebuilds from scratch and prints a single-fight sanity line per stage, because a stale
object once made it report a nonsense 100 % everywhere. Re-run it after touching any
coefficient.

## Link battles

Two Cardputers can fight directly. `Battle → Online battle` walks through:

1. **Host / join** over Wi-Fi (SoftAP or shared network) or ESP-NOW.
2. **Pairing** with a short code.
3. The battle runs both sides from a shared seed; results are applied locally.

Only the forms travel over the wire, so both sides fight from their own stats
and pools — a link battle is not scaled by the local opponent rules above.

If the two devices cannot see each other, `tools/link_relay.py` forwards the
session over a plain TCP relay (a token keeps strangers out):

```bash
python3 tools/link_relay.py --bind 0.0.0.0 --port 34567 --token <shared-secret>
```

`tools/test_link_relay.py` covers the relay itself,
`reconstructed/run_socket_link_test.sh` drives the real protocol through it.

## Backdrops

The scene behind the pet comes from the published device art: **42 scenes** in
**74 files** — the two Digital Monster Color scenes the project uses (The Grid,
which is the default, and Abandoned Office) plus the Pendulum Color library.

* Sources are 96×96; they are scaled **×2.5** to the 240-wide panel and the
  middle 135 rows are kept, so the art fills the screen.
* Container is **DAR1** (16-byte header + RGB565 240×135), because these scenes
  run 300–1200 colours and a 16-colour palette banded the skies. The older
  **DAJ1** 4 bpp files still load, so cards prepared by earlier builds keep
  working.
* Day and night follow the **pet**, not the clock: awake shows the scene's day
  art (dusk counts as daytime), asleep shows the night art. A scene with no night
  file is darkened while the pet sleeps instead of inventing art.
* Missing files are not fatal — the firmware falls back to a flat colour.

Build and validate the pack:

```bash
python3 tools/build_backdrops.py     # downloads, renders, writes the scene table
python3 tools/check_backdrops.py     # containers + table/pack cross-check
```

## Saves and what survives

The save record is a fixed binary blob: **version 25, 216 bytes**, little-endian,
with a version-aware loader that still reads older versions (the current one
reads everything from version 9 up, filling fields the older record lacks). It
holds the pet (species, stage, clocks, counters, inventory, six stats, six EV
pools, RNG state, lifetime training count) and is written:

* to **NVS** every 30 s and on important events, and
* **mirrored to the SD card** at `/DigiADV/save/pet0.bin` / `pet1.bin` with a
  small header (magic, version, size, game clock, checksum).

On boot the app reads both and takes the newer one; if NVS is empty — which is
what happens when the partition table changes, e.g. installing through M5
Launcher — the pet is restored from the card and a `pet0 restored from SD` line
is written to the log. Identical bytes are not rewritten, so the 30 s autosave
does not wear the card.

Load-time repairs, all of them logged:

* the **species name** is authoritative for the stage; a stale stage byte cannot
  put the pet in the wrong bracket;
* a lost or unknown name is restored from the stage's line form;
* a stat that its own EV pool could never have paid for is reported as such and
  can be rebuilt with `statsrebuild` from the console (never automatically,
  because the EV Reset item deliberately zeroes pools while keeping earned stats).

What survives evolution: win ratio, DP, inventory, permanent potion bonuses,
unlocked version slots, egg unlocks (profile-wide, outside the pet record), and
the **lifetime training count**. What resets: care mistakes, injuries,
trainings-for-this-form, proficiency, overfeed, sleep disturbances, Condition and
Effort hearts, battles-for-evolution, and Mood (down to half, so it must be
earned again).

## Data pipeline

`data/digimon-db.json` is the source of truth: one record per species with stage,
attribute, per-product evolution conditions, jogress rules, source annotations
and a scope flag.

```bash
python3 tools/scrape_humulos.py        # refresh the cached source pages
python3 tools/build_digimon_db.py      # rebuild the database from the cache
python3 tools/build_digimon_db.py --emit-header     # write the generated headers
python3 tools/build_digimon_db.py --check-header --from-db   # verify, as CI does
python3 tools/audit_evolutions.py      # eight invariants, fails on violation
python3 tools/audit_reachability.py    # proves every branch is reachable in play
python3 tools/convert_sprites.py       # GIF frames -> RGB565 32×32
python3 tools/build_sd_sprites.py      # -> data/sprites/sd/<slug>.bin
python3 tools/build_reference.py       # -> data/ref/<slug>.txt
```

Generated headers (`digiadv_evolutions.h`, `digiadv_jogress.h`,
`digiadv_species_catalog.h`, `digiadv_battle_stats.h`, `digiadv_mode_changes.h`,
`digiadv_backdrops.h`) are emitted by the tools; do not edit them by hand.
`--check-header --from-db` verifies that the repository copy still matches the
committed database, which is what CI runs.

Curated deviations live in `data/curated-evolutions.json` and
`data/power-overrides.json` and are labelled in the catalogue instead of being
folded silently into the scraped data.

## Tests

```bash
# everything that does not need hardware (fast)
./reconstructed/run_host_tests.sh

# link protocol over a real TCP socket, through the relay
./reconstructed/run_socket_link_test.sh

# full sweep: model tests, data audits, sprite/SD checks, firmware build
./tools/run_all_checks.sh
```

25 suites cover the model: evolution gates and branches, jogress, mode change,
needs and care clocks, sleep, death, training scoring and settlement, battles,
link protocol, save round-trip and migration, and invariants across the whole
catalogue. They are deliberately hostile — they assert exact bitmasks of
failures and are rebuilt from scratch every run, because a stale object once
produced a false green.

`run_all_checks.sh` adds the data audits (eight evolution invariants, branch
reachability), sprite/reference/backdrop coverage, the SD staging check and the
firmware build. CI runs the model half plus the data audits; the firmware half
builds against ESP-IDF 5.3.2 in a separate job.

On a machine without a multilib libstdc++, point `HOST_GCC_ROOT` at a sysroot'd
g++ (this project was developed on one); otherwise the scripts use the system
`g++`.

## Repository layout

```
cardputer-test-app-idf/   firmware (ESP-IDF project)
  main/                   app_main.cpp, SD sprites, link, embedded art, backdrops
cardputer-test-app/       shared sources the firmware links against
reconstructed/            portable game model + host tests
  include/                generated catalogues and evolution tables
  src/                    model implementation
  tests/                  25 suites
data/                     species database, sprites, reference sheets, backdrops
  digimon-db.json         the source of truth
  curated-evolutions.json deliberate deviations from the published tables
  sprites/, ref/          RGB565 art and reference sheets (staged to SD)
  backdrops/, backgrounds/ DAR1 scene pack and the legacy DAJ1 scenes
  sources/                cached source pages the database was built from
tools/                    data pipeline, SD staging, flashing, relay, checks
docs/                     building, controls, SD card, architecture, provenance
```

## Design notes and honest caveats

This project mixes three kinds of knowledge, and the code says which is which:

1. **Recovered from the original firmware** — the seven-form line art, the home
   screen layout, the stage-gate table, item list, sprite format, the training
   field geometry. Marked as recovered, with offsets, in the source comments.
2. **Published game rules** — species rosters, evolution conditions, jogress
   pairs, care/injury/death limits. Taken from public reference data, with the
   source of each record in the database.
3. **Our own design** — battle coefficients and the opponent's scaling, the
   Condition/Effort derivation, proficiency step size, the SD save mirror, the
   backdrop fit and day/night rule, the evolution queue, and the quality-of-life
   touches. Each is marked `[OUR IMPROVEMENT]` or explained in a comment; none of
   them claims to be "as in the original".

Deliberate deviations you should know about:

* **Hatch time is 60 s**, the original prints 2 s. One constant if you disagree.
* **Battle damage and opponent scaling** are a mapping, not a recovery. The
  shares in [Battles](#battles) are owner-tuned difficulty, and the sweep table
  is how they were chosen.
* **Condition hearts** are derived from care mistakes plus low-HP losses, which
  is an owner decision, not a measurement.
* **Proficiency step** (+3/+1) is approximate; the gate values are measured.
* **HP** uses one point of health per point of Life, floored at the form's base.
  The published data has no per-form HP at all, so this is tuning.
* Some **evolution conditions were standardised** so every declared branch is
  reachable by a pet somebody can actually raise; the edits are listed in
  `data/curated-evolutions.json`.
* Sprite art loads from SD; when the card is absent the firmware draws the
  seven-form line art compiled into the image (`main/digiadv_original_line.h`,
  recovered from the original device). `tools/make_placeholder_art.py` can
  regenerate those headers as neutral placeholders instead.

## Troubleshooting

**The pet disappeared after installing through M5 Launcher.** Launcher uses its
own partition table and reformats NVS. The SD mirror should have restored it; if
it did not, check `/DigiADV/logs/session.log` for a `restored from SD` line and
confirm `/DigiADV/save/pet0.bin` exists.

**No sprites, just the line art.** The card is not mounted. FAT32 only — exFAT is
not supported. The log (`/DigiADV/logs/`) reports the mount and the number of
files found.

**`idf.py build` complains about the app partition.** The image needs the
`SINGLE_APP_LARGE` table; run a full flash, not app-only.

**USB device missing under WSL.** `usbipd list`, then
`usbipd attach --wsl --busid <BUSID>`; the port sometimes re-enumerates after a
flash, so re-attach.

**A backdrop stays black.** The scene file is missing or the wrong size. Run
`python3 tools/check_backdrops.py` and re-copy `data/backdrops/sd/`.

## The source binary

Everything that is described here as *recovered* was measured from one image: the firmware
that was already installed on the Cardputer this project started from.

| | |
| --- | --- |
| What it is | A Cardputer build of the DigiADV virtual pet, published as a bare binary |
| Who published it | An unknown author; no source code, build scripts, contact or licence came with it |
| How it was obtained here | A read-only `esptool read-flash` dump of the device itself, not a download |
| Flash image | `flash.bin`, 8 MiB, SHA-256 `60c4f3d89716a88475d7be39f640b4502d85e9da43481e903e83e38195cd9603` |
| App partition | `app0` at `0x010000`, 1.3 MiB, ESP-IDF 5.5.4-dirty |
| Game payload | partition `digiad` at `0x2c0000`, 2.1 MiB, ESP32-S3 image, ESP-IDF 4.4.7, SHA-256 `df8da96c53e9ff030175f192e68228397eeedcbd8582155fa000284a886cd55b` |
| Supporting data | `spiffs` at `0x170000`, `audios` at `0x1e0000` in the same dump |

The image is **not** shipped in this repository and no decrypted copy is distributed. The
dump exists only as the reference the numbers in `reconstructed/` were measured against.

What came out of it, and what did not:

* **Measured from the image** — the seven-form line art, the home-screen geometry, the
  stage-gate table (seconds, trainings, proficiency, mistake ceilings), the item list and
  prices, the sprite container format, the training field geometry, the trial counts and
  the grade/EV tables. The source comments name the offset each fact came from.
* **Not in the image** — local battle damage. The original computes online damage and the
  winner on a server (its own strings say so), so there is no local formula to copy. The
  battle model in this project is therefore our design, and the README says so wherever it
  matters.
* **Published elsewhere** — species rosters, evolution conditions, attributes and power
  values come from the public device documentation at [humulos.com](https://humulos.com/),
  not from the binary.

The provenance of every individual claim, including the offsets, is in
[docs/provenance.md](docs/provenance.md) and `reverse/` is not part of this repository —
the analysis notes stay with the author because they quote the image.

## Provenance, licensing, trademarks

See [docs/provenance.md](docs/provenance.md). In short:

* Source code here is MIT (`LICENSE`).
* Digimon and Digital Monster are trademarks of their respective owners. This is
  a fan project, not affiliated with or endorsed by Bandai, Toei, or M5Stack.
* Species data, sprites, reference sheets and backdrops live in `data/` and are
  the assets this build uses; see `docs/provenance.md` for what they are and what
  the firmware embeds.
* The original device firmware is not included, and no decrypted image is
  shipped.

**Where the rules and the species data came from.** Rosters, evolution
requirements, attribute and stage data, and power values are taken from the
public reference pages at **[humulos.com](https://humulos.com/)** — the Digital
Monster Color and Digimon Pendulum Color device documentation, plus the sprite
sheets and scene art those pages publish. Every record in `data/digimon-db.json`
names its source; nothing in the catalogue is invented, and a requirement that no
published source states is marked as unknown rather than guessed.

Some evolution conditions were deliberately changed. The published sources are
not self-consistent — the two devices disagree, a few branches demand counters the
model reads differently, and a handful of transitions are reachable in theory but
not by any pet a player can actually raise. Where that was the case the rule was
adjusted so the branches stay standardised across forms and every declared
evolution can be reached in play; those edits live in
`data/curated-evolutions.json` and are labelled in the catalogue.

**Where the original came from.** The original firmware this project studies was
published as a bare binary by an unknown Chinese author. No source code, no
build scripts and no contact details were published with it, and the release
carries no licence or attribution, so there is nobody to ask and nothing to cite
beyond the binary itself. Every claim in `reconstructed/` is therefore labelled by
how it was obtained: measured from that binary, taken from published guides, or
our own design (see [docs/provenance.md](docs/provenance.md)).
