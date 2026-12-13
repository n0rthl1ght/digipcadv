#pragma once

#include <cstddef>
#include <cstdint>

#include "digiadv_battle_stats.h"
#include "digiadv_battle_command.h"  // generated BattleForm table
#include "digiadv_local.h"

namespace digiadv {

// Turn-based exchange battle, modelled on the reference implementations.
//
// Canon values (present in the reference products):
//   - at most 40 exchanges per battle;
//   - battle entry costs energy rather than DP (owner decision);
//   - source injury rates are 25% after a win and 50% after a loss (our
//     battle-resolution path applies the owner-requested half rate);
//   - damage grows with attack rank from a 3-second charge meter.
//
// Our tuning (the sources do not publish these): how the per-species `power`
// number turns into damage. The published attribute triangle adjusts hit rate
// by five percentage points rather than modifying damage.
//
struct BattleConfig {
  std::uint8_t max_exchanges = 40;     // canon
  std::uint8_t energy_cost = 5;        // owner decision: paid once on battle entry
  std::uint8_t injury_chance_win = 25; // canon
  std::uint8_t injury_chance_loss = 50;// canon
  std::uint8_t base_damage = 2;             // tuning
  std::uint8_t power_divisor = 32;          // tuning
};

// Attack ranks, weakest to strongest, from the charge meter.
enum AttackRank : std::uint8_t {
  kRankWeak = 0,
  kRankStrong = 1,
  kRankDoubleWeak = 2,
  kRankDoubleStrong = 3,
  kRankCritical = 4,
};

struct Battle {
  // The player's trained stats, in the device's display order (LIFE, MEL ATK, MEL DEF,
  // RNG ATK, RNG DEF, SPEED). Zeroed means "nothing trained": the code then falls back
  // to values derived from the form's power, so a battle always works.
  std::uint8_t player_stat[6] = {};
  // The opponent's trained values, when the fight has them (a link battle exchanges
  // them). Zeroed means a CPU opponent: its attack, defence and Speed are derived from
  // its form's power, with the stage-based share of the player's training on top.
  std::uint8_t enemy_stat[6] = {};
  // Set when the pet has used the EV Reset item: the CPU then copies a larger share of
  // what the pet trained (see trained_stat_share).
  bool player_ev_reset = false;
  const BattleForm* player = nullptr;
  const BattleForm* enemy = nullptr;
  std::uint16_t player_hp = 0;
  std::uint16_t enemy_hp = 0;
  // Last resolved exchange, retained so device UIs can animate the two turns
  // separately after the deterministic exchange has updated both HP values.
  std::uint16_t last_player_hp_before = 0;
  std::uint16_t last_enemy_hp_before = 0;
  std::uint16_t last_player_damage = 0;
  std::uint16_t last_enemy_damage = 0;
  // Both misses, kept for the battle screens: the local one reads its own copy from the
  // pet, but a link battle has no LocalState behind it and needs them here.
  bool last_player_missed = false;
  bool last_enemy_missed = false;
  bool last_enemy_action_skipped = false;  // the first hit defeated the enemy
  std::uint16_t exchanges = 0;
  bool finished = false;
  bool player_won = false;
};

struct BattleOutcome {
  bool resolved = false;   // false when it could not run (no DP, missing forms)
  bool player_won = false;
  bool injured = false;
  std::uint16_t exchanges = 0;
  std::uint16_t player_hp_left = 0;
  std::uint16_t enemy_hp_left = 0;
};

void battle_begin(Battle& battle, const BattleForm& player, const BattleForm& enemy);

// LIFE points add two combat HP each on top of the form's base health.
std::uint16_t battle_max_hp(const BattleForm& form, std::uint8_t life);
// Health an opponent of this form fields when the CPU brings it. The pet and the
// opponent differ only in the life seed, and every screen that shows the opponent's
// health has to ask this rather than the base `hp`, or the bar reads over 100%.
std::uint16_t battle_opponent_max_hp(const BattleForm& form);
// Same value once the pet's own training is known. Attack, defence and Speed already
// hand the CPU a share of what the pet trained; health was the one term left out, so a
// retrained pet doubled its HP while the opponent stayed at its seed. Call this after
// `player_stat` is filled.
std::uint16_t battle_opponent_max_hp(const BattleForm& form, const BattleForm& player,
                                     std::uint8_t player_life, bool player_ev_reset);
// Applies the above to a battle that is starting. Call once, after `player_stat` is set
// and before the first exchange -- a fight in progress keeps its stored HP.
void battle_apply_enemy_life(Battle& battle);

// The care/status screen stores HP as 0..100; combat uses species-specific points.
std::uint16_t battle_hp_from_percent(std::uint32_t hp_percent, std::uint16_t max_hp);
std::uint8_t battle_hp_to_percent(std::uint16_t hp, std::uint16_t max_hp);

// Look up generated stats. battle_form_by_name matches the canonical spelling
// ("Metal Greymon", not "MetalGreymon"); returns null when a form has no stats.
const BattleForm* battle_form_by_name(const char* name);
// Deterministic pick of a fightable form (one with power) at the given stage.
// Baby I and Baby II are excluded from battles entirely (owner decision), so a
// stage below Child yields null and the battle is refused.
const BattleForm* battle_form_for_stage(std::uint8_t stage, std::uint32_t seed);
// Stage of the opponent a battle should present, given the player's stage, as a
// weighted roll (owner's table, see the implementation). Babies keep their stage.
std::uint8_t battle_enemy_stage_for(std::uint8_t player_stage, std::uint32_t roll);
// The opponent to fight: stage from battle_enemy_stage_for, form from the rest of
// the seed. Never null once any fightable stage exists in the catalogue.
const BattleForm* battle_opponent_for_stage(std::uint8_t player_stage, std::uint32_t seed);

// Ownership split, generated from the graph by reachability:
//
//   playable    — a chain in our data leads to this species from a line start
//                 (an egg, or a Baby-tier form, since the rosters carry no egg
//                 rows of their own).
//   battle-only — nothing leads here, which is the owner's rule for "species
//                 with no version that begins at an egg". They stay available as
//                 local battle opponents and are never obtainable.
//
// Both answer false for a name that is not a known species.
bool battle_only_species(const char* name);
bool playable_species(const char* name);

// True when a species may appear in a local battle: Child through Super Ultimate.
// Baby I, Baby II and eggs never fight, whichever side they would be on.
bool fighter_species(const char* name);

// Lowest stage that may fight at all (Child).
constexpr std::uint8_t kFirstBattleStage = 3;

// Vaccine beats Virus, Virus beats Data, Data beats Vaccine; Free is neutral.
bool attribute_advantage(std::uint8_t attacker, std::uint8_t defender);

// Published DMC rule: +5 hit-rate percentage points with an advantage, -5 with a
// disadvantage, and 0 for equal/Free matchups.
std::int8_t attribute_hit_rate_modifier(std::uint8_t attacker, std::uint8_t defender);
// hitrate = attacker power * 100 / (attacker power + defender power) + type modifier.
std::uint8_t battle_hit_rate(const BattleForm& attacker, const BattleForm& defender);

// Speed's only job in a fight: it moves the chance to connect. Every point of
// difference between the two forms shifts the hit chance by one percentage point,
// capped, so Speed decides how often a trained pet lands and how often it is missed
// instead of being a number on the status page. The seed values a form gets from its
// power are `power / 8` (see seed_battle_stats), so an untrained pair behaves exactly
// as before: same power, delta zero.
constexpr std::uint8_t kSpeedHitCap = 10;
// Speed needed for one percentage point of hit chance (owner decision: eight points
// are one percent). One budget of 100 EV raises Speed by roughly 20-30, which at this
// rate is 3-4 points of accuracy; a second budget from the EV Reset doubles that to 6-8,
// still inside the cap, so the item stays a retraining tool rather than a shortcut.
constexpr int kSpeedPerHitPoint = 8;

// How much of the pet's trained surplus the CPU opponent copies, as a fraction.
// Without the EV Reset item the CPU only catches up late: nothing at Child, a quarter
// from Adult, a third at Ultimate. Using the item hands out a second training budget,
// so the opponent copies three quarters of it. The staged table the owner first
// suggested (a quarter, a third, a half) was measured too and barely moved the win
// rate -- 100/99/99/99 -- and the knee sits between two thirds and three quarters:
// two thirds still gives 91 % at the top stage, three quarters gives 86 %.
struct TrainedShare {
  int num;
  int den;
};
constexpr TrainedShare trained_stat_share(bool ev_reset_used, unsigned stage) {
  if (ev_reset_used) {
    return {3, 4};
  }
  if (stage >= 6) return {1, 3};
  if (stage >= 4) return {1, 4};
  return {0, 1};
}
std::uint8_t speed_for(const BattleForm& form);
std::uint8_t battle_hit_rate(const BattleForm& attacker, const BattleForm& defender,
                             int attacker_speed, int defender_speed);

std::uint16_t damage_for(const BattleForm& attacker, const BattleForm& defender,
                         std::uint8_t rank, const BattleConfig& config);

// One exchange. Each non-guarding action has a small chance to miss; the flags
// default false so deterministic battle simulations remain available to callers.
bool battle_exchange(Battle& battle, BattleCommand player_command,
                     std::uint8_t player_rank, BattleCommand enemy_command,
                     std::uint8_t enemy_rank, const BattleConfig& config,
                     bool player_missed = false, bool enemy_missed = false,
                     bool player_skipped = false, bool enemy_skipped = false);

bool battle_exchange(Battle& battle, std::uint8_t player_rank,
                     std::uint8_t enemy_rank, const BattleConfig& config);

// Full battle against a CPU opponent. The CPU picks a rank each exchange from
// the state RNG; the player uses `player_rank` throughout, which is what a
// charge-meter press count would produce. Records the result in the state and
// charges the energy cost, or returns resolved=false when the pet cannot afford it.
BattleOutcome run_battle(const BattleForm& player, const BattleForm& enemy,
                         LocalState& state, std::uint8_t player_rank,
                         const BattleConfig& config);

}  // namespace digiadv
