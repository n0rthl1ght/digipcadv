// Hunger/strength decay and the call light that produces care mistakes.
#include "digiadv_local.h"
#include <cstdint>

using namespace digiadv;

static unsigned long long failures = 0;
extern "C" void host_note_failure(unsigned int bit);

static void check(bool cond, int bit) {
  if (cond) return;
  failures |= (1ull << bit);
  host_note_failure(static_cast<unsigned int>(bit));
}

extern "C" int run_tests() {
  // Compressed timings so the test runs instantly: 1 s per hunger heart, 2 s grace.
  NeedsConfig cfg;
  cfg.hunger_interval_ms = 1000;
  cfg.call_grace_ms = 2000;

  // --- hearts fall one per interval, then the call light comes on ----------
  LocalState a;
  a.stage = 3; set_species(a, "Agumon");   // an egg does not eat
  check(a.hunger_hearts == 100 && a.strength_hearts == 4, 0);
  tick_needs(a, 1000, cfg);
  check(a.hunger_hearts == 75, 1);
  check(!a.hunger_call, 2);              // still has hearts, no call yet
  tick_needs(a, 4000, cfg);
  check(a.hunger_hearts == 0, 3);
  check(a.hunger_call, 4);               // empty meter calls
  check(a.mistakes == 0, 5);             // but the grace period is still running

  // --- an unanswered call books exactly one mistake ------------------------
  tick_needs(a, 2000, cfg);
  check(a.mistakes >= 1, 6);
  check(!a.hunger_call, 7);              // light went out

  // --- answering the call prevents the mistake ----------------------------
  LocalState b;
  b.stage = 3; set_species(b, "Agumon");   // an egg does not eat
  b.item_count = 1;
  NeedsConfig hunger_only = cfg;
  tick_needs(b, 5000, hunger_only);      // meter empty, call lit
  check(b.hunger_call, 8);
  feed(b);                               // answer it
  check(!b.hunger_call, 9);
  check(b.hunger_hearts == 25, 10);      // Normal Meat restores 25/100 points
  const std::uint32_t mistakes_after_feed = b.mistakes;
  tick_needs(b, 1500, cfg);              // grace would have expired
  check(b.mistakes == mistakes_after_feed, 11);

  // Filling the four-heart meter grants a 60-minute buffer, then the next loss
  // waits a full configured species interval. Energy's idle grace works likewise.
  LocalState full; full.stage = 3; set_species(full, "Agumon");
  full.hunger_hearts = 75;
  full.energy = 98;
  full.energy_decay_ms = 59000;
  full.item_count = 1;
  feed(full);
  check(full.hunger_hearts == 100 && full.hunger_timer_ms == 0, 30);
  check(full.hunger_full_pause_ms == 60u * 60u * 1000u, 31);
  check(full.energy == 100 && full.energy_full_pause_ms == 60u * 60u * 1000u, 32);
  check(full.energy_decay_ms == 0, 38);
  tick_needs(full, 60u * 60u * 1000u, cfg);
  check(full.hunger_hearts == 100 && full.hunger_full_pause_ms == 0, 33);
  check(full.energy == 100 && full.energy_full_pause_ms == 0, 34);
  tick_needs(full, 1000, cfg);
  check(full.hunger_hearts == 75, 35);

  // All Child Digimon use the Child-stage median (43 minutes).
  LocalState species_rate; species_rate.stage = 3; set_species(species_rate, "Agumon");
  // The meter drains one point at a time so the home indicator moves smoothly.
  // One interval still costs exactly one heart, so a minute before the boundary
  // the value is inside the first heart, not still 100.
  tick_needs(species_rate, 42u * 60u * 1000u);
  check(species_rate.hunger_hearts > 75 && species_rate.hunger_hearts < 100, 36);
  tick_needs(species_rate, 60u * 1000u);
  check(species_rate.hunger_hearts == 75, 37);

  // Angoramon follows the same Child-stage median as every other Child.
  LocalState stage_median; stage_median.stage = 3; set_species(stage_median, "Angoramon");
  tick_needs(stage_median, 42u * 60u * 1000u);
  check(stage_median.hunger_hearts > 75 && stage_median.hunger_hearts < 100, 39);
  tick_needs(stage_median, 60u * 1000u);
  check(stage_median.hunger_hearts == 75, 40);

  // Omegamon Alter-S has a card-specific 66-minute value, but stage-based
  // mode intentionally uses the Super Ultimate median of 63 for every species.
  LocalState uniform_stage; uniform_stage.stage = 7; set_species(uniform_stage, "Omegamon Alter-S");
  tick_needs(uniform_stage, 62u * 60u * 1000u);
  check(uniform_stage.hunger_hearts > 75 && uniform_stage.hunger_hearts < 100, 41);
  tick_needs(uniform_stage, 60u * 1000u);
  check(uniform_stage.hunger_hearts == 75, 42);

  // --- the call light is hunger only now ----------------------------------
  // Stamina became energy (owner decision 2026-12-08): there is no strength meter
  // left to drain, so an empty stomach books exactly one mistake.
  LocalState c;
  c.stage = 3; set_species(c, "Agumon");   // an egg does not eat
  tick_needs(c, 5000, cfg);
  check(c.hunger_call && !needs_calling(c) == false, 12);
  tick_needs(c, 2000, cfg);
  check(c.mistakes == 1, 13);

  // --- hunger and strength timers pause during sleep -----------------------
  LocalState d;
  d.stage = 3; set_species(d, "Agumon");   // an egg does not eat
  d.sleeping = true;
  d.hunger_hearts = 25;
  d.hunger_timer_ms = 700;
  tick_needs(d, 5000, cfg);
  check(d.hunger_hearts == 25 && d.hunger_timer_ms == 700, 14);
  check(!d.hunger_call && d.mistakes == 0, 15);
  disturb_sleep(d);
  tick_needs(d, 300, cfg);
  check(d.hunger_hearts == 0 && d.hunger_call && d.mistakes == 0, 19);

  // --- needs_calling reports the lit light --------------------------------
  LocalState e;
  e.stage = 3; set_species(e, "Agumon");   // an egg does not eat
  check(!needs_calling(e), 16);
  tick_needs(e, 5000, cfg);
  check(needs_calling(e), 17);

  // --- mistakes eventually cross the evolution gate ----------------------
  // The 3 -> 4 gate allows at most 5 mistakes; let the pet be neglected.
  LocalState f;
  f.stage = 3; set_species(f, "Agumon");   // an egg does not eat
  f.hunger_hearts = 0;
  f.hunger_call = true;
  for (int i = 0; i < 6; ++i) {
    tick_needs(f, 2000, cfg);
    // re-arm so each cycle books another mistake
    f.hunger_hearts = 0;
    f.hunger_call = true;
  }
  check(f.mistakes >= 5, 18);

  // --- stamina is energy: running out is not a mistake --------------------
  // The pet lies down by itself and the firmware flashes the blue light. Ten
  // points drain one per minute, so ten minutes of awake time empties it.
  LocalState tired;
  tired.stage = 3; set_species(tired, "Agumon");
  tired.energy = 2;
  tired.energy_decay_ms = 0;
  NeedsConfig slow = cfg;
  slow.hunger_interval_ms = 0;      // isolate energy from hunger
  tick_needs(tired, 60000, slow);
  check(!tired.sleeping && tired.energy == 1, 50);
  tick_needs(tired, 60000, slow);
  check(tired.sleeping && tired.energy == 0, 51);
  check(tired.mistakes == 0, 52);
  check(!needs_calling(tired), 53);

  // --- a session in progress is allowed to finish -------------------------
  // The pet must not fall asleep under the player's hands: on the battle or the
  // training screen the collapse waits, and the screen returns home afterwards.
  LocalState busy;
  busy.stage = 3; set_species(busy, "Agumon");
  busy.energy = 1;
  busy.screen = LocalScreen::BattleGame;
  tick_needs(busy, 60000, slow);
  check(busy.energy == 0 && !busy.sleeping, 54);
  busy.screen = LocalScreen::Home;
  tick_needs(busy, 1000, slow);
  check(busy.sleeping, 55);

  // Food points map to four whole-heart units (minimum one for nonzero food).
  check(fullness_to_hearts(0) == 0, 20);
  check(fullness_to_hearts(25) == 1, 21);
  check(fullness_to_hearts(45) == 1, 22);
  check(fullness_to_hearts(60) == 2, 23);
  check(fullness_to_hearts(100) == 4, 24);

  // Pendulum starvation counts empty-meter episodes per form. Canon (FAQ): the pet
  // dies after "letting the hunger meter empty 20 times without refilling it
  // completely", so a partial meal must NOT clear the count — only a full meter does.
  {
    LocalState starvation;
    starvation.stage = 3;
    starvation.hunger_hearts = 1;
    starvation.item_count = 1;
    NeedsConfig fast_hunger;
    fast_hunger.hunger_interval_ms = 1;
    tick_needs(starvation, 1, fast_hunger);
    check(starvation.hunger_hearts == 0 && starvation.hunger_empty_count == 1, 25);
    // One heart of meat lifts the meter off zero but leaves it short of full.
    feed(starvation);
    check(starvation.hunger_hearts > 0 && starvation.hunger_hearts < 100, 26);
    check(starvation.hunger_empty_count == 1, 56);

    // Fill it right up: that is what the canon reset waits for. One meat is 25
    // points, so a meter at 75 lands exactly on full.
    starvation.hunger_empty_count = 5;
    starvation.hunger_hearts = 75;
    starvation.item_count = 1;
    feed(starvation);
    check(starvation.hunger_hearts == 100 && starvation.hunger_empty_count == 0, 57);
  }

  // The counter has to be able to reach the threshold in play, not only by hand: this
  // drives twenty empty/partial-feed cycles and then asks the death rule.
  {
    LocalState starving;
    starving.stage = 3;
    set_species(starving, "Agumon");
    NeedsConfig fast_hunger;
    fast_hunger.hunger_interval_ms = 1;
    for (int episode = 0; episode < 20; ++episode) {
      starving.hunger_hearts = 1;
      tick_needs(starving, 1, fast_hunger);
      starving.hunger_hearts = 1;      // partial meal, never a full meter
      starving.hunger_call = false;
    }
    check(starving.hunger_empty_count == 20, 58);
    check(death_cause(starving, EggProduct::PendulumColor) == DeathCause::StarvationCount, 59);
  }

  // A prolonged injury is a real Condition penalty, but it has to be earned frame by
  // frame: a stalled tick must not be able to deliver it (that bug handed out two
  // hearts for two injuries that were healed immediately).
  {
    LocalState hurt;
    hurt.stage = 3;
    set_species(hurt, "Agumon");
    hurt.injured = true;
    DeathConfig dcfg;
    const std::uint8_t before = condition_hearts(hurt);
    // One monster tick of ten hours would previously pay out at once.
    tick_death_clock(hurt, 10u * 3600u * 1000u, dcfg);
    check(condition_hearts(hurt) == before, 30);   // clamped to 60 s: no heart yet
    // 60 seconds per tick: a real hour of exposure earns exactly one. The first call
    // already banked 60 s, so 58 more bring the total to 59 minutes.
    for (int i = 0; i < 58; ++i) tick_death_clock(hurt, 60u * 1000u, dcfg);
    check(condition_hearts(hurt) == before, 31);   // 59 minutes: still nothing
    tick_death_clock(hurt, 60u * 1000u, dcfg);
    check(condition_hearts(hurt) == before + 1, 32);  // one heart, at the hour mark
    tick_death_clock(hurt, 60u * 1000u, dcfg);
    check(condition_hearts(hurt) == before + 1, 33);  // and only one per episode
    // Healing ends the episode: exposure restarts, so a short second injury pays
    // nothing. A second full hour is what the mechanic intends to charge for.
    hurt.injured = false;
    tick_death_clock(hurt, 1000u, dcfg);
    hurt.injured = true;
    tick_death_clock(hurt, 10u * 60u * 1000u, dcfg);  // clamped, and fractional
    check(condition_hearts(hurt) == before + 1, 34);
    for (int i = 0; i < 61; ++i) tick_death_clock(hurt, 60u * 1000u, dcfg);
    check(condition_hearts(hurt) == before + 2, 35);  // a second hour costs a second
  }

  // --- Baby I eats at a playable rate -------------------------------------
  // The published card gives a three-minute heart, which is fine on the device where
  // Baby I lasts ten minutes. Our 1 -> 2 gate keeps it for thirty, so the interval is
  // stretched there and nowhere else: a heart takes six minutes, the meter lasts 24.
  {
    LocalState baby;
    baby.stage = 1;
    set_species(baby, "Botamon");
    tick_needs(baby, 5u * 60u * 1000u);
    check(baby.hunger_hearts > 75 && baby.hunger_hearts < 100, 60);   // inside the first heart
    tick_needs(baby, 60u * 1000u);
    check(baby.hunger_hearts == 75, 61);    // six minutes: one whole heart
    tick_needs(baby, 18u * 60u * 1000u);
    check(baby.hunger_hearts == 0 && baby.hunger_call, 62);   // empty at 24 minutes
    // Baby II keeps the published 30-minute heart unchanged.
    LocalState toddler;
    toddler.stage = 2;
    set_species(toddler, "Koromon");
    tick_needs(toddler, 29u * 60u * 1000u);
    check(toddler.hunger_hearts > 75 && toddler.hunger_hearts < 100, 63);
    tick_needs(toddler, 60u * 1000u);
    check(toddler.hunger_hearts == 75, 64);
  }

  return failures ? 1 : 0;
}
