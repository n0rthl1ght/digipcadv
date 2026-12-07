#include "digiadv_training_session.h"

using namespace digiadv;

constexpr bool stamina_four_rounds() {
  OriginalTrainingSession session;
  if (!training_start(session, OriginalTrainingMode::Stamina)) return false;
  if (!training_record_timing(session, 0)) return false;
  if (!training_record_timing(session, 101)) return false;
  if (!training_record_timing(session, 241)) return false;
  if (session.finished || session.accumulated_points != 160) return false;
  if (!training_record_timing(session, 100)) return false;
  return session.finished && session.completed_trials == 4 &&
         session.accumulated_points == 260 && session.grade == 2 &&
         !training_record_timing(session, 0);
}

constexpr bool other_modes() {
  OriginalTrainingSession session;
  if (!training_start(session, OriginalTrainingMode::Strength)) return false;
  if (!training_record_strength(session, 50) ||
      !training_record_strength(session, 69) ||
      !training_record_strength(session, 44)) return false;
  if (!session.finished || session.grade != 2) return false;
  if (!training_start(session, OriginalTrainingMode::Defense)) return false;
  if (training_record_strength(session, 50)) return false;
  for (int n = 0; n < 3; ++n) if (!training_record_timing(session, 241)) return false;
  if (!session.finished || session.grade != 1) return false;
  if (!training_start(session, OriginalTrainingMode::Resist)) return false;
  for (int n = 0; n < 3; ++n) if (!training_record_resist(session, 1, 1)) return false;
  if (!session.finished || session.grade != 3) return false;
  if (!training_start(session, OriginalTrainingMode::Shooting)) return false;
  if (!training_record_shooting(session, 4, 6)) return false;
  return session.finished && session.grade == 2 && session.completed_trials == 1;
}

constexpr bool strength_wave() {
  if (training_strength_gauge(0, 0) != 0 ||
      training_strength_gauge(600, 0) != 33 ||
      training_strength_gauge(1200, 0) != 66 ||
      training_strength_gauge(1800, 0) != 100 ||
      training_strength_gauge(2400, 0) != 67 ||
      training_strength_gauge(1200, 1) != 72 ||
      training_strength_gauge(1200, 2) != 77) return false;
  OriginalTrainingSession session;
  if (!training_start(session, OriginalTrainingMode::Strength)) return false;
  if (!training_record_strength_release(session, 900) ||
      !training_record_strength_release(session, 833) ||
      !training_record_strength_release(session, 776)) return false;
  return session.finished && session.grade == 3 &&
         session.accumulated_points == 300;
}

static_assert(stamina_four_rounds());
static_assert(other_modes());
static_assert(strength_wave());

int main() {
  OriginalTrainingSession session;
  if (!training_start(session, OriginalTrainingMode::Agility)) return 1;
  if (!training_record_agility(session, 103.0f, 10)) return 2;
  return session.finished && session.last_points == 41 && session.grade == 1 ? 0 : 3;
}
