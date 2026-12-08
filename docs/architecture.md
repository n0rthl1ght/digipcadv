# Architecture

## Two layers, one source of truth

```
reconstructed/            portable model, no libc, no hardware
  include/digiadv_local.h     LocalState, clock and rule API
  src/digiadv_local.cpp       needs, care, evolution, training, items, saves
  src/digiadv_battle.cpp      battle maths and session state
  src/digiadv_link.cpp        link protocol, usable over any byte transport
  include/digiadv_*.h         generated catalogues (species, evolutions, jogress)
  tests/                      26 host suites + a libc-free shim

cardputer-test-app-idf/   firmware shell
  main/app_main.cpp           screens, input, drawing, NVS, SD, LED
  main/sd_sprites.cpp         sprite loading from SD with built-in fallback
  main/link_net.cpp           Wi-Fi / ESP-NOW transport for the link protocol
```

The firmware never re-implements a rule. It calls the model and renders the
result, which is why the same model code compiles for Xtensa (firmware) and for
x86-64 (tests) with no `#ifdef` around the game logic.

## State

`LocalState` is a plain struct; the save record is a byte-for-byte serialisation
of its persistent fields.

* **Fixed layout, versioned loader.** Version 25, 216 bytes (reads back to version 9). `deserialize_state`
  accepts older versions (each with its own minimum size) and fills the rest with
  defaults, so an old card still boots.
* **Two pets.** `state` is the active one, `partner` the second slot. `P` swaps
  the structs while preserving UI fields; only the active pet is fed/trained, but
  both age and both can evolve.
* **Derived values are never stored.** Condition and Effort hearts, battle power,
  max HP and the slugs are computed from counters on demand, so they cannot drift
  away from the numbers they describe.

## Clocks

Everything advances from `dt_ms` passed into `tick_*` functions; there is no
hidden `millis()` inside the model. That makes a 12-hour evolution testable in
milliseconds.

```
tick_needs      hunger drain and its call, energy decay and auto-sleep
tick_sleep      rest recovery, wake conditions, disturbances
tick_evolution  stage clock, gate checks, branch selection
tick_death_clock starvation/injury/neglect timers
tick_home       walking, hopping, the sleep "z" letters
```

## Evolution

1. The stage gate must be open: time awake and fit, trainings, proficiency,
   mistake ceiling.
2. `next_species_for()` walks the 820 edges out of the current species and tests
   each against the counters. Edges are ordered by source priority (the device's
   own line first, then Digital Monster Color / curated, then Pendulum) and by
   specificity inside a source, so a generic branch cannot shadow the line the
   game is actually about.
3. A blocked edge (a requirement the model cannot evaluate) is never selected,
   not even as a fallback — stripping the unknown term would turn a conditional
   branch into an unconditional one.
4. On a match: form changes, per-form counters reset, the win ratio survives, and
   the firmware queues the animation.

Jogress is the same machinery with a partner requirement instead of counters.

## Battles

`digiadv_battle.cpp` holds the arithmetic: hit chance from the power ratio plus
attribute modifiers, damage from a base term plus power and stats, HP from the
form's HP plus Life. `battle_session` drives exchanges; the firmware only
animates the deltas.

Link battles reuse the same session code: both sides receive the same seed and
exchange hashed action records, so the outcome is identical on both devices
without sending the whole state.

## Saves

`serialize_state` / `deserialize_state` are pure functions over a buffer. The
firmware writes that buffer to NVS and mirrors it to SD with a small header
(magic `DSA1`, version, size, game clock, FNV-1a checksum). On boot the newer of
the two wins; an empty NVS restores from SD.

The mirror exists because NVS lives wherever the partition table says — a
Launcher install moves it, and without the mirror the pet silently becomes an
egg. See `docs/building.md`.

## UI

`app_main.cpp` is a single-file renderer: one `draw()` dispatch per screen, into
a 240×135 canvas that is pushed in one blit. Lists are built as arrays of
`(colour, text)` rows with an optional "rule" row, then drawn with a scroll
offset; that is what keeps the three status pages within one screen and lets the
same 8-row window serve pages of different lengths.

## Testing strategy

* **Model first.** Every rule that can be tested without pixels has a host suite.
* **Libc-free.** The suites link against `tests/host_shim.cpp` instead of libc, so
  a test cannot accidentally depend on something the device lacks.
* **No stale objects.** The runner rebuilds everything each time; a stale object
  once produced a false green.
* **Data audits.** `audit_evolutions.py` checks eight invariants over the graph,
  `audit_reachability.py` proves every branch can actually be reached.
* **Device facts are logged, not assumed.** Field reports about a counter moving
  are answered by a log line (`train mode 3 ev +5 pool 10 stat 22`,
  `jogress ... pools ... stats ...`) instead of a guess.

## Backdrop idea (not implemented, decided 2026-12-05)

Source assets: `humulos.com/digimon/images/dot/dmc/ui/bg_*.png` and
`humulos.com/digimon/images/dot/penc/ui/bg_*.png` (~44 and ~35 images, PNG 96×96
RGBA). Owner decision: **no binding to eggs or releases** — they are simply a set of
selectable backdrops, a palette of scenes rather than an evolution or release rule.

If this is picked up later, the open question is only fitting 96×96 onto the 240×135
panel: native size centred (full scene, dark surround) or integer ×2 (192×192, cropped
top and bottom). One RGB565 backdrop is 18 KB, so all of them fit on SD the same way
sprites do, loaded by name with a plain-colour fallback.

## Battle balance (tuning, not recovered data)

The published sources carry no opponent statistics: the original device computes online
battle damage on a server, so there is no local formula to copy. Everything below is our
own tuning and is recorded as such.

**The asymmetry that was fixed.** Health used to be `form.hp + life*2` for the pet and
`form.hp` for the opponent. A Perfect-stage pet therefore entered fights with about 147
health against 33 — a four- to five-fold advantage, so stage five onwards won 95-99% of
local battles regardless of training.

**What it is now.** Both sides use one function: `hp + life`, floored at the form's own
base, so a point of Life is a point of health and training only ever adds. The opponent
takes a life seed of `power/4 + 1`, i.e. half the pet's own seed, which keeps the pet
ahead without making the opponent a paper wall.

**Attack and defence.** The opponent's attack, defence, ranged attack and ranged defence
are seeded from its power with the same ratios a fresh pet gets (`/4`, `/5`, `/5`, `/6`)
plus a stage term, and then follow whatever the pet trained above its own seed through a
stage share: nothing at Child, a quarter at Adult and Perfect, a third from Ultimate. The
owner lowered these deliberately — training should pay off. Ranged is tracked separately, so training only melee does not dodge the bar.
Guarding still doubles the defender's defence term, so blocking scales with training.

**Reward.** A won local battle pays five DP (it paid three until 2026-12-06).

**Damage curve.** `3 + attack/5 - defence/9`, plus the charge rank or the skill bonus.
With the smaller health pools this keeps a fight at roughly 13-26 exchanges instead of
running into the 40-exchange cap.

**Measured win rates** (400 fights per stage, the median-power form of that stage,
mixed tactics, seeds varied): without training 51/55/75/61% for stages 3-6, with 15
points trained into every stat 85/84/90/89%, with 30 points 97/93/96/97%.
