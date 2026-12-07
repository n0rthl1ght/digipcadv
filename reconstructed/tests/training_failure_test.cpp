// Failure-path checks for the six training games: every mode must resolve to a
// miss/failure instead of hanging or silently succeeding. Build with the same
// libc-free recipe as tests/training_play_test.cpp plus tests/host_shim.cpp.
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
  // Stamina: jumping at t=0 lands long before the obstacle -> 0 points.
  LocalState st; st.stage = 3; st.training_mode = TrainingMode::Stamina; training_begin(st);
  int g1 = 0;
  while (!st.training_finished && g1++ < 3000) {
    if (!st.play.jumped) training_action(st, 0);
    training_update(st, 20);
  }
  check(st.training_finished, 0);
  check(st.training_session.completed_trials == 4, 1);
  check(st.training_session.accumulated_points == 0, 2);

  // Strength: pressing and never releasing must not hang and must score 0.
  LocalState f; f.stage = 3; f.training_mode = TrainingMode::Strength; training_begin(f);
  int g2 = 0;
  while (!f.training_finished && g2++ < 3000) {
    if (!f.training_holding && !f.play.resolved) training_action(f, 0);
    training_update(f, 40);
  }
  check(f.training_finished, 3);
  check(f.training_session.completed_trials == 3, 4);
  check(f.training_session.accumulated_points == 0, 5);

  // Strength: never pressing also resolves all three trials.
  LocalState f2; f2.stage = 3; f2.training_mode = TrainingMode::Strength; training_begin(f2);
  int g3 = 0;
  while (!f2.training_finished && g3++ < 3000) training_update(f2, 40);
  check(f2.training_finished, 6);
  check(f2.training_session.accumulated_points == 0, 7);

  // Defense: never blocking -> all trials miss.
  LocalState d; d.stage = 3; d.training_mode = TrainingMode::Defense; training_begin(d);
  while (!d.training_finished) training_update(d, 20);
  check(d.training_session.completed_trials == 3, 8);
  check(d.training_session.accumulated_points == 0, 9);

  // Agility: falling out of the field must end the run as a failure, not a hang.
  //
  // The pet starts at x=60, which always has a ledge somewhere under it (the four
  // ledges are staggered so one of them covers that column at every moment), so a
  // stationary pet bounces and never falls. That made the original wording of this
  // test -- "standing still must eventually fall" -- assert something the mode
  // does not do, and the check sat at bit 15 where the eight-bit exit status hid
  // it. A pet placed outside the ledges' reach (they span 16..161) does fall, which
  // is the path the failure flag exists for.
  LocalState a; a.stage = 3; a.training_mode = TrainingMode::Agility; training_begin(a);
  a.play.player_x = 200.0f;
  a.play.agility_x = 200;   // no ledge can ever be under this column
  int g4 = 0;
  while (!a.training_finished && g4++ < 4000) training_update(a, 20);
  check(a.training_finished, 10);
  check(a.training_session.completed_trials == 1, 11);

  // A fall must be flagged as a failure, not silently scored as a timeout.
  check(a.training_failed, 15);

  // Agility: staying under the lowest ledge keeps bouncing -> not a failure.
  LocalState a2; a2.stage = 3; a2.training_mode = TrainingMode::Agility; training_begin(a2);
  int g6 = 0;
  while (!a2.training_finished && g6++ < 4000) {
    // Steer toward the nearest not-yet-cleared platform from the model, rather
    // than a stale fabricated ledge pattern that no longer matched the seeded map.
    int target_index = -1;
    float target_y = 1.0e9f;
    for (int i = 0; i < 6; ++i) {
      const auto& platform = a2.play.agility_platforms[i];
      if (platform.y > a2.play.agility_best_landing_y + 0.1f &&
          platform.y < target_y) {
        target_index = i;
        target_y = platform.y;
      }
    }
    if (target_index >= 0) {
      const auto& target = a2.play.agility_platforms[target_index];
      if (a2.play.player_x + 4.0f < target.x) training_move(a2, 1);
      else if (a2.play.player_x - 4.0f > target.x) training_move(a2, -1);
      else training_move(a2, 0);
    }
    training_update(a2, 20);
  }
  check(a2.training_finished, 16);
  check(a2.play.chain > 0, 17);

  // Shooting: emptying the magazine always ends the run.
  LocalState s; s.stage = 3; s.training_mode = TrainingMode::Shooting; training_begin(s);
  int g5 = 0;
  while (!s.training_finished && g5++ < 2000) { training_action(s, 0); training_update(s, 40); }
  check(s.training_finished, 12);
  check(s.play.ammo == 0, 13);

  // Resist: standing still still resolves all three trials.
  LocalState r; r.stage = 3; r.training_mode = TrainingMode::Resist; training_begin(r);
  while (!r.training_finished) training_update(r, 20);
  check(r.training_session.completed_trials == 3, 14);

  return failures ? 1 : 0;
}
