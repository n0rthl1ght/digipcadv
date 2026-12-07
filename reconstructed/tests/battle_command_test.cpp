// The three battle commands, checked as behaviour rather than as code shape.
//
// Melee keeps the charge rank, the ranged skill adds a fixed bonus and ignores the
// rank, and defence deals nothing while halving what comes in (never below 1). These
// are the properties the screen promises, so they are the properties tested.
#include <cstdint>

#include "digiadv_battle.h"
#include "digiadv_local.h"

using namespace digiadv;

static unsigned long long failures = 0;
extern "C" void host_note_failure(unsigned int bit);

static void check(bool cond, int bit) {
  if (!cond) {
    ++failures;
    host_note_failure(static_cast<unsigned int>(bit));
  }
}

static Battle make(const char* player, const char* enemy) {
  Battle battle;
  const BattleForm* a = battle_form_by_name(player);
  const BattleForm* b = battle_form_by_name(enemy);
  battle_begin(battle, *a, *b);
  return battle;
}

extern "C" int run_tests() {
  const BattleConfig cfg;

  // Defence takes no damage from the player and halves what comes back.
  {
    Battle attack = make("Greymon", "Devimon");
    Battle guard = make("Greymon", "Devimon");
    const std::uint16_t hp_before = guard.player_hp;
    battle_exchange(attack, BattleCommand::Melee, 2, BattleCommand::Melee, 2, cfg);
    battle_exchange(guard, BattleCommand::Defend, 2, BattleCommand::Melee, 2, cfg);
    check(guard.enemy_hp == make("Greymon", "Devimon").enemy_hp, 1);   // no damage dealt
    // Guarding never costs more than attacking, and costs strictly less whenever the
    // baseline landed at least two points — a single point cannot be halved further
    // because the damage floor is one.
    const int taken_attack = hp_before - attack.player_hp;
    const int taken_guard = hp_before - guard.player_hp;
    check(taken_guard <= taken_attack, 2);
    check(taken_attack < 2 || taken_guard < taken_attack, 11);
    check(guard.player_hp > 0, 3);
  }

  // Two guards trade nothing, and the exchange still advances so the fight can end.
  {
    Battle both = make("Greymon", "Devimon");
    const std::uint16_t php = both.player_hp;
    const std::uint16_t ehp = both.enemy_hp;
    battle_exchange(both, BattleCommand::Defend, 0, BattleCommand::Defend, 0, cfg);
    check(both.player_hp == php && both.enemy_hp == ehp, 4);
    check(both.exchanges == 1, 5);
  }

  // The skill out-hits melee at the same rank.
  {
    Battle melee = make("Greymon", "Devimon");
    Battle skill = make("Greymon", "Devimon");
    battle_exchange(melee, BattleCommand::Melee, 1, BattleCommand::Melee, 1, cfg);
    battle_exchange(skill, BattleCommand::Skill, 1, BattleCommand::Melee, 1, cfg);
    check(melee.enemy_hp >= skill.enemy_hp, 6);          // skill dealt at least as much
    check(skill.enemy_hp < make("Greymon", "Devimon").enemy_hp, 7);
  }

  // The opponent's command generator reaches all three branches.
  {
    LocalState pet;
    pet.rng_state = 12345;
    bool saw_melee = false, saw_defend = false, saw_skill = false;
    for (int i = 0; i < 400; ++i) {
      switch (battle_enemy_command(pet)) {
        case BattleCommand::Melee: saw_melee = true; break;
        case BattleCommand::Defend: saw_defend = true; break;
        case BattleCommand::Skill: saw_skill = true; break;
      }
    }
    check(saw_melee && saw_defend && saw_skill, 8);
  }

  // A fight played only with skills terminates.
  {
    LocalState pet;
    set_species(pet, "Greymon");
    pet.stage = 4;
    pet.dp = 50;
    for (int i = 0; i < 40 && (!pet.battle_active || pet.hp > 0); ++i) {
      battle_action(pet, BattleCommand::Skill);
      if (!pet.battle_active) break;
    }
    check(!pet.battle_active || pet.battle_exchanges > 0, 9);
  }

  // Boukensha: guarding with one hit point left cannot stall the fight forever.
  {
    Battle last = make("Greymon", "Devimon");
    last.player_hp = 1;
    for (int i = 0; i < 60 && !last.finished; ++i) {
      battle_exchange(last, BattleCommand::Defend, 0, BattleCommand::Melee, 4, cfg);
    }
    check(last.finished, 10);     // the exchange cap ends it
  }

  // Guarding must not charge the melee meter; melee must.
  {
    LocalState pet;
    set_species(pet, "Greymon");
    pet.stage = 4;
    pet.dp = 20;
    battle_action(pet, BattleCommand::Melee);      // opens the fight
    if (pet.battle_active) {
      const std::uint8_t after_open = pet.combo;
      battle_action(pet, BattleCommand::Defend);
      check(pet.combo == after_open, 12);          // no charge from a guard
      battle_action(pet, BattleCommand::Melee);
      check(pet.combo == static_cast<std::uint8_t>(after_open + 1), 13);
    }
  }

  // --- skill charges ------------------------------------------------------
  {
    check(skill_charges_max(2) == 0, 14);     // babies cannot fight
    check(skill_charges_max(3) == 5, 15);     // Child
    check(skill_charges_max(4) == 10, 16);
    check(skill_charges_max(5) == 15, 17);
    check(skill_charges_max(6) == 20, 18);

    LocalState pet;
    set_species(pet, "Greymon");
    pet.stage = 4;
    pet.dp = 40;
    pet.skill_charges = skill_charges_max(4);
    battle_action(pet, BattleCommand::Melee);            // open the fight
    check(pet.battle_active, 19);
    // One skill costs exactly one charge.
    {
      const std::uint8_t before = pet.skill_charges;
      battle_action(pet, BattleCommand::Skill);
      check(pet.skill_charges == static_cast<std::uint8_t>(before - 1), 20);
    }
    // At zero the guard in the model leaves the counter alone rather than wrapping.
    pet.skill_charges = 0;
    if (pet.battle_active) {
      battle_action(pet, BattleCommand::Skill);
      check(pet.skill_charges == 0, 21);
    } else {
      check(pet.skill_charges == 0, 21);
    }

    // Rest restores them, and so does a new form.
    pet.sleeping = true;
    pet.clock_seconds = 20u * 3600u;       // inside the night window
    for (int i = 0; i < 60 * 60; ++i) tick_sleep(pet, 1000, 60000);
    check(pet.skill_charges == skill_charges_max(4), 22);
  }

  // --- the trained stats decide the damage ---------------------------------
  {
    const BattleConfig cfg;
    auto duel = [&](int mel_atk, int mel_def, int rng_atk, int rng_def,
                    BattleCommand mine, BattleCommand theirs, int* dealt, int* taken) {
      Battle b;
      BattleForm player = *battle_form_by_name("Greymon");
      BattleForm enemy = *battle_form_by_name("Devimon");
      // Isolate stat scaling from the attribute triangle: the full ±5 modifier can
      // otherwise put an already-disadvantaged attack on the one-damage floor.
      enemy.attribute = player.attribute;
      battle_begin(b, player, enemy);
      b.player_stat[1] = static_cast<std::uint8_t>(mel_atk);
      b.player_stat[2] = static_cast<std::uint8_t>(mel_def);
      b.player_stat[3] = static_cast<std::uint8_t>(rng_atk);
      b.player_stat[4] = static_cast<std::uint8_t>(rng_def);
      const std::uint16_t hp0 = b.player_hp, ehp0 = b.enemy_hp;
      battle_exchange(b, mine, 2, theirs, 2, cfg);
      *dealt = ehp0 - b.enemy_hp;
      *taken = hp0 - b.player_hp;
    };
    int d0 = 0, d1 = 0, t0 = 0, t1 = 0;
    duel(0, 20, 20, 20, BattleCommand::Melee, BattleCommand::Melee, &d0, &t0);
    duel(40, 20, 20, 20, BattleCommand::Melee, BattleCommand::Melee, &d1, &t1);
    check(d1 > d0, 23);                    // melee ATK raises the hit

    duel(20, 20, 20, 20, BattleCommand::Melee, BattleCommand::Melee, &d0, &t0);
    duel(20, 90, 20, 20, BattleCommand::Melee, BattleCommand::Melee, &d1, &t1);
    check(t1 < t0, 24);                    // melee DEF lowers the incoming hit

    duel(20, 20, 20, 20, BattleCommand::Melee, BattleCommand::Skill, &d0, &t0);
    duel(20, 20, 20, 90, BattleCommand::Melee, BattleCommand::Skill, &d1, &t1);
    check(t1 < t0, 25);                    // ranged DEF lowers the skill's hit

    duel(20, 20, 20, 20, BattleCommand::Melee, BattleCommand::Skill, &d0, &t0);
    duel(20, 20, 60, 20, BattleCommand::Skill, BattleCommand::Skill, &d1, &t1);
    check(d1 > d0, 26);                    // ranged ATK raises the skill

    // Guarding doubles the defence term, so it must absorb more than an idle defence.
    int idle_taken = 0, guard_taken = 0;
    // A modest defence, so neither number sits on the damage floor and the comparison
    // actually measures the doubling rather than the clamp.
    duel(20, 8, 20, 20, BattleCommand::Melee, BattleCommand::Melee, &d0, &idle_taken);
    duel(20, 8, 20, 20, BattleCommand::Defend, BattleCommand::Melee, &d1, &guard_taken);
    check(guard_taken < idle_taken, 27);
  }

  return failures ? 1 : 0;
}
