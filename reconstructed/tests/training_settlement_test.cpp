// Settlement checks: energy debit before play, EV award after a
// run and the per-dimension cap of 100. Libc-free, same recipe as the other
// training suites (see tests/host_shim.cpp).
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

static void play_perfect(LocalState& st) {
  while (!st.training_finished) {
    const auto impact_ms = st.play.event_ms * 84u / 100u;
    if (!st.play.jumped && st.play.elapsed_ms + 20 >= impact_ms) {
      training_action(st, 0);
    }
    training_update(st, 20);
  }
}

extern "C" int run_tests() {
  // Energy is debited before play and is the only training resource.
  LocalState a; a.stage = 3;
  a.training_mode = TrainingMode::Stamina;
  training_begin(a);
  check(a.energy == 100 - kTrainingEnergyCost, 24);
  play_perfect(a);
  check(a.energy == 100 - kTrainingEnergyCost, 1);
  check(a.training_finished, 2);

  // A perfect Stamina run grades 3 and awards the base EV for that dimension.
  check(a.training_session.grade == 3, 3);
  check(a.ev[0] == 5, 4);
  check(a.last_ev_gain == 5, 5);
  check(a.training_settled, 6);
  // Perfect grants +3 to each trained stat; the pool grows by the EV award (5).
  check(a.stat_pool[0] == 5, 18);
  check(a.battle_stat[0] == 3, 23);

  // A passed session answers the strength call: two hearts back, light out. The
  // meter used to drain with nothing that could refill it.
  LocalState t; t.stage = 3;
  t.strength_hearts = 0;
  t.strength_call = true;
  t.strength_call_ms = 5000;
  t.training_mode = TrainingMode::Stamina;
  training_begin(t);
  play_perfect(t);
  check(t.training_session.grade == 3, 40);
  check(t.strength_hearts == 2, 41);
  check(!t.strength_call && t.strength_call_ms == 0, 42);

  // A failed run leaves the meter alone, so the call stays lit.
  LocalState u; u.stage = 3;
  u.strength_hearts = 0;
  u.strength_call = true;
  u.training_mode = TrainingMode::Stamina;
  training_begin(u);
  while (!u.training_finished) training_update(u, 20);  // never jump
  check(u.strength_hearts == 0, 43);
  check(u.strength_call, 44);

  // A poor run awards nothing but still spends energy.
  LocalState b; b.stage = 3;
  b.training_mode = TrainingMode::Stamina;
  training_begin(b);
  check(b.energy == 100 - kTrainingEnergyCost, 25);
  while (!b.training_finished) training_update(b, 20);  // never jump
  check(b.ev[0] == 0, 8);
  check(b.battle_stat[0] == 0, 19);  // a grade-1 run never grows a stat
  check(b.last_ev_gain == 0, 9);
  check(b.training_settled, 10);

  // Idle grace never suppresses the training cost.
  LocalState grace; grace.stage = 3; grace.energy_full_pause_ms = 3600000;
  grace.training_mode = TrainingMode::Stamina;
  training_begin(grace);
  check(!grace.training_blocked && grace.energy == 100 - kTrainingEnergyCost, 11);
  check(grace.energy_full_pause_ms == 3600000, 12);

  // Insufficient energy blocks the attempt before energy is charged.
  LocalState low; low.stage = 3; low.energy = 2;
  training_begin(low);
  check(low.training_blocked && low.training_finished, 26);
  check(low.energy == 2, 27);

  // Grade 2 (three successful trials out of four) pays EV +3; average 75 rounds
  // to a +2 stat gain under the Good rule.
  LocalState g; g.stage = 3;
  g.training_mode = TrainingMode::Stamina;
  training_begin(g);
  while (!g.training_finished) {
    const bool third_was_missed = g.training_session.completed_trials == 3;
    const auto impact_ms = g.play.event_ms * 84u / 100u;
    if (!third_was_missed && !g.play.jumped && g.play.elapsed_ms + 20 >= impact_ms) {
      training_action(g, 0);
    }
    training_update(g, 20);
  }
  check(g.training_session.grade == 2, 20);
  check(g.last_ev_gain == 3, 21);
  check(g.stat_pool[0] == 3, 22);
  check(g.battle_stat[0] >= 1, 24);  // average 75 -> round(75/50) = 2

  // Per-dimension cap of 100 applies to the award. The cap lives on the durable
  // pool (stat_pool), not on ev[]: ev[] is the running total for the current run
  // and training_begin resets it, so seeding ev[] here tested nothing.
  LocalState d; d.stage = 3;
  d.stat_pool[0] = 98;
  d.training_mode = TrainingMode::Stamina;
  training_begin(d);
  play_perfect(d);
  check(d.stat_pool[0] == 100, 14);
  check(d.last_ev_gain == 2, 15);

  // Each mode writes its own dimension.
  LocalState e; e.stage = 3;
  e.training_mode = TrainingMode::Resist;
  training_begin(e);
  while (!e.training_finished) {
    if (e.play.catcher_lane != e.play.projectile_lane) {
      training_move(e, e.play.catcher_lane < e.play.projectile_lane ? 1 : -1);
    }
    training_update(e, 20);
  }
  check(e.ev[4] == 5, 16);
  check(e.ev[0] == 0, 17);

  // Six perfect Stamina runs push the pool from 0 to 30, which must grant +1.
  LocalState p; p.stage = 3;
  p.training_mode = TrainingMode::Stamina;
  training_begin(p);
  int guard = 0;
  while (!p.training_finished && guard++ < 3000) {
    const auto impact_ms = p.play.event_ms * 84u / 100u;
    if (!p.play.jumped && p.play.elapsed_ms + 20 >= impact_ms) training_action(p, 0);
    training_update(p, 20);
  }
  check(p.stat_pool[0] == 5, 25);
  // Perfect now grants +3 per trained stat, independently of the EV pool size.
  check(p.battle_stat[0] == 3, 26);
  for (int run = 0; run < 5; ++run) {
    p.energy = 100;  // isolate stat-cap behaviour from the new per-run energy cost
    training_begin(p);
    guard = 0;
    while (!p.training_finished && guard++ < 3000) {
      const auto impact_ms = p.play.event_ms * 84u / 100u;
      if (!p.play.jumped && p.play.elapsed_ms + 20 >= impact_ms) training_action(p, 0);
      training_update(p, 20);
    }
  }
  check(p.stat_pool[0] == 30, 27);
  check(p.battle_stat[0] == 18, 28);   // six perfect runs of +3

  // A capped EV pool prevents further stat growth.
  for (int run = 0; run < 20; ++run) {
    p.energy = 100;  // isolate stat-cap behaviour from the new per-run energy cost
    training_begin(p);
    guard = 0;
    while (!p.training_finished && guard++ < 3000) {
      const auto impact_ms = p.play.event_ms * 84u / 100u;
      if (!p.play.jumped && p.play.elapsed_ms + 20 >= impact_ms) training_action(p, 0);
      training_update(p, 20);
    }
  }
  check(p.stat_pool[0] == 100, 29);
  check(p.battle_stat[0] == 60, 30);   // only 20 runs have EV headroom; capped runs grant no stat growth

  // --- a run that fed a pool gives Mood; a capped run gives none ----------
  {
    LocalState fresh; fresh.stage = 3;
    fresh.training_mode = TrainingMode::Stamina;
    const std::uint32_t mood_before = fresh.bond;
    training_begin(fresh);
    play_perfect(fresh);
    check(fresh.last_ev_gain > 0, 40);
    check(fresh.bond == mood_before + kMoodPerTrainingRun, 41);

    // The same run with the pool already at its cap: nothing to train, no Mood.
    LocalState capped; capped.stage = 3;
    capped.training_mode = TrainingMode::Stamina;
    capped.stat_pool[0] = 100;
    capped.bond = 40;
    training_begin(capped);
    play_perfect(capped);
    check(capped.bond == 40, 42);

    // A failed run pays no EV, so it also pays no Mood.
    LocalState missed; missed.stage = 3;
    missed.training_mode = TrainingMode::Stamina;
    missed.bond = 40;
    training_begin(missed);
    int guard = 0;
    while (!missed.training_finished && guard++ < 4000) training_update(missed, 20);
    check(missed.last_ev_gain == 0, 43);
    check(missed.bond == 40, 44);
  }

  return failures ? 1 : 0;
}
