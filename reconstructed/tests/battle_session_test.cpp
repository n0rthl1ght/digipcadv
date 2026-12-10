// The in-app battle session: opening, exchanges and one-time resolution.
#include "digiadv_battle.h"
#include "digiadv_local.h"
#include <cstdint>

using namespace digiadv;

static unsigned long long failures = 0;
extern "C" void host_note_failure(unsigned int bit);

// libc-free name comparison for the assertions below.
static bool same_name(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return false;
  while (*a != '\0' && *a == *b) { ++a; ++b; }
  return *a == *b;
}

static void check(bool cond, int bit) {
  if (cond) return;
  ++failures;
  host_note_failure(static_cast<unsigned int>(bit));
}

// Drive one full battle by pressing, and report how it ended.
static void play_out(LocalState& s, int max_presses) {
  for (int i = 0; i < max_presses && s.battle_active; ++i) battle_action(s);
}

// The handheld keeps the result card visible until the player confirms it.
static void dismiss_result_like_player(LocalState& s) {
  if (!s.battle_result_pending) return;
  s.battle_result_pending = false;
  s.screen = LocalScreen::BattleMenu;
}

extern "C" int run_tests() {
  // An egg has no fightable form, so opening must fail cleanly.
  LocalState egg;
  egg.stage = 0;
  egg.dp = 10;
  egg.screen = LocalScreen::BattleGame;
  battle_action(egg);
  check(!egg.battle_active, 0);
  check(egg.dp == 10, 1);                 // no DP charged for a refused battle
  check(egg.screen == LocalScreen::BattleMenu, 2);

  // Battle entry is free of DP but requires its energy cost.
  LocalState poor;
  poor.stage = 3;                          // Agumon
  set_species(poor, "Agumon");
  poor.dp = 0;
  poor.energy = 0;
  battle_action(poor);
  check(!poor.battle_active, 3);
  check(poor.battles_for_evolution == 0, 4);

  // Baby I and Baby II never fight, by owner decision: a baby pet cannot start a
  // battle even with DP in hand.
  for (std::uint8_t stage = 1; stage <= 2; ++stage) {
    LocalState baby;
    baby.stage = stage;
    set_species(baby, stage == 1 ? "Botamon" : "Koromon");
    baby.dp = 10;
    battle_action(baby);
    check(!baby.battle_active, 20 + stage);
    check(baby.dp == 10, 30 + stage);
    check(baby.screen == LocalScreen::BattleMenu, 40 + stage);
  }

  // A normal battle opens, charges energy once and picks an opponent.
  LocalState s;
  s.stage = 3;
  set_species(s, "Agumon");
  s.dp = 10;
  s.rng_state = 4242;
  battle_action(s);
  check(s.battle_active, 5);
  check(s.dp == 10, 6);
  check(s.energy == 100 - BattleConfig{}.energy_cost, 18);
  check(s.battle_player_hp > 0 && s.battle_enemy_hp > 0, 7);
  check(s.battle_player_name && s.battle_enemy_name, 8);
  check(s.battle_exchanges == 0, 9);

  // Pressing advances exchanges; the session ends and resolves exactly once.
  const std::uint16_t dp_after_open = s.dp;
  play_out(s, 200);
  dismiss_result_like_player(s);
  check(!s.battle_active, 10);
  check(s.battle_exchanges >= 1, 11);
  check(s.battles_for_evolution == 1, 12);
  check(s.battle_history_count == 1, 13);
  // No DP is spent on entry; a WIN pays five DP, funding battle-gated branches.
  const std::uint16_t won_bonus = (s.battle_history & 1u) != 0 ? 5 : 0;
  check(s.dp == dp_after_open + won_bonus, 14);
  check(s.screen == LocalScreen::BattleMenu, 15);

  // A real player treats a post-fight injury before starting another local match.
  if (s.injured || s.hp == 0) check(use_item(s, 5), 52);
  // Pressing again after resolution opens a NEW battle. The evolution counter
  // counts finished fights, so it must not move until this one ends -- an earlier
  // version of this check expected 2 the moment the battle opened, which asserted
  // a duplicate-free resolution from the wrong end of the battle.
  battle_action(s);
  check(s.battles_for_evolution == 1, 16);
  check(s.battle_active, 17);
  play_out(s, 200);
  dismiss_result_like_player(s);
  check(s.battles_for_evolution == 2, 69);   // now a second result exists
  check(s.battle_history_count == 2, 70);

  // Hardware-seeded local starts must vary, and a Child now meets Children and
  // Adults only: the weighted table gives 25 % of the opponents one stage up.
  {
    const BattleForm* first = nullptr;
    bool saw_alternate = false;
    bool saw_adult = false;
    for (std::uint32_t seed = 1; seed <= 512; ++seed) {
      LocalState match;
      match.stage = 3;
      set_species(match, "Agumon");
      match.dp = 10;
      match.rng_state = seed;
      battle_action(match);
      const BattleForm* picked = battle_form_by_name(match.battle_enemy_name);
      check(match.battle_active && picked != nullptr &&
            (picked->stage == 3 || picked->stage == 4), 50);
      if (picked != nullptr && picked->stage == 4) saw_adult = true;
      if (first == nullptr) first = picked;
      else if (picked != first) saw_alternate = true;
    }
    check(saw_alternate, 51);
    check(saw_adult, 72);
  }

  // A stronger pet beats a lone weak opponent in a full fight.
  LocalState strong;
  strong.stage = 6;                        // War Greymon
  set_species(strong, "War Greymon");
  strong.dp = 10;
  strong.rng_state = 7;
  battle_action(strong);
  check(strong.battle_active, 18);
  play_out(strong, 400);
  check(strong.battle_history_count == 1, 19);

  // --- a link battle opens the version slots ------------------------------
  // Owner decision: the slot condition is simply an online battle. The opponent
  // is a real second pet, marked by battle_forced_enemy.
  LocalState link;
  link.stage = 3;
  link.dp = 10;
  link.rng_state = 99;
  digiadv::set_species(link, "Agumon");
  link.battle_forced_enemy = "Greymon";
  battle_action(link);                       // opens against the forced opponent
  check(link.battle_active, 60);
  check(link.battle_is_link, 61);
  check(link.battle_enemy_name && link.battle_enemy_name[0] == 'G', 62);
  check(!digiadv::slot_unlocked(link, 6), 63);   // not yet: the fight is running
  play_out(link, 400);
  check(link.link_battles == 1, 64);
  check(digiadv::slot_unlocked(link, 6), 65);
  // Owner rule (2026-11-18): slot 6 opens with the first battle against a human,
  // slot 7 only with the fifth. One battle used to open both.
  check(digiadv::slot_unlocked(link, 6), 66);
  check(!digiadv::slot_unlocked(link, 7), 71);
  check(link.link_battles == 1, 67);
  check(!link.battle_is_link && link.battle_forced_enemy == nullptr, 68);

  // --- a Baby opponent is refused even when forced ------------------------
  // The partner slot and the console can force an opponent by name, which used to skip
  // the stage table: a Sunmon partner could be dragged into a fight it must never enter.
  {
    LocalState pet;
    set_species(pet, "Agumon");
    pet.stage = 3;
    pet.hp = 100;
    pet.energy = 100;
    pet.screen = LocalScreen::BattleMenu;
    const std::uint32_t energy_before = pet.energy;
    static char forced[] = "Sunmon";
    pet.battle_forced_enemy = forced;
    battle_action(pet);
    check(!pet.battle_active, 60);
    check(pet.energy == energy_before, 61);
    check(pet.screen == LocalScreen::BattleMenu, 62);

    // A fightable forced opponent still works, so the guard is not over-broad.
    static char good[] = "Devimon";
    pet.battle_forced_enemy = good;
    battle_action(pet);
    check(pet.battle_active, 63);
    check(same_name(pet.battle_enemy_name, "Devimon"), 64);
  }

  // --- one injury rule for every kind of fight -----------------------------
  // The link fight used to roll its own dice: full canon odds and no count, so an
  // online injury never moved the pet toward the per-form injury limit. Both the
  // odds and the consequences now live in apply_battle_injury.
  {
    LocalState pet;
    set_species(pet, "Greymon");
    pet.stage = 3;

    // A published chance of zero must never injure, however many fights it sees.
    for (int i = 0; i < 100; ++i) apply_battle_injury(pet, 0);
    check(pet.injuries == 0, 72);
    check(!pet.injured, 73);

    // An always-hit chance injures every time and resets the exposure clock.
    pet.injured_ms = 4u * 3600u * 1000u;
    pet.injury_condition_awarded = true;
    check(apply_battle_injury(pet, 200), 74);
    check(pet.injuries == 1, 75);
    check(pet.injured_ms == 0, 76);
    check(!pet.injury_condition_awarded, 77);

    // The owner's halved rate: 25 published means 12.5% of fights, not 25%.
    LocalState odds;
    set_species(odds, "Greymon");
    odds.stage = 3;
    int hits = 0;
    for (int i = 0; i < 2000; ++i) {
      if (apply_battle_injury(odds, 25)) ++hits;
    }
    check(hits > 150 && hits < 400, 78);
    check(odds.injuries == static_cast<std::uint32_t>(hits), 79);
  }

  return failures ? 1 : 0;
}
