#include "digiadv_training_rules.h"

static_assert(digiadv::training_required_trials(0) == 4);
static_assert(digiadv::training_required_trials(1) == 3);
static_assert(digiadv::training_required_trials(2) == 3);
static_assert(digiadv::training_required_trials(3) == 1);
static_assert(digiadv::training_required_trials(4) == 3);
static_assert(digiadv::training_required_trials(5) == 1);
static_assert(digiadv::training_required_trials(6) == 0);
static_assert(digiadv::training_required_trials(digiadv::OriginalTrainingMode::Stamina) == 4);
static_assert(digiadv::training_required_trials(digiadv::OriginalTrainingMode::Strength) == 3);
static_assert(digiadv::training_required_trials(digiadv::OriginalTrainingMode::Defense) == 3);
static_assert(digiadv::training_required_trials(digiadv::OriginalTrainingMode::Shooting) == 1);
static_assert(digiadv::training_required_trials(digiadv::OriginalTrainingMode::Resist) == 3);
static_assert(digiadv::training_required_trials(digiadv::OriginalTrainingMode::Agility) == 1);
static_assert(digiadv::kShootingTargets == 6);
static_assert(digiadv::kShootingAmmo == 10);
static_assert(digiadv::kShootingDurationMs == 20000);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Stamina, 0) == 1400);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Stamina, 3) == 1150);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Strength, 2) == 6000);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Defense, 0, 0) == 1350);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Defense, 0, 4) == 1510);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Defense, 1, 5) == 0);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Resist, 0, 0) == 900);
static_assert(digiadv::training_event_ms(digiadv::OriginalTrainingMode::Resist, 2, 4) == 1380);
static_assert(digiadv::training_resist_points(1, 1) == 100);
static_assert(digiadv::training_resist_points(1, 2) == 0);
static_assert(digiadv::training_shooting_points(0, 4) == 0);
static_assert(digiadv::training_shooting_points(3, 5) == 60);
static_assert(digiadv::training_shooting_points(4, 6) == 66);
static_assert(digiadv::training_shooting_points(6, 10) == 60);
static_assert(digiadv::training_shooting_points(5, 5) == 100);
static_assert(digiadv::training_shooting_points(1, 0) == 0);

std::uint8_t agility_compilation_probe(float height, std::uint32_t chain) {
  return digiadv::training_agility_points(height, chain);
}
static_assert(digiadv::training_timing_points(100) == 100);
static_assert(digiadv::training_timing_points(101) == 60);
static_assert(digiadv::training_timing_points(240) == 60);
static_assert(digiadv::training_timing_points(241) == 0);
static_assert(digiadv::training_strength_points(44) == 100);
static_assert(digiadv::training_strength_points(43) == 60);
static_assert(digiadv::training_strength_points(68) == 60);
static_assert(digiadv::training_strength_points(69) == 0);

static_assert(digiadv::training_grade(0, 4 * 49) == 1);
static_assert(digiadv::training_grade(0, 4 * 50) == 2);
static_assert(digiadv::training_grade(3, 84) == 2);
static_assert(digiadv::training_grade(3, 99) == 2);
static_assert(digiadv::training_grade(3, 100) == 3);
static_assert(digiadv::training_grade(6, 100) == 0);

static_assert(digiadv::training_base_ev(1) == 0);
static_assert(digiadv::training_base_ev(2) == 3);
static_assert(digiadv::training_base_ev(3) == 5);
static_assert(digiadv::training_ev_after_cap(98, 5) == 100);
static_assert(digiadv::training_ev_after_cap(20, 3) == 23);
