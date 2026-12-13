#include "digiadv_battle.h"

#include "digiadv_local.h"

namespace digiadv {
namespace {

std::uint16_t clamp_hp(std::uint32_t value, std::uint32_t dealt) {
  return dealt >= value ? 0 : static_cast<std::uint16_t>(value - dealt);
}

}  // namespace

namespace {

bool same_text_local(const char* a, const char* b) {
  if (!a || !b) return false;
  std::size_t i = 0;
  while (a[i] && b[i]) {
    if (a[i] != b[i]) return false;
    ++i;
  }
  return a[i] == b[i];
}

bool fightable(const BattleForm& form) { return form.power > 0; }

bool playable_name_known(const char* name) {
  return name && battle_form_by_name(name) != nullptr;
}

}  // namespace

const BattleForm* battle_form_by_name(const char* name) {
  if (!name) return nullptr;
  for (std::size_t i = 0; i < battle_form_count(); ++i) {
    if (same_text_local(kBattleForms[i].name, name)) return &kBattleForms[i];
  }
  return nullptr;
}

bool battle_only_species(const char* name) {
  if (!name) return false;
  if (!battle_form_by_name(name)) return false;  // not a species we know
  for (std::size_t i = 0; i < battle_only_count(); ++i) {
    if (same_text_local(kBattleOnlyNames[i], name)) return true;
  }
  return false;
}

bool fighter_species(const char* name) {
  if (!name) return false;
  for (std::size_t i = 0; i < fighter_count(); ++i) {
    if (same_text_local(kFighterNames[i], name)) return true;
  }
  return false;
}

bool playable_species(const char* name) {
  if (!playable_name_known(name)) return false;
  return !battle_only_species(name);
}

const BattleForm* battle_form_for_stage(std::uint8_t stage, std::uint32_t seed) {
  // Baby I and Baby II do not fight at all: below Child there is no opponent,
  // which also means a baby pet cannot start a battle.
  if (stage < kFirstBattleStage || stage > 7) return nullptr;
  // Count first so the pick is uniform over the fightable forms of that stage.
  std::size_t count = 0;
  for (std::size_t i = 0; i < battle_form_count(); ++i) {
    if (kBattleForms[i].stage == stage && fightable(kBattleForms[i])) ++count;
  }
  if (!count) return nullptr;
  std::size_t pick = seed % count;
  for (std::size_t i = 0; i < battle_form_count(); ++i) {
    if (kBattleForms[i].stage != stage || !fightable(kBattleForms[i])) continue;
    if (pick == 0) return &kBattleForms[i];
    --pick;
  }
  return nullptr;
}

// Opponent stage weights by the player's stage, in percent. The owner set these:
// a Child mostly meets Children and sometimes an Adult, and the spread widens as
// the line grows, with Super Ultimate a coin flip between Ultimate and itself.
std::uint8_t battle_enemy_stage_for(std::uint8_t player_stage, std::uint32_t roll) {
  struct Weight { std::uint8_t stage; std::uint8_t percent; };
  static const Weight kChild[] = {{3, 75}, {4, 25}};
  static const Weight kAdult[] = {{4, 75}, {5, 15}, {3, 10}};
  static const Weight kPerfect[] = {{5, 75}, {6, 15}, {4, 10}};
  static const Weight kUltimate[] = {{6, 75}, {7, 15}, {5, 10}};
  static const Weight kSuperUltimate[] = {{7, 50}, {6, 50}};
  const Weight* table = nullptr;
  std::size_t count = 0;
  switch (player_stage) {
    case 3: table = kChild; count = sizeof(kChild) / sizeof(kChild[0]); break;
    case 4: table = kAdult; count = sizeof(kAdult) / sizeof(kAdult[0]); break;
    case 5: table = kPerfect; count = sizeof(kPerfect) / sizeof(kPerfect[0]); break;
    case 6: table = kUltimate; count = sizeof(kUltimate) / sizeof(kUltimate[0]); break;
    case 7: table = kSuperUltimate; count = sizeof(kSuperUltimate) / sizeof(kSuperUltimate[0]); break;
    default: return player_stage;   // babies and unknown stages keep the old rule
  }
  const std::uint32_t bucket = roll % 100u;
  std::uint32_t limit = 0;
  for (std::size_t i = 0; i < count; ++i) {
    limit += table[i].percent;
    if (bucket < limit) return table[i].stage;
  }
  return table[0].stage;
}

const BattleForm* battle_opponent_for_stage(std::uint8_t player_stage, std::uint32_t seed) {
  // Babies never fight (owner decision), so there is no opponent to invent for them;
  // the caller refuses the battle on a null. Without this guard the stage fallback
  // below would hand a Baby an Adult opponent and quietly break that rule.
  if (player_stage < kFirstBattleStage || player_stage > 7) return nullptr;
  // The low two digits pick the stage bucket, the rest picks a form inside it.
  std::uint8_t target = battle_enemy_stage_for(player_stage, seed);
  const std::uint32_t inner = seed / 100u;
  const BattleForm* chosen = battle_form_for_stage(target, inner);
  if (chosen != nullptr) return chosen;
  chosen = battle_form_for_stage(player_stage, inner);
  if (chosen != nullptr) return chosen;
  for (std::uint8_t stage = kFirstBattleStage; stage <= 7; ++stage) {
    chosen = battle_form_for_stage(stage, inner);
    if (chosen != nullptr) return chosen;
  }
  return nullptr;
}

std::uint16_t battle_opponent_max_hp(const BattleForm& form) {
  return battle_max_hp(form, static_cast<std::uint8_t>(form.power / 4 + 1));
}

std::uint16_t battle_opponent_max_hp(const BattleForm& form, const BattleForm& player,
                                     std::uint8_t player_life, bool player_ev_reset) {
  // The surplus is measured against the PET's own life seed (power/2+1), not the
  // opponent's (power/4+1). Using the opponent's seed made an untrained pet look
  // trained and quietly lowered base difficulty.
  const std::uint8_t seed_life = static_cast<std::uint8_t>(player.power / 2 + 1);
  const int surplus = player_life > seed_life ? player_life - seed_life : 0;
  const TrainedShare share = trained_stat_share(player_ev_reset, player.stage);
  const int copied = surplus * share.num / share.den;
  const unsigned enemy_life = static_cast<unsigned>(form.power / 4 + 1) +
                              static_cast<unsigned>(copied);
  return battle_max_hp(form, static_cast<std::uint8_t>(enemy_life > 255 ? 255 : enemy_life));
}

void battle_apply_enemy_life(Battle& battle) {
  if (battle.player == nullptr || battle.enemy == nullptr) return;
  battle.enemy_hp = battle_opponent_max_hp(*battle.enemy, *battle.player, battle.player_stat[0],
                                           battle.player_ev_reset);
}

void battle_begin(Battle& battle, const BattleForm& player, const BattleForm& enemy) {
  battle.player = &player;
  battle.enemy = &enemy;
  battle.player_hp = player.hp;
  // Same shape as the player's bar, at half the life seed: the pet keeps an edge from
  // having trained its Life, the opponent is not a paper wall.
  battle.enemy_hp = battle_opponent_max_hp(enemy);
  battle.exchanges = 0;
  battle.finished = false;
  battle.player_won = false;
}

std::uint16_t battle_max_hp(const BattleForm& form, std::uint8_t life) {
  // One point of Life is one point of health, and never less than the form's own base:
  // the published `hp` is the floor, training only adds to it. Both sides use this, so
  // neither enters a fight with several times the other's health.
  const std::uint16_t total =
      static_cast<std::uint16_t>(form.hp + static_cast<std::uint16_t>(life));
  return total < form.hp ? form.hp : total;
}

std::uint16_t battle_hp_from_percent(std::uint32_t hp_percent, std::uint16_t max_hp) {
  if (hp_percent == 0 || max_hp == 0) return 0;
  if (hp_percent >= 100) return max_hp;
  std::uint32_t points = (hp_percent * max_hp + 50u) / 100u;
  if (points == 0) points = 1;
  return static_cast<std::uint16_t>(points > max_hp ? max_hp : points);
}

std::uint8_t battle_hp_to_percent(std::uint16_t hp, std::uint16_t max_hp) {
  if (hp == 0 || max_hp == 0) return 0;
  const std::uint32_t percent = (static_cast<std::uint32_t>(hp) * 100u + max_hp / 2u) / max_hp;
  return static_cast<std::uint8_t>(percent > 100 ? 100 : percent);
}

bool attribute_advantage(std::uint8_t attacker, std::uint8_t defender) {
  // Vaccine > Virus > Data > Vaccine. Free (3) never wins or loses the triangle.
  if (attacker > 2 || defender > 2) return false;
  return (attacker + 1) % 3 == defender;
}

std::int8_t attribute_hit_rate_modifier(std::uint8_t attacker, std::uint8_t defender) {
  if (attacker > 2 || defender > 2) return 0;
  if (attribute_advantage(attacker, defender)) return 5;
  if (attribute_advantage(defender, attacker)) return -5;
  return 0;
}

std::uint8_t speed_for(const BattleForm& form) {
  // Exactly what seed_battle_stats() writes for an untrained form, including its floor:
  // a value of zero becomes one, so a low-power Baby does not start below its own seed.
  const std::uint16_t value = static_cast<std::uint16_t>(form.power / 8);
  return static_cast<std::uint8_t>(value == 0 ? 1 : (value > 255 ? 255 : value));
}

std::uint8_t battle_hit_rate(const BattleForm& attacker, const BattleForm& defender) {
  return battle_hit_rate(attacker, defender, 0, 0);
}

std::uint8_t battle_hit_rate(const BattleForm& attacker, const BattleForm& defender,
                             int attacker_speed, int defender_speed) {
  const std::uint32_t total = static_cast<std::uint32_t>(attacker.power) + defender.power;
  if (total == 0) return 0;
  std::int32_t rate = static_cast<std::int32_t>(
      static_cast<std::uint32_t>(attacker.power) * 100u / total);
  rate += attribute_hit_rate_modifier(attacker.attribute, defender.attribute);
  // Speed: two points of difference are one percentage point of accuracy, capped so a
  // fully trained pet cannot become unhittable and a slow one cannot be blinded. The
  // divisor is a measured choice: at one point per point a +15 training lift swung the
  // win rate from 85% to 94% at every stage, which is more than training should buy.
  std::int32_t speed_term = (attacker_speed - defender_speed) / kSpeedPerHitPoint;
  if (speed_term > kSpeedHitCap) speed_term = kSpeedHitCap;
  if (speed_term < -static_cast<std::int32_t>(kSpeedHitCap))
    speed_term = -static_cast<std::int32_t>(kSpeedHitCap);
  rate += speed_term;
  if (rate < 0) rate = 0;
  if (rate > 100) rate = 100;
  return static_cast<std::uint8_t>(rate);
}

std::uint16_t damage_for(const BattleForm& attacker, const BattleForm& defender,
                         std::uint8_t rank, const BattleConfig& config) {
  const std::uint32_t power_term = config.power_divisor ? attacker.power / config.power_divisor : 0;
  std::int32_t damage = static_cast<std::int32_t>(config.base_damage) +
                        static_cast<std::int32_t>(power_term) + rank;
  // A hit always lands for at least one point: a disadvantaged form with low
  // power would otherwise deal nothing and stall to the exchange cap.
  if (damage < 1) damage = 1;
  return static_cast<std::uint16_t>(damage);
}

bool battle_exchange(Battle& battle, BattleCommand player_command, std::uint8_t player_rank,
                     BattleCommand enemy_command, std::uint8_t enemy_rank,
                     const BattleConfig& config, bool player_missed, bool enemy_missed,
                     bool player_skipped, bool enemy_skipped) {
  if (battle.finished || !battle.player || !battle.enemy) return true;
  battle.last_enemy_action_skipped = false;

  // Damage per command. Melee keeps the charge rank; the ranged skill ignores it and
  // takes a fixed bonus instead. These coefficients are our reconstruction — the
  // original computes online damage on the server (「本机不计算线上伤害和胜负」), so
  // there is no local formula in the binary to copy.
  constexpr int kSkillBonus = 3;

  // The trained stats are the base of every hit, which is the point of training them:
  //   damage = 3 + attack/6 + rank(or skill bonus) − defence/8
  // A guard **doubles the defender's defence term** instead of halving the incoming
  // number, so blocking scales with what the pet actually trained — a raw halving made
  // guarding useless because a guard turn deals nothing.
  //
  // The opponent has no stat array, so its values come from its form's power using the
  // same ratios a fresh pet is seeded with.
  // A link battle hands over the opponent's real values; a CPU fight leaves them zero
  // and falls back to the form's power below.
  const bool enemy_has_stats = battle.enemy_stat[1] || battle.enemy_stat[2] ||
                               battle.enemy_stat[3] || battle.enemy_stat[4];
  const int player_melee_atk = battle.player_stat[1] ? battle.player_stat[1] : battle.player->power / 4;
  const int player_melee_def = battle.player_stat[2] ? battle.player_stat[2] : battle.player->power / 5;
  const int player_ranged_atk = battle.player_stat[3] ? battle.player_stat[3] : battle.player->power / 5;
  const int player_ranged_def = battle.player_stat[4] ? battle.player_stat[4] : battle.player->power / 6;
  // The opponent's stats come from its power, a small stage adjustment, and a third of
  // whatever the player has trained above the seed for that power.
  // The CPU has no persisted training stat array, so give it a small stage
  // adjustment rather than the old stage*3 bonus. The larger term made the
  // opponent's attack and defence outscale a fresh player's displayed stats
  // (e.g. Agumon 7/6 vs CPU 16/15) and made DP farming needlessly punishing.
  // Sweep (500 seeds × 3 tactics, base and +30 trained stats): at Child,
  // stage*1 gave 95–98% base wins versus 88–92% at stage*3; at Adult it gave
  // 98–100% across tactics. +30 trained stats won 500/500 in both stages.
  // Progression is already a strong advantage, so CPU needs little catch-up.
  const int stage_term = static_cast<int>(battle.enemy->stage);
  // What the pet trained above the seed of its own form reaches the opponent through a
  // stage-based share. Early on the pet is ahead (a third), from Adult it is half, and at
  // Ultimate the opponent takes two thirds — so growing up raises the bar instead of
  // handing out free wins. This is tuning on our side; the published sources carry no
  // opponent stats at all.
  // Child gives the opponent nothing of what it trained: growing up should feel like a
  // real advantage there. From Adult the opponent takes a third, from Ultimate half — a
  // bar that rises with the stage instead of handing out free wins.
  const TrainedShare share = trained_stat_share(battle.player_ev_reset, battle.player->stage);
  const int share_num = share.num;
  const int share_den = share.den;
  const int atk_surplus = player_melee_atk > static_cast<int>(battle.player->power) / 4
                              ? player_melee_atk - static_cast<int>(battle.player->power) / 4
                              : 0;
  const int def_surplus = player_melee_def > static_cast<int>(battle.player->power) / 5
                              ? player_melee_def - static_cast<int>(battle.player->power) / 5
                              : 0;
  const int trained_atk = atk_surplus * share_num / share_den;
  const int trained_def = def_surplus * share_num / share_den;
  // Ranged mirrors the same share, so a pet cannot dodge the bar by training only one half.
  const int ranged_atk_surplus = player_ranged_atk > static_cast<int>(battle.player->power) / 5
                                     ? player_ranged_atk - static_cast<int>(battle.player->power) / 5
                                     : 0;
  const int ranged_def_surplus = player_ranged_def > static_cast<int>(battle.player->power) / 6
                                     ? player_ranged_def - static_cast<int>(battle.player->power) / 6
                                     : 0;
  const int trained_ranged_atk = ranged_atk_surplus * share_num / share_den;
  const int trained_ranged_def = ranged_def_surplus * share_num / share_den;
  // With a real stat array the opponent fights on its own training — no stage bonus and
  // no share of the player's, because it earned those numbers itself.
  const int enemy_melee_atk = enemy_has_stats
      ? (battle.enemy_stat[1] ? battle.enemy_stat[1] : battle.enemy->power / 4)
      : battle.enemy->power / 4 + stage_term + trained_atk;
  const int enemy_melee_def = enemy_has_stats
      ? (battle.enemy_stat[2] ? battle.enemy_stat[2] : battle.enemy->power / 5)
      : battle.enemy->power / 5 + stage_term + trained_def;
  const int enemy_ranged_atk = enemy_has_stats
      ? (battle.enemy_stat[3] ? battle.enemy_stat[3] : battle.enemy->power / 5)
      : battle.enemy->power / 5 + stage_term + trained_ranged_atk;
  const int enemy_ranged_def = enemy_has_stats
      ? (battle.enemy_stat[4] ? battle.enemy_stat[4] : battle.enemy->power / 6)
      : battle.enemy->power / 6 + stage_term + trained_ranged_def;

  const bool player_guards = player_command == BattleCommand::Defend;
  const bool enemy_guards = enemy_command == BattleCommand::Defend;

  auto strike = [&](bool player_attacks, BattleCommand command, std::uint8_t rank,
                    bool defender_guards) -> std::uint16_t {
    if (command == BattleCommand::Defend) return 0;
    const bool ranged = command == BattleCommand::Skill;
    const int atk = player_attacks ? (ranged ? player_ranged_atk : player_melee_atk)
                                   : (ranged ? enemy_ranged_atk : enemy_melee_atk);
    int def = player_attacks ? (ranged ? enemy_ranged_def : enemy_melee_def)
                             : (ranged ? player_ranged_def : player_melee_def);
    if (defender_guards) def *= 2;
    // Coefficients sized against the HP scale (forms carry 25-40 HP) so a fight lasts
    // several exchanges: a trained attack adds a few points, a trained defence shaves a
    // few, and neither can flatten the other.
    std::int32_t damage = 3 + atk / 5 - def / 9 + (ranged ? kSkillBonus : rank);
    if (damage < 1) damage = 1;
    return static_cast<std::uint16_t>(damage);
  };

  std::uint16_t player_dealt = (player_missed || player_skipped)
      ? 0 : strike(true, player_command, player_rank, enemy_guards);
  // A guard is expressed once, by doubling the defender's defence term inside
  // `strike` -- for both sides. A leftover `player_dealt / 2` here used to stack a
  // second reduction on top, but only when the *enemy* guarded, so the CPU's block
  // was strictly stronger than the player's with identical stats.

  battle.last_enemy_hp_before = battle.enemy_hp;
  battle.last_player_hp_before = battle.player_hp;
  battle.enemy_hp = clamp_hp(battle.enemy_hp, player_dealt);
  // Resolve the visible player/host strike first. A defeated opponent gets no
  // second turn (attack, skill, or defense animation) in this exchange.
  battle.last_enemy_action_skipped = battle.last_enemy_hp_before > 0 && battle.enemy_hp == 0;
  const std::uint16_t enemy_dealt = (battle.enemy_hp == 0 || enemy_missed || enemy_skipped ||
                                     enemy_command == BattleCommand::Defend)
      ? 0 : strike(false, enemy_command, enemy_rank, player_guards);
  battle.player_hp = clamp_hp(battle.player_hp, enemy_dealt);
  battle.last_player_missed = player_missed;
  battle.last_enemy_missed = enemy_missed;
  battle.last_player_damage = static_cast<std::uint16_t>(
      battle.last_enemy_hp_before - battle.enemy_hp);
  battle.last_enemy_damage = static_cast<std::uint16_t>(
      battle.last_player_hp_before - battle.player_hp);
  ++battle.exchanges;

  if (battle.enemy_hp == 0 || battle.player_hp == 0) {
    battle.finished = true;
    // More remaining HP wins; on an exact tie the player is not credited.
    battle.player_won = battle.player_hp > battle.enemy_hp;
    return true;
  }
  if (battle.exchanges >= config.max_exchanges) {
    battle.finished = true;
    battle.player_won = battle.player_hp > battle.enemy_hp;
    return true;
  }
  return false;
}

// Kept for callers that only know the charge rank: melee against melee.
bool battle_exchange(Battle& battle, std::uint8_t player_rank, std::uint8_t enemy_rank,
                     const BattleConfig& config) {
  return battle_exchange(battle, BattleCommand::Melee, player_rank, BattleCommand::Melee,
                         enemy_rank, config);
}

BattleOutcome run_battle(const BattleForm& player, const BattleForm& enemy,
                         LocalState& state, std::uint8_t player_rank,
                         const BattleConfig& config) {
  BattleOutcome outcome;
  if (state.energy < config.energy_cost) return outcome;  // cannot afford a battle
  state.battle_started_below_half_hp = state.hp < 50;

  state.energy -= config.energy_cost;

  Battle battle;
  battle_begin(battle, player, enemy);
  battle.player_ev_reset = state.ev_reset_item_used;
  for (std::size_t i = 0; i < 6; ++i) battle.player_stat[i] = state.battle_stat[i];
  battle_apply_enemy_life(battle);
  while (!battle.finished) {
    // The CPU draws its charge from the same RNG as everything else, so battles
    // stay reproducible in tests.
    const std::uint8_t enemy_rank = static_cast<std::uint8_t>(next_random(state) % 5u);
    // Hit rates are rolled here exactly as the device path rolls them. Without this the
    // simulation always connected, so the attribute triangle -- which only adjusts hit
    // rate -- could not influence a result at all, and every balance sweep run through
    // this function measured a game nobody plays.
    // The same speed terms the device path uses, so a sweep measures the game that is
    // actually played: the pet's trained Speed against the form's seed value.
    const int player_speed = state.battle_stat[5] ? state.battle_stat[5] : speed_for(player);
    const int seed_speed = speed_for(player);
    const int trained_speed = player_speed > seed_speed ? player_speed - seed_speed : 0;
    const TrainedShare share = trained_stat_share(state.ev_reset_item_used, player.stage);
    int enemy_speed = speed_for(enemy);
    enemy_speed += trained_speed * share.num / share.den;
    const bool player_missed =
        next_random(state) % 100u >= battle_hit_rate(player, enemy, player_speed, enemy_speed);
    const bool enemy_missed =
        next_random(state) % 100u >= battle_hit_rate(enemy, player, enemy_speed, player_speed);
    battle_exchange(battle, BattleCommand::Melee, player_rank, BattleCommand::Melee,
                    enemy_rank, config, player_missed, enemy_missed, false, false);
  }

  outcome.resolved = true;
  outcome.player_won = battle.player_won;
  outcome.exchanges = battle.exchanges;
  outcome.player_hp_left = battle.player_hp;
  outcome.enemy_hp_left = battle.enemy_hp;

  // Canon keeps the win ratio for life and resets the per-stage battle count;
  // record_battle owns both plus the last-15 window.
  record_battle(state, outcome.player_won);

  const std::uint8_t injury_pct = outcome.player_won ? config.injury_chance_win
                                                     : config.injury_chance_loss;
  // Shared with the device battle session and the link fight: the owner's half-rate
  // odds, the injury clock reset and the per-form injury count all live in one place.
  outcome.injured = apply_battle_injury(state, injury_pct);

  return outcome;
}

}  // namespace digiadv
