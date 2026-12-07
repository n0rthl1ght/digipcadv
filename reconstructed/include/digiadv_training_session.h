#pragma once

#include <cstdint>
#include "digiadv_training_rules.h"

namespace digiadv {

// Original trial/grade bookkeeping. Motion, visuals and persistence are
// intentionally outside this module: those paths are not yet fully decoded.
struct OriginalTrainingSession {
  OriginalTrainingMode mode = OriginalTrainingMode::Stamina;
  std::uint8_t completed_trials = 0;
  std::uint8_t last_points = 0;
  std::uint8_t grade = 0;
  std::uint32_t accumulated_points = 0;
  bool active = false;
  bool finished = false;
};

constexpr bool training_start(OriginalTrainingSession& session,
                              OriginalTrainingMode mode) {
  if (!training_required_trials(mode)) return false;
  session = {};
  session.mode = mode;
  session.active = true;
  return true;
}

// One call per actual resolved trial, never per mere button press. This
// corresponds to the common completion path at original IROM 0x42002851.
constexpr bool training_record_trial(OriginalTrainingSession& session,
                                     std::uint8_t points) {
  if (!session.active || session.finished || points > 100) return false;
  const auto required = training_required_trials(session.mode);
  if (session.completed_trials >= required) return false;
  session.last_points = points;
  session.accumulated_points += points;
  ++session.completed_trials;
  if (session.completed_trials == required) {
    session.grade = training_grade(static_cast<std::uint8_t>(session.mode),
                                   session.accumulated_points);
    session.active = false;
    session.finished = true;
  }
  return true;
}

constexpr bool training_record_timing(OriginalTrainingSession& session,
                                      std::uint32_t distance_ms) {
  if (session.mode != OriginalTrainingMode::Stamina &&
      session.mode != OriginalTrainingMode::Defense) return false;
  return training_record_trial(session, training_timing_points(distance_ms));
}

constexpr bool training_record_strength(OriginalTrainingSession& session,
                                        std::uint8_t gauge_value) {
  return session.mode == OriginalTrainingMode::Strength &&
      training_record_trial(session, training_strength_points(gauge_value));
}

constexpr bool training_record_strength_release(OriginalTrainingSession& session,
                                                std::uint32_t held_ms) {
  return session.mode == OriginalTrainingMode::Strength &&
      session.active &&
      training_record_strength(
          session, training_strength_gauge(held_ms, session.completed_trials));
}

constexpr bool training_record_resist(OriginalTrainingSession& session,
                                      std::uint8_t catcher_lane,
                                      std::uint8_t projectile_lane) {
  return session.mode == OriginalTrainingMode::Resist &&
      training_record_trial(session,
                            training_resist_points(catcher_lane, projectile_lane));
}

constexpr bool training_record_shooting(OriginalTrainingSession& session,
                                        std::uint8_t distinct_hits,
                                        std::uint8_t shots_fired) {
  return session.mode == OriginalTrainingMode::Shooting &&
      training_record_trial(session,
                            training_shooting_points(distinct_hits, shots_fired));
}

inline bool training_record_agility(OriginalTrainingSession& session,
                                    float max_height,
                                    std::uint32_t max_chain) {
  return session.mode == OriginalTrainingMode::Agility &&
      training_record_trial(session, training_agility_points(max_height, max_chain));
}

} // namespace digiadv
