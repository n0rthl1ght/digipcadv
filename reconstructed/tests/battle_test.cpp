// CPU battle engine tests. Libc-free host build, same recipe as the others.
#include "digiadv_battle.h"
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

static const BattleForm kAgumon{"Agumon", 3, kAttrVaccine, 30, 27};
static const BattleForm kBotamon{"Botamon", 1, kAttrFree, 5, 24};
static const BattleForm kGreymon{"Greymon", 4, kAttrVaccine, 50, 29};

extern "C" int run_tests() {
  const BattleConfig cfg;
  check(cfg.energy_cost == 5, 64);

  // --- attribute triangle -------------------------------------------------
  check(attribute_advantage(kAttrVaccine, kAttrVirus), 0);
  check(attribute_advantage(kAttrVirus, kAttrData), 1);
  check(attribute_advantage(kAttrData, kAttrVaccine), 2);
  check(!attribute_advantage(kAttrVirus, kAttrVaccine), 3);   // no reverse credit
  check(!attribute_advantage(kAttrFree, kAttrVaccine), 4);     // Free is neutral
  check(!attribute_advantage(kAttrFree, kAttrFree), 5);

  // --- damage scales with rank and power ---------------------------------
  const std::uint16_t d_weak = damage_for(kAgumon, kBotamon, kRankWeak, cfg);
  const std::uint16_t d_crit = damage_for(kAgumon, kBotamon, kRankCritical, cfg);
  check(d_crit > d_weak, 6);
  check(damage_for(kGreymon, kBotamon, kRankWeak, cfg) > d_weak, 7);
  check(damage_for(kBotamon, kBotamon, kRankWeak, cfg) >= 1, 8);  // never zero

  // The triangle adjusts hit rate, not damage.
  const BattleForm virus{"Virusmon", 3, kAttrVirus, 30, 27};
  const BattleForm datamon{"Datamon", 3, kAttrData, 30, 27};
  const BattleForm free{"Freemon", 3, kAttrFree, 30, 27};
  check(attribute_advantage(kAttrVaccine, kAttrVirus), 35);
  check(attribute_advantage(kAttrVirus, kAttrData), 36);
  check(attribute_advantage(kAttrData, kAttrVaccine), 37);
  check(!attribute_advantage(kAttrVirus, kAttrVaccine), 38);
  check(!attribute_advantage(kAttrData, kAttrVirus), 39);
  check(!attribute_advantage(kAttrVaccine, kAttrData), 40);
  check(attribute_hit_rate_modifier(kAttrVaccine, kAttrVirus) == 5, 9);
  check(attribute_hit_rate_modifier(kAttrVirus, kAttrData) == 5, 41);
  check(attribute_hit_rate_modifier(kAttrData, kAttrVaccine) == 5, 42);
  check(attribute_hit_rate_modifier(kAttrVaccine, kAttrData) == -5, 24);
  check(attribute_hit_rate_modifier(kAttrVirus, kAttrVirus) == 0, 25);
  check(attribute_hit_rate_modifier(kAttrFree, kAttrVaccine) == 0, 26);
  check(attribute_hit_rate_modifier(kAttrVaccine, kAttrFree) == 0, 27);
  check(attribute_hit_rate_modifier(kAttrFree, kAttrFree) == 0, 28);
  check(battle_hit_rate(kAgumon, virus) == 55, 29);   // 50% + 5 pp
  check(battle_hit_rate(kAgumon, datamon) == 45, 30); // 50% - 5 pp
  // Speed moves the chance to connect: one point of difference, one percentage point,
  // capped at kSpeedHitCap so training cannot make a form unhittable.
  check(battle_hit_rate(kAgumon, datamon, 10, 10) == 45, 34);
  // Opponent catch-up table: without the EV Reset item the CPU copies nothing at Child,
  // a quarter from Adult and a third at Ultimate; using the item raises every rung to a
  // quarter, a third and a half.
  {
    const auto plain3 = trained_stat_share(false, 3);
    const auto plain4 = trained_stat_share(false, 4);
    const auto plain6 = trained_stat_share(false, 6);
    check(plain3.num == 0, 40);
    check(plain4.num == 1 && plain4.den == 4, 41);
    check(plain6.num == 1 && plain6.den == 3, 42);
    const auto reset3 = trained_stat_share(true, 3);
    const auto reset4 = trained_stat_share(true, 4);
    const auto reset6 = trained_stat_share(true, 6);
    check(reset3.num == 1 && reset3.den == 4, 43);
    check(reset4.num == 1 && reset4.den == 3, 44);
    check(reset6.num == 1 && reset6.den == 2, 45);
    // The reset table must never be weaker than the plain one at the same stage.
    check(reset3.num * plain3.den >= plain3.num * reset3.den, 46);
    check(reset4.num * plain4.den >= plain4.num * reset4.den, 48);
    check(reset6.num * plain6.den >= plain6.num * reset6.den, 49);
  }
  // Health is shared too: trained LIFE raises the opponent's bar, which is the term the
  // catch-up used to leave out entirely.
  {
    const auto* form = battle_form_by_name("Agumon");
    const auto* foe = battle_form_by_name("Gabumon");
    if (form && foe) {
      const std::uint8_t seed = static_cast<std::uint8_t>(form->power / 4 + 1);
      const std::uint16_t plain = battle_opponent_max_hp(*foe, *form, seed, false);
      const std::uint16_t trained = battle_opponent_max_hp(*foe, *form, seed + 60, true);
      check(trained > plain, 50);
      check(battle_opponent_max_hp(*foe, *form, seed, false) == battle_opponent_max_hp(*foe),
            51);
    }
  }
  check(battle_hit_rate(kAgumon, datamon, 26, 10) == 47, 35);   // +16 speed -> +2 pp
  check(battle_hit_rate(kAgumon, datamon, 2, 10) == 44, 36);    // -8 speed -> -1 pp
  check(battle_hit_rate(kAgumon, datamon, 90, 10) == 55, 37);   // 45 + cap 10
  check(battle_hit_rate(kAgumon, datamon, 0, 90) == 35, 38);    // 45 - cap 10
  check(speed_for(kAgumon) == kAgumon.power / 8, 39);
  // The seed floors at one, exactly like seed_battle_stats, so a Baby is not below it.
  check(speed_for(BattleForm{"Baby", 1, kAttrFree, 5, 5}) == 1, 40);
  check(battle_hit_rate(kAgumon, free) == 50, 33);    // Free is neutral
  check(damage_for(kAgumon, virus, kRankCritical, cfg) ==
        damage_for(kAgumon, datamon, kRankCritical, cfg), 34);
  check(battle_hit_rate(BattleForm{"A", 3, kAttrVaccine, 100, 10},
                        BattleForm{"B", 3, kAttrVirus, 10, 10}) == 95, 32);

  // --- a battle resolves and the stronger form wins ----------------------
  LocalState s1;
  s1.dp = 10;
  // Seeded so the outcome is reproducible.
  s1.rng_state = 12345;
  const BattleOutcome strong =
      run_battle(BattleForm{"Blitz Greymon", 6, kAttrVirus, 170, 41}, kBotamon, s1, kRankCritical, cfg);
  check(strong.resolved, 10);
  check(strong.player_won, 11);
  check(strong.enemy_hp_left == 0, 12);
  check(strong.exchanges <= cfg.max_exchanges, 13);
  // Battle entry uses energy, and a win awards five DP (owner, 2026-12-06).
  check(s1.dp == 15, 14);
  check(s1.energy == 100 - cfg.energy_cost, 63);
  // The result is recorded for the evolution gates.
  check(s1.battles == 0, 15);            // battles counts attempts, not rounds
  check(s1.battles_for_evolution == 1, 16);
  check(s1.wins == 1, 17);
  check(s1.battle_history_count == 1 && recent_victories(s1) == 1, 18);

  LocalState grace_battle;
  grace_battle.energy_full_pause_ms = 60u * 60u * 1000u;
  const BattleOutcome charged_during_grace =
      run_battle(kAgumon, kBotamon, grace_battle, kRankWeak, cfg);
  check(charged_during_grace.resolved && grace_battle.energy == 100 - cfg.energy_cost, 59);
  check(grace_battle.energy_full_pause_ms == 60u * 60u * 1000u, 31);

  // --- insufficient energy means no battle ------------------------------
  LocalState s2;
  s2.dp = 0;
  s2.energy = 0;
  const BattleOutcome broke = run_battle(kAgumon, kBotamon, s2, kRankWeak, cfg);
  check(!broke.resolved, 19);
  check(s2.battles_for_evolution == 0, 20);

  // --- the exchange cap is respected ------------------------------------
  BattleConfig capped = cfg;
  capped.max_exchanges = 3;
  capped.base_damage = 0;   // park HP so the cap, not a KO, ends the fight
  Battle slow;
  battle_begin(slow, kAgumon, kBotamon);
  slow.player_hp = 10000;
  slow.enemy_hp = 10000;
  while (!slow.finished) battle_exchange(slow, kRankWeak, kRankWeak, capped);
  check(slow.exchanges == 3, 21);

  // --- injury chance follows the canon split ----------------------------
  // A loss is likelier to injure than a win, over identical seeds.
  std::uint32_t resolved_losses = 0;
  std::uint32_t resolved_wins = 0;
  for (std::uint32_t i = 1; i <= 64; ++i) {
    LocalState a;
    a.dp = 10;
    a.rng_state = i * 2654435761u;
    const BattleOutcome lost = run_battle(kBotamon, BattleForm{"Blitz Greymon", 6, kAttrVirus, 170, 41},
                                          a, kRankWeak, cfg);
    if (lost.resolved && !lost.player_won) ++resolved_losses;
    LocalState b;
    b.dp = 10;
    b.rng_state = i * 2654435761u;
    const BattleOutcome won = run_battle(BattleForm{"Blitz Greymon", 6, kAttrVirus, 170, 41}, kBotamon,
                                         b, kRankCritical, cfg);
    if (won.resolved && won.player_won) ++resolved_wins;
  }
  check(resolved_losses >= 60, 22);   // the mismatch really is a loss
  check(resolved_wins >= 60, 23);     // and the strong form really wins

  // Player ownership: only the seven device forms are playable, everything else
  // exists as a battle opponent. Includes the reconstructed CWaC/ASeC branches.
  check(playable_species("Agumon"), 40);
  check(playable_species("War Greymon"), 41);
  check(!playable_species("MetalGreymon"), 42);    // device spelling is not a known species
  check(playable_species("Apollomon"), 43);        // reconstructed branch is reachable now
  check(playable_species("Coronamon"), 44);
  check(!playable_species("Bacchusmon"), 45);      // no chain leads here: opponent only
  check(battle_only_species("Bacchusmon"), 46);
  // The owner wired Apollomon + Dianamon -> Grace Novamon (2026-12-12), so it is a
  // form a player can now obtain; before that route existed it was opponent-only.
  check(playable_species("Grace Novamon"), 47);
  check(!battle_only_species("War Greymon"), 48);
  check(!battle_only_species(nullptr), 49);
  check(!playable_species(nullptr), 50);
  check(!playable_species("Not A Digimon"), 51);

  // Fighters: every species from Child to Super Ultimate, including the
  // opponent-only ones, and never a Baby.
  check(fighter_species("Agumon"), 52);
  check(fighter_species("Bacchusmon"), 53);        // opponent-only, still fights
  check(fighter_species("Grace Novamon"), 54);     // Super Ultimate tier fights
  check(!fighter_species("Mokumon"), 55);          // Baby I never fights
  check(!fighter_species("Botamon"), 56);          // our own Baby I either
  check(!fighter_species("Nature Spirits Digitama"), 57);
  check(!fighter_species(nullptr), 58);

  // --- a win pays DP, which is what funds the battle-gated branches --------
  {
    LocalState pet;
    set_species(pet, "Agumon");
    pet.stage = 3;
    pet.dp = 10;
    record_battle(pet, true);
    check(pet.dp == 15, 60);          // entry is charged elsewhere; the win pays 5
    record_battle(pet, false);
    check(pet.dp == 15, 61);          // a loss pays nothing
    for (int i = 0; i < 400; ++i) record_battle(pet, true);
    check(pet.dp == 999, 62);         // capped
  }

  // --- a guard must shield both sides by the same amount ------------------
  // Identical forms on both sides, so the only difference left is the rule itself.
  // With the leftover `player_dealt / 2`, blocking cost the player twice what it cost
  // the CPU: the defence term doubled *and* the result halved.
  {
    BattleConfig cfg;
    auto dealt = [&](BattleCommand player_cmd, BattleCommand enemy_cmd,
                     std::uint16_t* player_loss, std::uint16_t* enemy_loss) {
      Battle b;
      battle_begin(b, kAgumon, kAgumon);
      const std::uint16_t p0 = b.player_hp, e0 = b.enemy_hp;
      battle_exchange(b, player_cmd, kRankWeak, enemy_cmd, kRankWeak, cfg,
                      false, false, false, false);
      *player_loss = static_cast<std::uint16_t>(p0 - b.player_hp);
      *enemy_loss = static_cast<std::uint16_t>(e0 - b.enemy_hp);
    };
    std::uint16_t pl = 0, el = 0;
    dealt(BattleCommand::Melee, BattleCommand::Melee, &pl, &el);
    const int open_player_hit = el;    // damage the player deals to an open enemy
    const int open_enemy_hit = pl;     // damage the enemy deals to an open player
    dealt(BattleCommand::Melee, BattleCommand::Defend, &pl, &el);
    const int guarded_enemy_hit = el;  // ... and to one that blocks
    dealt(BattleCommand::Defend, BattleCommand::Melee, &pl, &el);
    const int guarded_player_hit = pl;
    check(guarded_enemy_hit < open_player_hit, 63);      // guarding helps
    check(guarded_player_hit < open_enemy_hit, 64);
    check(open_player_hit - guarded_enemy_hit == open_enemy_hit - guarded_player_hit, 65);
  }

  // --- the triangle reaches an actual fight --------------------------------
  // The pure functions above only pin the table. This drives real exchanges with miss
  // rolls, so it fails if the modifier is ever computed and then not used.
  {
    auto wins_against = [](BattleAttribute foe_attr) {
      int wins = 0;
      std::uint32_t seed = 0x51ED270Bu;
      for (int fight = 0; fight < 300; ++fight) {
        const BattleForm me{"Me", 4, kAttrVaccine, 60, 30};
        const BattleForm foe{"Foe", 4, foe_attr, 60, 30};
        Battle battle;
        battle_begin(battle, me, foe);
        while (!battle.finished) {
          std::uint32_t x = seed ^ (static_cast<std::uint32_t>(fight) * 2654435761u) ^
                            (static_cast<std::uint32_t>(battle.exchanges) * 40503u);
          x ^= x << 13; x ^= x >> 17; x ^= x << 5;
          seed = x;
          const bool me_missed = x % 100u >= battle_hit_rate(me, foe);
          const bool foe_missed = (x >> 8) % 100u >= battle_hit_rate(foe, me);
          battle_exchange(battle, BattleCommand::Melee, 2, BattleCommand::Melee, 2,
                          BattleConfig{}, me_missed, foe_missed, false, false);
        }
        if (battle.player_won) ++wins;
      }
      return wins;
    };
    const int versus_weaker = wins_against(kAttrVirus);   // Vaccine beats Virus
    const int versus_stronger = wins_against(kAttrData);  // Data beats Vaccine
    const int versus_neutral = wins_against(kAttrFree);
    check(versus_weaker > versus_neutral, 66);
    check(versus_neutral > versus_stronger, 67);
    check(versus_weaker - versus_stronger >= 20, 68);
  }

  // --- a won battle is engagement: Mood, a loss is not --------------------
  {
    LocalState pet;
    set_species(pet, "Agumon");
    pet.stage = 3;
    pet.bond = 40;
    record_battle(pet, true);
    check(pet.bond == 40 + kMoodPerWonBattle, 69);
    record_battle(pet, false);
    check(pet.bond == 40 + kMoodPerWonBattle, 70);
    pet.bond = 100;
    record_battle(pet, true);
    check(pet.bond == 100, 71);   // capped
  }

  // --- the health bar never falls below the form's own base ----------------
  // One point of Life is one point of health and training only adds: a form with 33 base
  // and 1 Life must field 34, not 32. The opponent uses the same function, so a fight
  // cannot start with one side holding several times the other's health.
  {
    const BattleForm* form = battle_form_by_name("Agumon");
    check(form != nullptr, 40);
    if (form != nullptr) {
      check(battle_max_hp(*form, 0) == form->hp, 41);
      check(battle_max_hp(*form, 1) == form->hp + 1, 42);
      check(battle_max_hp(*form, 50) == form->hp + 50, 43);
      // The opponent's bar uses the same function with a life seed from its own power,
      // and a fresh pet of that form still fields more: the pet keeps an edge, the
      // opponent is not a paper wall.
      Battle mirror;
      battle_begin(mirror, *form, *form);
      const std::uint16_t enemy_hp = battle_opponent_max_hp(*form);
      const std::uint16_t fresh_hp = battle_max_hp(*form, static_cast<std::uint8_t>(form->power / 2 + 1));
      check(mirror.enemy_hp == enemy_hp, 44);
      // The bar the battle screen draws must use the same maximum, or it reads 49/32.
      check(digiadv::battle_hp_to_percent(enemy_hp, battle_opponent_max_hp(*form)) == 100, 47);
      check(fresh_hp > enemy_hp, 45);
      check(enemy_hp > form->hp, 46);
    }
  }

  // --- a pool is worth three fifths of itself in stat points ---------------
  // One session pays at most five pool points and banks at most three stat points, so
  // the conversion used by the repair tool has to stay inside that ratio.
  {
    check(digiadv::stat_gain_for_pool(0) == 0, 50);
    check(digiadv::stat_gain_for_pool(5) == 3, 51);
    check(digiadv::stat_gain_for_pool(40) == 24, 52);   // matches a healthy pet
    check(digiadv::stat_gain_for_pool(100) == 60, 53);
  }

  // --- the whole attribute triangle, both directions -----------------------
  // Owner's rule, stated explicitly: Vaccine beats Virus, Virus beats Data, Data beats
  // Vaccine; and the winner is therefore resistant to the loser. Advantage is +5 to the
  // hit rate and the reverse is -5, so one table covers both "bites" and "resists".
  {
    const std::uint8_t v = kAttrVaccine, r = kAttrVirus, d = kAttrData, f = kAttrFree;
    // Advantage: exactly one direction per pair.
    check(attribute_advantage(v, r) && !attribute_advantage(r, v), 60);
    check(attribute_advantage(r, d) && !attribute_advantage(d, r), 61);
    check(attribute_advantage(d, v) && !attribute_advantage(v, d), 62);
    // Free takes no part and gives no part.
    check(!attribute_advantage(f, v) && !attribute_advantage(v, f), 63);
    check(!attribute_advantage(f, r) && !attribute_advantage(r, f), 64);
    check(!attribute_advantage(f, d) && !attribute_advantage(d, f), 65);
    check(!attribute_advantage(f, f), 66);
    // The modifier applies to the hit rate in both directions and nowhere else.
    check(attribute_hit_rate_modifier(v, r) == 5 && attribute_hit_rate_modifier(r, v) == -5, 67);
    check(attribute_hit_rate_modifier(r, d) == 5 && attribute_hit_rate_modifier(d, r) == -5, 68);
    check(attribute_hit_rate_modifier(d, v) == 5 && attribute_hit_rate_modifier(v, d) == -5, 69);
    check(attribute_hit_rate_modifier(f, v) == 0 && attribute_hit_rate_modifier(v, f) == 0, 70);
    // Same power, opposite attributes: the pair shifts the rate by five points each way.
    const BattleForm vac{"VaccineMon", 3, v, 50, 27};
    const BattleForm vir{"VirusMon", 3, r, 50, 27};
    const std::uint8_t base = battle_hit_rate(vac, vac);
    check(battle_hit_rate(vac, vir) == base + 5, 71);
    check(battle_hit_rate(vir, vac) == base - 5, 72);
  }

  // --- both misses are recorded on the battle itself ----------------------
  // The local screen reads the pet's copies, but a link battle has no LocalState and
  // asks the Battle record instead; without these two fields a miss looked exactly like
  // a hit that dealt nothing.
  {
    Battle battle;
    battle_begin(battle, kAgumon, kGreymon);
    battle_exchange(battle, BattleCommand::Melee, 0, BattleCommand::Melee, 0, cfg,
                    true, false, false, false);
    check(battle.last_player_missed, 73);
    check(!battle.last_enemy_missed, 74);
    check(battle.last_player_damage == 0, 75);      // a miss deals nothing
    check(battle.last_enemy_damage > 0, 76);        // the other side still hits
    // The mirrored exchange: the foe misses, the pet connects.
    Battle mirror;
    battle_begin(mirror, kAgumon, kGreymon);
    battle_exchange(mirror, BattleCommand::Melee, 0, BattleCommand::Melee, 0, cfg,
                    false, true, false, false);
    check(!mirror.last_player_missed, 77);
    check(mirror.last_enemy_missed, 78);
    check(mirror.last_enemy_damage == 0, 79);
    // A clean exchange records neither.
    Battle clean;
    battle_begin(clean, kAgumon, kGreymon);
    battle_exchange(clean, BattleCommand::Melee, 0, BattleCommand::Melee, 0, cfg,
                    false, false, false, false);
    check(!clean.last_player_missed && !clean.last_enemy_missed, 80);
    check(clean.last_player_damage > 0 && clean.last_enemy_damage > 0, 81);
  }

  return failures ? 1 : 0;
}
