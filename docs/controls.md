# Controls and screens

The Cardputer has a 56-key keyboard and printed arrow-style keys. The firmware
reads the **base characters** the installed component reports, so the arrows work
without `Fn`:

```
;  = up      ,  = left      .  = down      /  = right
```

The physical arrow caps sit on those keys; `WASD` works wherever a screen maps
them, and the help overlay uses `W/S` for scrolling.

## Global keys

| Key | Action |
| --- | --- |
| `Enter` / `Space` | confirm / open / use |
| `Esc` | back |
| `P` | swap displayed pet (active ↔ partner) — status/training/battle menus |
| `K` | assign partner from the catalogue (partner screen) |
| `J` | Jogress with the partner, when a rule matches |
| `M` | Mode change, when the species has one |
| `Ctrl+L` | lock/unlock keys |
| arrows | move / walk |

## Home screen

Top row: three meters (hunger, energy, HP). Each cube is 20 points; a remainder
of 10 or more fills the left half of the next cube. Battery icon on the right.

Bottom strip, seven icons:

```
1 status   2 feed   3 train   4 battle   5 sleep   6 database   7 system
```

`A/D` (or arrows) walk the strip, `Enter` opens. Feeding, training and battling
are locked for an egg; status, database and system stay available.

## STATUS (three pages)

`A/D` switches page, `W/S` scrolls the current page.

* **STATUS** — `INFO` (stage, age), `CHARACTERISTICS` (battle power, HP, item
  bonus), `STATS` (Life, Melee/Ranged Attack/Defense, Speed), `CARE` (care
  mistakes, injuries, overfeed, sleep disturbances, Condition, Effort), `RECORD`
  (local battles and wins, online record).
* **TRAINING** — `ENERGY`, the six EV pools, `PROGRESS` (trainings, battles,
  Effort).
* **EVOLUTION** — the live countdown, the stage gate (time, trainings,
  proficiency and, from stage III, `Mood required 91`), every branch out of the
  current form with its conditions, and a `Jogress to` block for the fusions that
  need the second pet, each with its partner requirement and the egg it needs when
  the pet's own egg lacks it, plus a `Mode change` block for species with an
  alternate form (`M` performs it). `W/S` scrolls the list.

## FEED / MEDICINE

`arrows` select, `Enter` uses, `S` opens the shop, `B` the bag. Locked while the
pet sleeps.

Items: Normal Meat (free), Large Meat, Nutritious Meal, Attack Potion, Defense
Potion, Healing Medicine, HP Potion, EV Reset (one-time, empties all six EV pools).

## TRAINING menu

`arrows` select one of the six modes, `Enter` starts. Each run has a short
`READY` interstitial; `Esc` aborts. After the run the result screen shows grade,
EV award and the stat gain; settlement is saved immediately.

In-run controls:

| Mode | Controls |
| --- | --- |
| Stamina | `Enter` / `Space` on the marker |
| Strength | `Enter` / `Space` to stop the cursor |
| Defense | `Enter` / `Space` inside the window |
| Shooting | `A/D` move, `Enter` fire |
| Resist | `A/D` or `Up/Down` move the catcher, `Enter` catch |
| Agility | tilt the device, or `A/D`; `C` recalibrates the tilt zero, `I`/`Esc` back |

## BATTLE

Two entries: `Start local battle`, `Online battle`. `Esc` back.

During a fight: `1` melee, `2` defend, `3` skill, `Enter` confirm (the original
shows exactly these three commands). `Esc` after the result returns to the menu.

## SLEEP

`Enter` on the sleep icon puts the pet to bed immediately. There is no schedule
and no penalty; waking early costs a sleep disturbance. Energy and HP recover
1/minute, and the pet wakes itself when both are full.

## DATABASE

Species catalogue. `arrows` browse, `Enter` opens the reference sheet, `K` makes
that species the partner. `Esc` back.

## SYSTEM

| Row | Action |
| --- | --- |
| Sound | on/off |
| Brightness | 255 → 160 → 80 |
| LED | on/off (ADV: shares the backlight rail) |
| Save | write the save record now |
| Save info | dump the record and log tail to SD |
| Background | cycle scene |
| Reset | two-step arming, then wipe |

## Evolution screen

A full-screen sequence: progress bar with a percentage, the old form dissolving
into the new one, a title that switches to the completion text. While it plays,
keys are ignored except the acknowledgement after the progress finishes
(`Enter`, `Space` or `Esc`). If two evolutions land together — both pets ageing
on the same tick, or a hatch plus an evolution — the second is queued and starts
the moment you close the first window.

