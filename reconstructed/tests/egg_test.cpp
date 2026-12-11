// Eggs, trait bonuses and version slots. Libc-free host test.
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

extern "C" int run_tests() {
  const EggConfig cfg;

  // Canon table (DMC FAQ): "5, 8, 15 and 25 for Stages III, IV, V and VI".
  check(traited_power_bonus(3) == 5, 0);
  check(traited_power_bonus(4) == 8, 1);
  check(traited_power_bonus(5) == 15, 2);
  check(traited_power_bonus(6) == 25, 3);
  check(traited_power_bonus(2) == 0, 4);
  check(traited_power_bonus(7) == 0, 5);

  // --- Digital Monster Color: below Stage V never gets the egg ---
  LocalState a;
  a.rng_state = 1;
  EggContext low;
  low.stage = 4;
  check(!traited_egg_awarded(a, low, EggProduct::DigitalMonsterColor, cfg), 7);
  check(!a.traited_egg_pending, 8);

  // A lineage the save lost is rebuilt from the species, so the death screen can form
  // the Digitama the player actually picked instead of the generic built-in egg.
  {
    LocalState lost;
    set_species(lost, "Agumon");
    lost.stage = 3;
    lost.origin_egg_id = 0xFF;
    dye_and_reset(lost, EggProduct::PendulumColor, cfg);
    check(lost.origin_egg_id < egg_count(), 79);
    check(egg_id_for_species("Agumon") == lost.origin_egg_id, 80);
    check(egg_id_for_species("Not A Digimon") == 0xFF, 81);
  }

  // A pet whose egg was never recorded still files its trait against the right egg,
  // resolved from its species: an Ultimate that came from Ver.1 gets Ver.1's Digitama.
  {
    LocalState unknown;
    set_species(unknown, "Agumon");
    unknown.origin_egg_id = 0xFF;
    EggContext ctx;
    ctx.stage = 6;
    ctx.hours_in_current_form = 48;
    ctx.win_ratio_permille = 900;
    check(traited_egg_awarded(unknown, ctx, EggProduct::PendulumColor, cfg), 75);
    check(unknown.traited_egg_pending, 76);
    check(unknown.traited_egg_id < egg_count(), 77);
    check(unknown.traited_egg_bonus == 25, 78);
  }

  // A qualifying Stage V death receives the canon value for that stage, and the award
  // is deterministic: Pendulum Color has no chance roll, only three conditions.
  {
    LocalState s;
    s.origin_egg_id = 4;
    EggContext ctx;
    ctx.stage = 5;
    ctx.stage_five_failed_to_evolve = true;
    ctx.win_ratio_permille = 600;
    check(traited_egg_awarded(s, ctx, EggProduct::DigitalMonsterColor, cfg), 9);
    check(s.traited_egg_bonus == 15, 71);
    check(s.traited_egg_id == 4, 72);
  }

  // --- Pendulum-derived hybrid eligibility starts at Stage IV, deterministic ---
  LocalState p;
  p.origin_egg_id = 3;                  // the trait is filed against the pet's egg
  EggContext good;
  good.stage = 4;
  good.stage_four_failed_to_evolve = true;
  good.win_ratio_permille = 600;
  check(traited_egg_awarded(p, good, EggProduct::PendulumColor, cfg), 10);
  check(p.traited_egg_pending, 11);
  check(p.traited_egg_bonus == 8, 27);   // Stage IV -> 8 in the canon table

  // Missing the win ratio fails.
  LocalState p2;
  EggContext lowratio = good;
  lowratio.win_ratio_permille = 599;
  check(!traited_egg_awarded(p2, lowratio, EggProduct::PendulumColor, cfg), 12);

  // Missing the evolution window fails, unless the form has been held 48h.
  LocalState p3;
  EggContext noWindow = good;
  noWindow.stage_four_failed_to_evolve = false;
  noWindow.stage_five_failed_to_evolve = false;
  noWindow.hours_in_current_form = 47;
  check(!traited_egg_awarded(p3, noWindow, EggProduct::PendulumColor, cfg), 13);
  LocalState p4;
  EggContext longForm = noWindow;
  longForm.hours_in_current_form = 48;
  check(traited_egg_awarded(p4, longForm, EggProduct::PendulumColor, cfg), 14);

  // Below Stage IV fails regardless of everything else.
  LocalState p5;
  EggContext lowStage = good;
  lowStage.stage = 3;
  check(!traited_egg_awarded(p5, lowStage, EggProduct::PendulumColor, cfg), 15);

  // --- version slots ---
  LocalState s;
  check(!slot_unlocked(s, 6), 16);
  check(!slot_unlocked(s, 7), 17);
  unlock_slot(s, 6);
  check(slot_unlocked(s, 6), 18);
  check(!slot_unlocked(s, 7), 19);   // slots are independent
  unlock_slot(s, 7);
  check(slot_unlocked(s, 7), 20);
  unlock_slot(s, 9);                 // out of range is ignored, not stored
  check(!slot_unlocked(s, 9), 21);

  // Requirement gating: a "slot unlocked" path opens only after the unlock, and a
  // "slot not unlocked" path closes at the same moment. Both are real paths.
  LocalState g;
  check(!slot_requirement_satisfied(g, true, 6), 22);
  check(slot_requirement_satisfied(g, false, 6), 23);
  unlock_slot(g, 6);
  check(slot_requirement_satisfied(g, true, 6), 24);
  check(!slot_requirement_satisfied(g, false, 6), 25);
  // A requirement with no slot involved is always usable.
  check(slot_requirement_satisfied(g, true, 0), 26);

  // --- death by injuries: 12 through III, 20 from IV, both device types --
  LocalState d;
  d.injuries = 11;
  check(!check_death(d, EggProduct::PendulumColor), 30);
  d.injuries = 12;
  check(check_death(d, EggProduct::PendulumColor), 31);
  check(check_death(d, EggProduct::DigitalMonsterColor), 32);
  d.injuries = 15;
  check(check_death(d, EggProduct::DigitalMonsterColor), 33);
  d.stage = 4;
  d.injuries = 12;
  check(!check_death(d, EggProduct::PendulumColor), 34);
  check(!check_death(d, EggProduct::DigitalMonsterColor), 44);
  d.injuries = 19;
  check(!check_death(d, EggProduct::PendulumColor), 45);
  check(!check_death(d, EggProduct::DigitalMonsterColor), 46);
  d.injuries = 20;
  check(check_death(d, EggProduct::PendulumColor), 47);
  check(check_death(d, EggProduct::DigitalMonsterColor), 48);
  d.stage = 5;
  d.injuries = 19;
  check(!check_death(d, EggProduct::PendulumColor), 40);
  d.stage = 6;
  d.injuries = 19;
  check(!check_death(d, EggProduct::PendulumColor), 42);
  d.injuries = 20;
  check(check_death(d, EggProduct::PendulumColor), 43);

  // --- exact Pendulum neglect windows -------------------------------------
  LocalState failed_adult;
  failed_adult.stage = 4;
  failed_adult.stage_timer_ms = gate_info(4).seconds * 1000u;
  failed_adult.mistakes = 5;
  check(death_cause(failed_adult, EggProduct::PendulumColor) == DeathCause::Neglect, 35);

  // A valid next evolution at the expired gate is not a failed evolution.
  const char* fallback[] = {"", "", "", "", "", "Stage V"};
  set_evolution_fallback(fallback, 6);
  LocalState ready_adult;
  ready_adult.stage = 4;
  ready_adult.stage_timer_ms = gate_info(4).seconds * 1000u;
  ready_adult.training_actions = 7;
  ready_adult.proficiency = 15;
  ready_adult.mistakes = 5;
  ready_adult.battles_for_evolution = 15;
  ready_adult.battles = 15;
  ready_adult.wins = 12;
  check(death_cause(ready_adult, EggProduct::PendulumColor) == DeathCause::None, 36);
  set_evolution_fallback(nullptr, 0);

  LocalState late_perfect;
  late_perfect.stage = 5;
  late_perfect.stage_timer_ms = gate_info(5).seconds * 1000u;
  late_perfect.mistakes = 5;
  check(death_cause(late_perfect, EggProduct::PendulumColor) == DeathCause::Neglect, 37);
  LocalState ultimate;
  ultimate.stage = 6;
  ultimate.stage_timer_ms = 48u * 60u * 60u * 1000u;
  check(death_cause(ultimate, EggProduct::PendulumColor) == DeathCause::None, 49);
  ultimate.mistakes = 5;
  ultimate.stage_timer_ms = 48u * 60u * 60u * 1000u - 1u;
  check(death_cause(ultimate, EggProduct::PendulumColor) == DeathCause::None, 38);
  ++ultimate.stage_timer_ms;
  check(death_cause(ultimate, EggProduct::PendulumColor) == DeathCause::Neglect, 39);

  // --- the stage VI clock actually reaches the 48-hour neglect limit ------
  // death_cause has always had that rule, but tick_evolution used to return early at
  // stage 6, so the timer never moved and the rule could not fire in play.
  {
    LocalState late;
    late.stage = 6;
    late.mistakes = 5;
    for (std::uint32_t hour = 0; hour < 49; ++hour) {
      tick_evolution(late, 3600u * 1000u, WinRatioModel::None, 0);
      if (hour < 47) {
        check(death_cause(late, EggProduct::PendulumColor) == DeathCause::None, 40);
      }
    }
    check(late.stage_timer_ms >= 48u * 60u * 60u * 1000u, 41);
    check(death_cause(late, EggProduct::PendulumColor) == DeathCause::Neglect, 42);
    check(late.stage == 6, 43);   // the clock must not evolve it further
  }

  // --- a final form has no clock and therefore no neglect death ----------
  // Owner rule (2026-12-10): a form with nothing to evolve into gets no stage timer
  // and no gates, and the neglect death built on that clock cannot apply to it.
  {
    LocalState last_form;
    set_species(last_form, "Aegiochusmon");      // stage V, no recorded evolution
    check(form_is_final(last_form), 83);
    // Neglect keeps applying: five mistakes after the gate's time is still death.
    last_form.mistakes = 5;
    last_form.stage_timer_ms = gate_info(5).seconds * 1000u;
    check(death_cause(last_form, EggProduct::PendulumColor) == DeathCause::Neglect, 84);
    // The form clock runs (neglect is measured on it) but nothing evolves it.
    last_form.stage_timer_ms = 0;
    for (std::uint32_t hour = 0; hour < 6; ++hour) {
      tick_evolution(last_form, 3600u * 1000u, WinRatioModel::None, 0);
    }
    check(last_form.stage_timer_ms == 6u * 3600u * 1000u, 85);
    check(last_form.stage == 5, 86);
    {
      bool unchanged = last_form.species != nullptr;
      const char* want = "Aegiochusmon";
      const char* got = last_form.species;
      for (const char* w = want; unchanged && *w != '\0'; ++w, ++got) {
        if (*w != *got) unchanged = false;
      }
      check(unchanged, 90);
    }

    // A final form whose only route is a Jogress keeps neither: the partner action
    // is not a timed evolution.
    LocalState fusion_only;
    set_species(fusion_only, "War Greymon");     // stage VI, only Omegamon by Jogress
    check(form_is_final(fusion_only), 89);

    // A form that does have somewhere to go keeps both.
    LocalState going;
    set_species(going, "Greymon");
    check(!form_is_final(going), 87);
    tick_evolution(going, 3600u * 1000u, WinRatioModel::None, 0);
    check(going.stage_timer_ms == 3600u * 1000u, 88);
  }

  // --- death rolls the egg, resets the pet and keeps the trait bonus -----
  LocalState life;
  life.stage = 5;
  life.stage_timer_ms = gate_info(5).seconds * 1000u; // Stage V ran out its timer
  life.wins = 8;
  life.battles = 10;                        // win ratio 80%
  life.training_actions = 4;
  life.proficiency = 7;
  life.mistakes = 3;
  life.injuries = 12;
  life.origin_egg_id = 1;
  life.trait_power = 8;                      // an old bonus must not stack onto the new one
  life.energy_decay_ms = 45000;
  dye_and_reset(life, EggProduct::PendulumColor, cfg);
  check(life.stage == 0, 34);               // back to an egg
  check(life.training_actions == 0 && life.proficiency == 0 && life.mistakes == 0, 35);
  check(life.injuries == 0 && !life.injured, 36);
  check(life.energy_decay_ms == 0, 48);
  check(life.traited_egg_pending, 37);
  // The trait is pinned to the egg the pet came from and carries the canon value for
  // the dying stage (V -> 15). Nothing is added to the +8 the pet already had: a new
  // egg replaces the old trait instead of stacking on it.
  check(life.traited_egg_id == 1, 56);
  check(life.traited_egg_bonus == 15, 57);
  check(life.trait_power == 0, 58);
  check(life.origin_egg_id == 1 && life.cursor == 1, 57);
  check(bonus_power(life) == 0, 39);

  // Choosing a different egg leaves the bonus behind: the trait waits for its own egg.
  {
    LocalState other = life;
    other.item_count = 1;
    check(choose_egg(other, egg_name_at(other.origin_egg_id == 0 ? 1 : 0)), 59);
    check(other.trait_power == 0, 60);
    check(other.traited_egg_pending && other.traited_egg_id == 1, 61);

    // Choosing the traited egg spends the trait once and grants the canon value.
    LocalState own = life;
    check(choose_egg(own, egg_name_at(1)), 62);
    check(own.trait_power == 15, 63);
    check(!own.traited_egg_pending && own.traited_egg_id == 0xFF, 64);
    check(own.traited_egg_bonus == 0, 65);

    // A second death without a new trait leaves the lineage at normal power.
    own.stage = 3;
    own.stage_timer_ms = 0;
    own.wins = 0;
    own.battles = 0;
    dye_and_reset(own, EggProduct::PendulumColor, cfg);
    check(!own.traited_egg_pending && own.trait_power == 0, 66);
  }

  // The same death without the win ratio yields no trait and no bonus.
  LocalState poor;
  poor.stage = 5;
  poor.stage_timer_ms = gate_info(5).seconds * 1000u;
  poor.wins = 3;
  poor.battles = 10;                        // 30%: below the 60% gate
  poor.injuries = 12;
  dye_and_reset(poor, EggProduct::PendulumColor, cfg);
  check(!poor.traited_egg_pending, 40);
  check(poor.trait_power == 0, 41);

  // A pet that starts life grown begins with half a Mood bar, so the Child gate is
  // reachable; a baby still starts at zero.
  {
    LocalState grown;
    grown.stage = 0;
    grown.bond = 0;
    hatch_egg(grown, 3);
    check(grown.bond == kMoodCarryAfterEvolution, 73);

    LocalState baby;
    baby.stage = 0;
    baby.bond = 0;
    hatch_egg(baby, 1);
    check(baby.bond == 0, 74);
  }

  // --- hatching no longer touches the trait ------------------------------
  hatch_egg(poor, 1);
  check(poor.stage == 1, 42);
  check(!poor.traited_egg_pending, 43);
  check(poor.trait_power == 0, 44);

  // Digital Monster Color documents the per-stage table, so the same death path
  // yields a real value — attached to the egg, not to the pet.
  {
    LocalState dmc;
    dmc.stage = 6;
    dmc.stage_timer_ms = 48u * 60u * 60u * 1000u;
    dmc.injuries = 15;
    dmc.battles = 10;
    dmc.wins = 6;                            // 60%: the Pendulum win gate
    dmc.origin_egg_id = 2;
    dye_and_reset(dmc, EggProduct::DigitalMonsterColor, cfg);
    check(dmc.traited_egg_pending, 45);
    check(dmc.traited_egg_id == 2, 46);
    check(dmc.traited_egg_bonus == 25, 47);  // Stage VI -> 25
    check(dmc.trait_power == 0, 67);

    check(choose_egg(dmc, egg_name_at(2)), 68);
    check(dmc.trait_power == 25, 69);
    hatch_egg(dmc, 1);
    check(dmc.stage == 1 && dmc.trait_power == 25, 70);
  }

  // --- pair care: one action, both pets ----------------------------------
  // care_action is what the Care screen runs; the app calls it for both pets.
  LocalState pair_a;
  pair_a.stage = 3;                // an egg neither eats nor counts care actions
  set_species(pair_a, "Agumon");
  pair_a.item_count = 3;
  pair_a.care_item = 0;            // food cell
  const std::uint16_t energy_before = pair_a.energy;
  digiadv::care_action(pair_a);
  check(pair_a.item_count == 3, 50);  // legacy counter is independent of Meat stock
  check(pair_a.care_actions == 1 && pair_a.energy >= energy_before &&
        pair_a.items[0] == 9, 51);

  LocalState pair_b;
  pair_b.stage = 3;
  pair_b.item_count = 1;
  pair_b.care_item = 3;            // medicine cell
  pair_b.hp = 50;
  digiadv::care_action(pair_b);
  check(pair_b.item_count == 1 && pair_b.items[5] == 4, 52);
  check(pair_b.hp == 60, 53);

  // A pet with an empty bag gets nothing; that must not crash or charge items.
  LocalState hungry;
  hungry.item_count = 0;
  hungry.care_item = 4;
  const std::uint32_t hp_before = hungry.hp;
  digiadv::care_action(hungry);
  check(hungry.hp == hp_before, 54);
  check(hungry.item_count == 0, 55);

  // --- choosing a Digitama decides the line ------------------------------
  {
    check(egg_count() >= 10, 70);
    bool every_egg_has_target = true;
    bool every_egg_is_egg = true;
    for (std::size_t i = 0; i < egg_count(); ++i) {
      const char* name = egg_name_at(i);
      if (name == nullptr) continue;
      if (!is_egg_species(name)) every_egg_is_egg = false;
      if (egg_hatch_target(name) == nullptr) every_egg_has_target = false;
    }
    check(every_egg_is_egg, 71);
    check(every_egg_has_target, 72);   // an egg that hatches into nothing is broken
    // NOTE: "Virus Busters Digitama" hatches into Nyaromon, which the data records
    // as Baby II, so one egg skips a stage. That is the source, not a bug here.

    // Two different Digitama must lead to two different babies: that is the whole
    // point of choosing.
    const char* a = nullptr;
    const char* b = nullptr;
    for (std::size_t i = 0; i < egg_count(); ++i) {
      const char* target = egg_hatch_target(egg_name_at(i));
      if (target == nullptr) continue;
      if (a == nullptr) { a = target; continue; }
      const char* x = a;
      const char* y = target;
      while (*x != '\0' && *x == *y) { ++x; ++y; }
      if (*x != *y) { b = target; break; }
    }
    check(b != nullptr, 73);

    // A pet that is not an egg cannot be "chosen" as one.
    LocalState pet;
    set_species(pet, "Agumon");
    check(!choose_egg(pet, "Agumon"), 74);

    // Choosing an egg sets it as the species, keeps the stage at 0 and restarts
    // the hatch clock.
    LocalState fresh;
    fresh.egg_timer_ms = 5000;
    const char* first = egg_name_at(0);
    check(choose_egg(fresh, first), 75);
    check(fresh.stage == 0, 76);
    check(fresh.egg_timer_ms == 0, 77);
    check(fresh.species != nullptr, 78);
    check(fresh.origin_egg_id == 0 && fresh.cursor == 0, 81);
  }

  // --- death leaves no egg chosen, so the player must pick ------------------
  {
    LocalState dead;
    set_species(dead, "Agumon");
    dead.stage = 5;
    dead.origin_egg_id = 4;
    dead.injuries = 15;
    dye_and_reset(dead, EggProduct::DigitalMonsterColor, cfg);
    check(dead.stage == 0, 79);
    check(dead.species == nullptr, 80);   // the picker has to appear
    check(dead.origin_egg_id == 4 && dead.cursor == 4, 82);
  }

  return failures ? 1 : 0;
}
