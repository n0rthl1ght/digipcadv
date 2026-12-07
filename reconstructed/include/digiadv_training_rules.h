#pragma once

#include <cstdint>

namespace digiadv {

// Original mode IDs, established by the dispatch at 0x42001330 and its
// instruction strings. This differs from the current placeholder UI enum.
enum class OriginalTrainingMode : std::uint8_t {
  Stamina = 0,
  Strength = 1,
  Defense = 2,
  Shooting = 3,
  Resist = 4,
  Agility = 5,
};

// Recovered from the original application's mode-completion instructions.
constexpr std::uint8_t training_required_trials(std::uint8_t mode) {
  constexpr std::uint8_t kTrials[] = {4, 3, 3, 1, 3, 1};
  return mode < 6 ? kTrials[mode] : 0;
}

constexpr std::uint8_t training_required_trials(OriginalTrainingMode mode) {
  return training_required_trials(static_cast<std::uint8_t>(mode));
}

constexpr std::uint8_t kShootingTargets = 6;
constexpr std::uint8_t kShootingAmmo = 10;
constexpr std::uint32_t kShootingDurationMs = 20000;
// Shooting's six discs move right together on a wrapping 264 px track. Recovered
// from the original frame loop at IROM 0x4201754c..7f: x starts at 41, advances
// by floor(elapsed_ms / 20), and each following target is 44 px behind. The
// rendered reconstruction intentionally runs faster than the original.
constexpr std::uint16_t kShootingTargetTrackPx = 264;
constexpr std::uint8_t kShootingTargetStartX = 41;
constexpr std::uint8_t kShootingTargetStridePx = 44;
// Faster than the previous pass: advance one pixel every 20 ms.
constexpr std::uint8_t kShootingTargetSpeedDenominatorMs = 20;
constexpr std::uint16_t kShootingTargetFallDurationMs = 520;
constexpr std::uint8_t kShootingTargetCenterInsetPx = 9;
// The original fire-input path writes x=120 at IROM 0x42017966.
constexpr std::uint8_t kShootingShotX = 120;

constexpr std::uint16_t training_shooting_target_anchor_x(std::uint32_t elapsed_ms,
                                                           std::uint8_t target) {
  const auto phase = static_cast<std::uint32_t>(kShootingTargetStartX) +
      elapsed_ms / kShootingTargetSpeedDenominatorMs +
      static_cast<std::uint32_t>(target) * kShootingTargetStridePx;
  return static_cast<std::uint16_t>(phase % kShootingTargetTrackPx);
}

constexpr std::int16_t training_shooting_target_center_x(std::uint32_t elapsed_ms,
                                                          std::uint8_t target) {
  return static_cast<std::int16_t>(training_shooting_target_anchor_x(elapsed_ms, target)) -
      kShootingTargetCenterInsetPx;
}

// ROM 0x4201757f..88 accepts a shot coordinate in [anchor-21, anchor-3].
constexpr bool training_shooting_hit_at(std::uint32_t elapsed_ms, std::uint8_t target,
                                        std::uint8_t shot_x) {
  const auto anchor = static_cast<std::int16_t>(
      training_shooting_target_anchor_x(elapsed_ms, target));
  return shot_x >= anchor - 21 && shot_x <= anchor - 3;
}
constexpr std::uint32_t kStrengthStrikeAnimationMs = 900;
constexpr std::uint32_t kStrengthGoodCrackMs = 650;
// Keep every mini-game's per-trial result interstitial on screen for the same
// readable interval, regardless of whether the trial came from Stamina,
// Strength, or one of the other modes.
constexpr std::uint32_t kTrainingResultIntroMs = 2000;
// Defense is played from a physical keyboard: give the block a forgiving human
// reaction window around projectile arrival instead of treating a visibly raised
// shield as a miss after only a few frames.
constexpr std::uint32_t kDefensePerfectWindowMs = 180;
constexpr std::uint32_t kDefenseGoodWindowMs = 650;
constexpr std::uint32_t kDefenseImpactPauseMs = 1000;

constexpr std::uint8_t training_defense_points(std::uint32_t distance_ms) {
  return distance_ms <= kDefensePerfectWindowMs ? 100
      : distance_ms <= kDefenseGoodWindowMs ? 60 : 0;
}

// Scheduled-event field set during each trial's initialization. Mode 2 uses
// a bounded xorshift roll (0..4). Other modes need separate state handling.
constexpr std::uint32_t training_event_ms(OriginalTrainingMode mode,
                                           std::uint8_t trial,
                                           std::uint8_t random_roll = 0) {
  constexpr std::uint32_t stamina[] = {1400, 1400, 1250, 1150};
  // Give the player several visible passes through the charge window. The original
  // reconstruction's 1.25-1.5 s cutoff could expire before a casual player reacted.
  constexpr std::uint32_t strength[] = {6000, 6000, 6000};
  // Tighten the arrival window slightly; keep the original per-trial ramp and
  // the random delay, but make each projectile reach the block line ~10% sooner.
  constexpr std::uint32_t defense[] = {950, 820, 700};
  switch (mode) {
    case OriginalTrainingMode::Stamina: return trial < 4 ? stamina[trial] : 0;
    case OriginalTrainingMode::Strength: return trial < 3 ? strength[trial] : 0;
    case OriginalTrainingMode::Defense:
      return trial < 3 && random_roll < 5
          ? defense[trial] + 400u + 40u * random_roll : 0;
    case OriginalTrainingMode::Resist:
      return trial < 3 && random_roll < 5 ? 900u + 120u * random_roll : 0;
    default: return 0;
  }
}

// Original common key-timing score for mode 0 (Stamina) and 2 (Defense).
// Both games have other, distinct motion and failure rules.
constexpr std::uint8_t training_timing_points(std::uint32_t distance_ms) {
  return distance_ms <= 100 ? 100 : distance_ms <= 240 ? 60 : 0;
}

// Original Strength hold/release gauge at IROM 0x4204c859..0x4204c8ad.
// The completed-trial index raises the speed from 100 to 108 to 116.
// The recovered firmware's multiply/shift sequence divides by 1200 and takes modulo
// 200, then reflects the upper half to form a 0..100 triangular wave.
  // Use a readable presentation wave while keeping enough speed that release
  // timing remains meaningful.
constexpr std::uint8_t training_strength_gauge(std::uint32_t held_ms,
                                               std::uint8_t completed_trials) {
  if (completed_trials >= 3) return 0;
  // Original mull retains only the low 32 bits before division.
  const auto scaled = static_cast<std::uint32_t>(
      (100u + 8u * completed_trials) * held_ms);
  const auto phase = (scaled / 1800u) % 200u;
  return static_cast<std::uint8_t>(phase > 100u ? 200u - phase : phase);
}

// Original Strength release score, evaluated against the gauge center (50).
constexpr std::uint8_t training_strength_points(std::uint8_t gauge_value) {
  const auto distance = gauge_value > 50 ? gauge_value - 50 : 50 - gauge_value;
  return distance <= 6 ? 100 : distance <= 18 ? 60 : 0;
}

// The catch is checked automatically when the incoming projectile arrives.
// Keyboard input only changes the catcher's lane (0..2).
constexpr std::uint8_t training_resist_points(std::uint8_t catcher_lane,
                                               std::uint8_t projectile_lane) {
  return catcher_lane < 3 && projectile_lane < 3 &&
         catcher_lane == projectile_lane ? 100 : 0;
}

// Shooting score is accuracy: distinct targets hit divided by shots actually
// fired. Unused ammo is not a miss; a zero-shot run scores zero.
constexpr std::uint8_t training_shooting_points(std::uint8_t hits,
                                                std::uint8_t shots_fired) {
  if (shots_fired == 0) return 0;
  const auto accuracy = static_cast<std::uint16_t>(hits) * 100u / shots_fired;
  return static_cast<std::uint8_t>(accuracy > 100u ? 100u : accuracy);
}

// Original mode 5 uses the highest reached vertical coordinate and maximum
// landing/chain count. Its ROM float division is reproduced as C++ float.
// A short run can accumulate height points quickly, so require a minimum
// progression chain before Agility is eligible for a GOOD result.
constexpr std::uint32_t kAgilityGoodMinChain = 5;
// The Agility course finishes when world height rises above 489cm, as in its game loop.
constexpr float kAgilityFinishHeightCm = 489.0f;

inline std::uint8_t training_agility_points(float max_height,
                                             std::uint32_t max_chain) {
  const auto height_units = max_height > 10.0f
      ? static_cast<std::uint32_t>(max_height - 10.0f) : 0u;
  const auto chain_bonus = max_chain < 10u ? max_chain : 10u;
  const float raw = (static_cast<float>(height_units) * 100.0f) / 300.0f
      + static_cast<float>(chain_bonus);
  auto points = raw >= 100.0f ? 100 : static_cast<std::uint8_t>(raw);
  if (max_height <= kAgilityFinishHeightCm && points >= 100) points = 99;
  if (max_chain < kAgilityGoodMinChain && points >= 50) points = 49;
  return points;
}

// Divide by the required-trial count, then map the session percentage to the
// result labels: 100% is Perfect, 50..99% is Good, and below 50% is Miss.
// Integer division keeps the aggregate score on the same 0..100 scale.
constexpr std::uint8_t training_grade(std::uint8_t mode,
                                      std::uint32_t accumulated_score) {
  const auto trials = training_required_trials(mode);
  if (!trials) return 0;
  const auto average = accumulated_score / trials;
  return average >= 100 ? 3 : average >= 50 ? 2 : 1;
}

// This is the pre-adjustment value, NOT the final EV award. The original
// settlement has an additional adjustment and a per-dimension cap of 100.
constexpr std::uint8_t training_base_ev(std::uint8_t grade) {
  return grade == 3 ? 5 : grade == 2 ? 3 : 0;
}

constexpr std::uint8_t training_ev_after_cap(std::uint8_t existing_ev,
                                              std::uint8_t adjusted_reward) {
  const auto sum = static_cast<unsigned>(existing_ev) + adjusted_reward;
  return static_cast<std::uint8_t>(sum > 100 ? 100 : sum);
}

} // namespace digiadv
