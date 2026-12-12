// Egg hatching and the fixed save layout.
#include "digiadv_local.h"
#include "digiadv_battle.h"
#include "digiadv_items.h"
#include <cstdint>

using namespace digiadv;

static unsigned failures = 0;
extern "C" void host_note_failure(unsigned int bit);

// libc-free name comparison.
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

extern "C" int run_tests() {
  // --- hatching -----------------------------------------------------------
  HatchConfig cfg;
  cfg.hatch_ms = 3000;                     // compressed, real default is 60 s

  LocalState egg; egg.stage = 3;
  egg.stage = 0;                           // the device starts on its egg
  check(!tick_hatch(egg, 2000, "Botamon", cfg), 0);   // not yet
  check(egg.stage == 0, 1);
  check(tick_hatch(egg, 1500, "Botamon", cfg), 2);    // crosses the threshold
  check(egg.stage == 1, 3);                           // hatched into Baby I
  check(egg.species && egg.species[0] == 'B', 4);     // species resolved by name
  check(egg.egg_timer_ms == 0, 5);

  // A pet that is no longer an egg never hatches again.
  check(!tick_hatch(egg, 10000, "Botamon", cfg), 6);

  // An unknown hatch target leaves the egg unhatched rather than inventing one.
  LocalState bad; bad.stage = 3;
  bad.stage = 0;
  check(!tick_hatch(bad, 5000, "Not A Digimon", cfg), 7);
  check(bad.stage == 0, 8);

  // --- save/load round trip ----------------------------------------------
  LocalState original; original.stage = 3;
  // Gabumon, because the record below is filed against the Ver.2 Digitama and the
  // loader now rejects a lineage its own egg cannot produce.
  set_species(original, "Gabumon");
  original.stage_timer_ms = 123456;
  original.proficiency = 42;
  original.mistakes = 7;
  original.stress = 23;
  original.energy = 71;
  original.hp = 88;
  original.bond = 15;
  original.training_actions = 9;
  original.injuries = 3;
  original.battles_for_evolution = 11;
  original.trait_power = 15;
  original.item_count = 2;
  original.dp = 33;
  original.battles = 12;
  original.wins = 9;
  original.battle_history = 0x2AAA;
  original.battle_history_count = 14;
  original.hunger_hearts = 25;
  original.strength_hearts = 3;
  original.sleeping = false;
  original.injured = true;
  original.slots_unlocked = 2;
  original.egg_timer_ms = 777;
  original.link_battles = 4;
  original.energy_decay_ms = 45678;
  original.hunger_full_pause_ms = 123456;
  original.energy_full_pause_ms = 234567;
  original.origin_egg_id = 1;
  // Training pools and the resulting battle stats must survive a reboot as
  // separate values; species resolution during load must not reseed them.
  const std::uint8_t saved_pool[6] = {10, 30, 26, 0, 0, 0};
  const std::uint8_t saved_stats[6] = {20, 19, 32, 6, 5, 3};
  for (std::size_t i = 0; i < 6; ++i) {
    original.stat_pool[i] = saved_pool[i];
    original.battle_stat[i] = saved_stats[i];
  }

  std::uint8_t buffer[kSaveSize];
  check(serialize_state(original, buffer, sizeof(buffer)) == kSaveSize, 9);

  LocalState restored; restored.stage = 3;
  check(deserialize_state(restored, buffer, sizeof(buffer)), 10);
  check(restored.species && restored.species[0] == 'G', 11);   // Gabumon back
  check(restored.stage == original.stage, 12);
  check(restored.stage_timer_ms == 123456, 13);
  check(restored.proficiency == 42 && restored.mistakes == 7, 14);
  check(restored.stress == 23 && restored.energy == 71 && restored.hp == 88, 15);
  check(restored.bond == 15 && restored.training_actions == 9, 16);
  check(restored.injuries == 3 && restored.battles_for_evolution == 11, 17);
  check(restored.trait_power == 15 && restored.item_count == 2, 18);
  check(restored.dp == 33, 19);
  check(restored.battles == 12 && restored.wins == 9, 20);
  check(restored.battle_history == 0x2AAA && restored.battle_history_count == 14, 21);
  check(restored.hunger_hearts == 25 && restored.strength_hearts == 3, 22);
  check(restored.injured && !restored.sleeping, 23);
  check(restored.slots_unlocked == 2, 24);
  check(restored.egg_timer_ms == 777, 25);
  check(restored.link_battles == 4, 30);
  check(restored.energy_decay_ms == 45678, 31);
  check(restored.hunger_full_pause_ms == 123456, 32);
  check(restored.energy_full_pause_ms == 234567, 33);
  check(restored.origin_egg_id == 1, 34);
  for (std::size_t i = 0; i < 6; ++i) {
    check(restored.stat_pool[i] == saved_pool[i], 32);
    check(restored.battle_stat[i] == saved_stats[i], 33);
  }

  // A wrong version or a short buffer is refused instead of half-restoring.
  std::uint8_t broken[kSaveSize];
  for (std::size_t i = 0; i < kSaveSize; ++i) broken[i] = buffer[i];
  broken[0] = 0x9A;
  LocalState rejected; rejected.stage = 3;
  check(!deserialize_state(rejected, broken, sizeof(broken)), 26);
  check(!deserialize_state(rejected, buffer, kSaveSize - 1), 27);
  check(!deserialize_state(rejected, nullptr, 0), 28);

  // Version 20 had a reserved byte at the new lineage location. Older saved
  // eggs recover their own selection from the stored species name; adults remain
  // explicitly unknown rather than being assigned a guessed Digitama.
  LocalState old_egg;
  check(choose_egg(old_egg, egg_name_at(1)), 35);
  std::uint8_t old_buffer[kSaveSize];
  check(serialize_state(old_egg, old_buffer, sizeof(old_buffer)) == kSaveSize, 36);
  old_buffer[0] = 20;
  old_buffer[1] = 0;
  old_buffer[161] = 0;
  LocalState loaded_old_egg;
  check(deserialize_state(loaded_old_egg, old_buffer, sizeof(old_buffer)), 37);
  check(loaded_old_egg.origin_egg_id == 1, 38);

  // The buffer is a fixed size, so a too-small output is rejected too.
  check(serialize_state(original, buffer, 10) == 0, 29);

  // --- shop: prices, DP spending, stack cap and effects -------------------
  LocalState shop; shop.stage = 3;
  shop.dp = 30;
  check(digiadv::item_count() == 8, 40);
  check(shop.items[0] == 10 && shop.items[2] == 5 && shop.items[5] == 5, 30);
  // Owner decision 2026-12-03: Normal Meat is free; a new player starts with ten.
  check(digiadv::shop_buy(shop, 0), 41);
  check(shop.dp == 30 && shop.items[0] == 11, 42);
  // Attack Potion costs 25 DP.
  check(digiadv::shop_buy(shop, 3), 43);
  check(shop.dp == 5 && shop.items[3] == 1, 44);
  // With no DP left the purchase is refused and nothing changes.
  check(!digiadv::shop_buy(shop, 1), 45);   // 12 DP unavailable: refused
  check(shop.items[1] == 0, 46);

  // Using food restores hunger hearts and mood, and consumes the item.
  LocalState eat; eat.stage = 3;
  eat.items[0] = 2;
  eat.hunger_hearts = 0;
  eat.bond = 10;
  check(digiadv::use_item(eat, 0), 47);
  check(eat.hunger_hearts == 25, 48);     // Normal Meat restores 25 points
  check(eat.bond == 12, 49);              // +2 mood
  check(eat.items[0] == 1, 50);           // one consumed

  // The attack potion is permanent and separate from training pools.
  LocalState pot; pot.stage = 3;
  pot.items[3] = 1;
  check(digiadv::use_item(pot, 3), 51);
  check(pot.perm_attack == 1, 52);   // +1 per bottle, capped
  check(pot.items[3] == 0, 53);
  // Using an item you do not own is refused.
  check(!digiadv::use_item(pot, 4), 54);

  // Healing Medicine is sold, spends stock only when it can heal, and costs energy.
  LocalState med; med.stage = 3;
  med.dp = 8;
  med.items[5] = 0;
  check(digiadv::shop_buy(med, 5), 31);
  check(med.dp == 0 && med.items[5] == 1, 32);
  med.injured = true;
  med.hp = 50;
  med.energy = 9;
  check(digiadv::use_item(med, 5), 33);
  check(!med.injured && med.hp == 60 && med.energy == 4 && med.items[5] == 0, 34);
  check(!digiadv::use_item(med, 5), 35);

  // The inventory survives a save round trip.
  std::uint8_t shopbuf[digiadv::kSaveSize];
  check(digiadv::serialize_state(shop, shopbuf, sizeof(shopbuf)) == digiadv::kSaveSize, 55);
  LocalState restocked; restocked.stage = 3;
  check(digiadv::deserialize_state(restocked, shopbuf, sizeof(shopbuf)), 56);
  check(restocked.items[0] == shop.items[0] && restocked.items[3] == shop.items[3] &&
        restocked.items[5] == shop.items[5], 57);

  // --- an older save still loads -----------------------------------------
  // The format grew field by field; a file from an earlier version used to be refused,
  // which reset the pet. Reading it must succeed and default the missing fields.
  {
    LocalState pet;
    set_species(pet, "Greymon");
    pet.stage = 4;
    pet.hunger_hearts = 75;
    pet.training_actions = 12;
    pet.wins = 4;
    pet.battles = 9;
    pet.battle_stat[1] = 33;
    pet.skill_charges = 7;
    std::uint8_t full[kSaveSize];
    check(serialize_state(pet, full, sizeof(full)) == kSaveSize, 60);

    // Present the same file as version 12 (177 bytes): the battle stats are absent.
    std::uint8_t older[177];
    for (std::size_t i = 0; i < sizeof(older); ++i) older[i] = full[i];
    older[0] = 12;
    older[1] = 0;
    older[27] = 3; // legacy three-heart meter
    LocalState back;
    check(deserialize_state(back, older, sizeof(older)), 61);
    check(back.stage == 4, 62);                 // the pet survives
    check(back.training_actions == 12, 63);
    check(back.battles == 9, 64);
    check(back.skill_charges == 7, 65);
    check(back.battle_stat[1] != 0, 66);        // seeded instead of zero
    check(back.items[0] == 10 && back.items[2] == 10 && back.items[5] == 5, 36);

    // The previous v19 record has no passive-energy remainder; it still loads
    // and starts the new timer cleanly at zero.
    std::uint8_t v19[193];
    for (std::size_t i = 0; i < sizeof(v19); ++i) v19[i] = full[i];
    v19[0] = 19;
    v19[1] = 0;
    LocalState previous;
    check(deserialize_state(previous, v19, sizeof(v19)), 71);
    check(previous.stage == 4 && previous.energy_decay_ms == 0, 72);

    // And a version 9 file (169 bytes) still loads with everything it had.
    std::uint8_t oldest[169];
    for (std::size_t i = 0; i < sizeof(oldest); ++i) oldest[i] = full[i];
    oldest[0] = 9;
    oldest[1] = 0;
    oldest[27] = 3; // legacy three-heart meter
    LocalState old_pet;
    check(deserialize_state(old_pet, oldest, sizeof(oldest)), 67);
    check(old_pet.hunger_hearts == 75, 68);
    check(old_pet.battles == 9, 69);

    // A file below the oldest readable version is still refused.
    std::uint8_t ancient[169];
    for (std::size_t i = 0; i < sizeof(ancient); ++i) ancient[i] = full[i];
    ancient[0] = 8;
    ancient[1] = 0;
    LocalState rejected;
    check(!deserialize_state(rejected, ancient, sizeof(ancient)), 70);
  }

  // Old saves retained the training pools but pre-v13 records had no battle_stat
  // bytes. Also cover a legacy record that was already rewritten with base stats
  // under the current version; migration must recover the same minimum either way.
  {
    LocalState trained;
    set_species(trained, "Agumon");
    const std::uint8_t pools[6] = {10, 30, 26, 0, 0, 0};
    std::uint8_t base[6];
    for (std::size_t i = 0; i < 6; ++i) {
      trained.stat_pool[i] = pools[i];
      base[i] = trained.battle_stat[i];
    }
    std::uint8_t current[kSaveSize];
    check(serialize_state(trained, current, sizeof(current)) == kSaveSize, 73);

    std::uint8_t legacy[177];
    for (std::size_t i = 0; i < sizeof(legacy); ++i) legacy[i] = current[i];
    legacy[0] = 12;
    legacy[1] = 0;
    LocalState migrated_legacy;
    check(deserialize_state(migrated_legacy, legacy, sizeof(legacy)), 74);
    for (std::size_t i = 0; i < 6; ++i)
      check(migrated_legacy.battle_stat[i] == base[i] + pools[i] / 3u, 75);

    LocalState migrated_current;
    check(deserialize_state(migrated_current, current, sizeof(current)), 76);
    for (std::size_t i = 0; i < 6; ++i)
      check(migrated_current.battle_stat[i] == base[i] + pools[i] / 3u, 77);
  }

  // --- a save naming a form that left the catalogue migrates by egg --------
  {
    // "Metal Greymon" was our own entry; the published charts split it. A Ver.1 pet
    // becomes the Virus form, a Metal Empire pet the Vaccine one, so an existing save
    // keeps its sprite instead of turning into fallback art.
    LocalState old;
    old.stage = 5;
    old.origin_egg_id = 0;      // Ver.1
    old.species = nullptr;
    std::uint8_t buf[digiadv::kSaveSize];
    check(serialize_state(old, buf, sizeof(buf)) == digiadv::kSaveSize, 60);
    // Write the retired name straight into the record, as an older build would have.
    const char retired[] = "Metal Greymon";
    for (std::size_t i = 0; i < sizeof(retired); ++i) buf[2 + i] = static_cast<std::uint8_t>(retired[i]);
    LocalState back;
    check(deserialize_state(back, buf, sizeof(buf)), 61);
    check(same_name(back.species, "Metal Greymon (Virus)"), 62);

    old.origin_egg_id = 8;      // Metal Empire
    check(serialize_state(old, buf, sizeof(buf)) == digiadv::kSaveSize, 63);
    for (std::size_t i = 0; i < sizeof(retired); ++i) buf[2 + i] = static_cast<std::uint8_t>(retired[i]);
    LocalState back2;
    check(deserialize_state(back2, buf, sizeof(buf)), 64);
    check(same_name(back2.species, "Metal Greymon (Vaccine)"), 65);
  }

  // --- a nameless pet is repaired on load, not left unusable --------------
  // A build that saved an empty name left the pet with no sprite, no battle power and no
  // way into a fight. The stage is still in the record, so the line form for that stage
  // is restored and the pet is playable again.
  {
    LocalState broken;
    broken.stage = 5;
    broken.bond = 40;
    std::uint8_t buf[digiadv::kSaveSize];
    check(serialize_state(broken, buf, sizeof(buf)) == digiadv::kSaveSize, 70);
    for (std::size_t i = 0; i < 24; ++i) buf[2 + i] = 0;   // erase the stored name
    LocalState back;
    check(deserialize_state(back, buf, sizeof(buf)), 71);
    check(same_name(back.species, "Metal Greymon (Virus)"), 72);
    check(back.stage == 5, 73);
    check(battle_form_by_name(back.species) != nullptr, 74);   // it can fight again
  }

  // --- a stale stage byte cannot outvote the species ----------------------
  // The species and the stage describe the same fact. A save written by a build that
  // renamed or repaired a form can carry a stage that no longer matches, and a pet one
  // step out would fight in the wrong bracket with stats from a different bar.
  {
    LocalState pet;
    set_species(pet, "Metal Greymon (Virus)");
    std::uint8_t buf[digiadv::kSaveSize];
    check(serialize_state(pet, buf, sizeof(buf)) == digiadv::kSaveSize, 80);
    buf[26] = 6;                       // claim Ultimate for a Perfect form
    LocalState back;
    check(deserialize_state(back, buf, sizeof(buf)), 81);
    check(same_name(back.species, "Metal Greymon (Virus)"), 82);
    check(back.stage == 5, 83);        // the form wins
  }

  // --- the lifetime training count survives an evolution ------------------
  // The per-stage counter is cleared when a form changes, so it cannot explain stats
  // banked earlier. The lifetime count is the one that must survive.
  {
    LocalState pet;
    set_species(pet, "Agumon");
    pet.lifetime_training_actions = 17;
    pet.training_actions = 0;
    std::uint8_t buf[digiadv::kSaveSize];
    check(serialize_state(pet, buf, sizeof(buf)) == digiadv::kSaveSize, 90);
    LocalState back;
    check(deserialize_state(back, buf, sizeof(buf)), 91);
    check(back.lifetime_training_actions == 17, 92);
  }

  return failures ? 1 : 0;
}
