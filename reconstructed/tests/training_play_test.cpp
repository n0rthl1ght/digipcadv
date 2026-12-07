// Host simulation of the six training games. Runs without libc: build with
//   g++-15 ... -nostdlib -static -o sim tests/training_play_test.cpp src/digiadv_local.cpp -lgcc
// and the exit code is the failure bitmask (0 = all checks passed).
// The exact invocation is recorded in RECONSTRUCTION-SPEC.md.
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
  // Shooting: fire when an active moving target crosses the fixed firing line.
  LocalState s; s.stage = 3;
  s.stage = 3;                      // an egg cannot train, so the suites need a form
  set_species(s, "Agumon");
  s.training_mode = TrainingMode::Shooting;
  training_begin(s);
  while (!s.training_finished) {
    bool ready = false;
    for (std::uint8_t target = 0; target < kShootingTargets; ++target) {
      if ((s.play.target_mask & (1u << target)) && training_shooting_hit_at(
              s.play.elapsed_ms, target, kShootingShotX)) ready = true;
    }
    if (ready && s.play.ammo > 0) {
      training_action(s, 0);
    }
    training_update(s, 40);
  }
  check(s.training_session.last_points >= 60, 0);
  check(s.play.hits >= 3, 1);

  // Resist: follow the projectile lane -> every trial should be caught.
  LocalState r; r.stage = 3;
  r.stage = 3;
  r.training_mode = TrainingMode::Resist;
  training_begin(r);
  while (!r.training_finished) {
    if (r.play.catcher_lane != r.play.projectile_lane) {
      training_move(r, r.play.catcher_lane < r.play.projectile_lane ? 1 : -1);
    }
    training_update(r, 40);
  }
  check(r.training_session.last_points == 100, 2);
  check(r.training_session.grade == 3, 3);

  // Strength: release exactly on gauge centre -> perfect on all three trials.
  LocalState f; f.stage = 3;
  f.stage = 3;
  f.training_mode = TrainingMode::Strength;
  training_begin(f);
  int guard = 0;
  while (!f.training_finished && guard++ < 2000) {
    if (!f.training_holding && !f.play.resolved) training_action(f, 0);
    training_update(f, 40);
    if (f.training_holding && f.training_hold >= 50) training_release(f, 0);
  }
  check(f.training_session.last_points == 100, 4);
  check(f.training_session.grade == 3, 5);

  // Stamina: perfect timing on every trial -> grade 3.
  LocalState st; st.stage = 3;
  st.stage = 3;   // an egg cannot train
  st.training_mode = TrainingMode::Stamina;
  training_begin(st);
  while (!st.training_finished) {
    const auto impact_ms = st.play.event_ms * 84u / 100u;
    if (!st.play.jumped && st.play.elapsed_ms + 20 >= impact_ms) training_action(st, 0);
    training_update(st, 20);
  }
  check(st.training_session.completed_trials == 4, 6);
  check(st.training_session.grade == 3, 7);

  // Defense: block on the arrival tick -> perfect; blocking immediately -> zero.
  LocalState dp; dp.stage = 3;
  dp.stage = 3;   // an egg cannot train
  dp.training_mode = TrainingMode::Defense;
  training_begin(dp);
  while (!dp.training_finished) {
    if (!dp.play.block_used && dp.play.elapsed_ms + 20 >= dp.play.event_ms) training_action(dp, 0);
    training_update(dp, 20);
  }
  check(dp.training_session.last_points == 100, 8);
  check(dp.training_session.grade == 3, 9);

  LocalState de; de.stage = 3;
  de.stage = 3;   // an egg cannot train
  de.training_mode = TrainingMode::Defense;
  training_begin(de);
  training_action(de, 0);  // immediate block, far too early
  while (!de.training_finished) training_update(de, 20);
  check(de.training_session.last_points == 0, 10);

  // --- clearing every target ends the run ---------------------------------
  {
    check(training_shooting_target_anchor_x(0, 0) == 41, 33);
    check(training_shooting_target_anchor_x(0, 5) == 261, 34);
    check(training_shooting_target_anchor_x(48, 0) == 43, 35);
    check(training_shooting_target_anchor_x(48 * 3, 5) == 4, 36);
    check(training_shooting_hit_at(0, 2, kShootingShotX), 37);
    check(!training_shooting_hit_at(1000, 2, kShootingShotX), 38);

    LocalState miss;
    miss.stage = 3;
    miss.training_mode = TrainingMode::Shooting;
    training_begin(miss);
    miss.play.elapsed_ms = 1400;
    training_action(miss, 0);
    check(miss.play.ammo == kShootingAmmo - 1, 39);
    check(miss.play.hits == 0, 40);

    LocalState all;
    all.stage = 3;
    set_species(all, "Agumon");
    all.training_mode = TrainingMode::Shooting;
    training_begin(all);
    while (!all.training_finished) {
      bool ready = false;
      for (std::uint8_t target = 0; target < kShootingTargets; ++target) {
        if ((all.play.target_mask & (1u << target)) && training_shooting_hit_at(
                all.play.elapsed_ms, target, kShootingShotX)) ready = true;
      }
      if (ready && all.play.ammo > 0) {
        training_action(all, 0);
      }
      training_update(all, 40);
    }
    check(all.play.target_mask == 0, 30);      // every target down
    check(all.play.ammo > 0, 31);              // and it did not wait for the ammo
    check(all.training_session.last_points > 0, 32);
  }

  return failures ? 1 : 0;
}
