// Evolution gates measured from the device's terminal help page. Libc-free
// host test: builds with the same recipe as the other suites.
#include "digiadv_evolutions.h"
#include "digiadv_local.h"
#include "digiadv_species_catalog.h"
#include "digiadv_jogress.h"
#include "digiadv_battle.h"
#include <cstdint>

using namespace digiadv;

static unsigned long long failures = 0;
extern "C" void host_note_failure(unsigned int bit);

static void check(bool cond, int bit) {
  if (cond) return;
  failures |= (1ull << bit);
  host_note_failure(static_cast<unsigned int>(bit));
}

// A pet has a form, and evolution now changes it — so these gate tests need a
// species whose next-stage branch exists. Bare stage numbers would simply never
// evolve any more, which would make the assertions below pass for the wrong reason.
static void seed_stage(LocalState& s, std::uint8_t stage) {
  static const char* const kByStage[] = {"", "Botamon", "Koromon", "Agumon", "Angemon",
                                         "Andromon", ""};
  if (stage < 7) set_species(s, kByStage[stage]);
  s.stage = stage;
  s.bond = kMoodEvolveMin;   // Mood is gated separately; these cases test the countdown
}

static void tick_gate_seconds(LocalState& state, std::uint8_t stage) {
  const std::uint32_t seconds = gate_info(stage).seconds;
  for (std::uint32_t elapsed = 0; elapsed < seconds; ++elapsed) {
    tick_evolution(state, 1000);
  }
}

static bool same_species(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return false;
  while (*a != '\0' && *a == *b) { ++a; ++b; }
  return *a == *b;
}

// Stage of a species by name, for the tests below.
static std::uint8_t state_stage_of(const char* name) {
  for (std::size_t i = 0; i < sizeof(kSpeciesCatalog) / sizeof(kSpeciesCatalog[0]); ++i) {
    const char* a = kSpeciesCatalog[i].name;
    const char* b = name;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a == *b) return kSpeciesCatalog[i].stage;
  }
  return 0;
}

extern "C" int run_tests() {
  // The egg hatch time was never captured, so the egg must not self-evolve.
  LocalState a;
  a.bond = kMoodEvolveMin;
  for (int i = 0; i < 300 * 60; ++i) tick_evolution(a, 1000);
  check(a.stage == 0, 0);

  // 1 -> 2 uses the model gate with no other requirement.
  LocalState b;
  b.bond = kMoodEvolveMin;
  seed_stage(b, 1);
  tick_gate_seconds(b, 1);
  check(b.stage == 2, 1);

  // Baby I and Baby II never need Mood. The gate starts at Child, where the keeper has
  // had hours to build it; a baby that cannot be evolved because the bar is low was the
  // owner's complaint, so this pins the exemption down for both baby forms.
  {
    LocalState baby1;
    seed_stage(baby1, 1);
    baby1.bond = 0;
    tick_gate_seconds(baby1, 1);
    check(baby1.stage == 2, 140);

    LocalState baby2;
    seed_stage(baby2, 2);
    baby2.bond = 0;
    baby2.training_actions = 1;
    baby2.proficiency = 2;
    baby2.mistakes = 2;
    tick_gate_seconds(baby2, 2);
    check(baby2.stage == 3, 141);
    // Entering Child starts the bar at half, not at zero (owner, 2026-12-10).
    check(baby2.bond == kMoodCarryAfterEvolution, 144);

    // Child is gated: same counters, no Mood, no evolution.
    LocalState child;
    seed_stage(child, 3);
    child.bond = 0;
    child.training_actions = gate_info(3).trainings;
    child.proficiency = gate_info(3).proficiency;
    tick_gate_seconds(child, 3);
    check(child.stage == 3, 142);
    child.bond = kMoodEvolveMin;
    tick_evolution(child, 1000);
    check(child.stage == 4, 143);
  }

  // 2 -> 3 needs the model gate AND its training/proficiency requirements.
  LocalState b2;
  b2.bond = kMoodEvolveMin;
  seed_stage(b2, 2);
  tick_gate_seconds(b2, 2);
  check(b2.stage == 2, 7);           // time alone is not enough
  b2.training_actions = 1;
  b2.proficiency = 2;
  b2.mistakes = 2;
  tick_evolution(b2, 1000);
  check(b2.stage == 3, 2);
  // Counters are stage-local: evolution resets all of them, not just the clock.
  check(b2.training_actions == 0, 9);
  check(b2.proficiency == 0, 10);
  check(b2.mistakes == 0, 11);
  check(b2.stage_timer_ms == 0, 12);

  // Stress at or above the limit freezes the stage clock. Checked over a window
  // shorter than the recovery period, because stress now settles slowly even while
  // the pet is awake — 30 s is inside the first minute, so nothing is relieved yet.
  LocalState c;
  c.bond = kMoodEvolveMin;
  seed_stage(c, 1);
  c.stress = stress_gate_limit();
  for (int i = 0; i < 30; ++i) tick_evolution(c, 1000);
  check(c.stage_timer_ms == 0, 3);

  // And the clock opens again once the stress has settled below the limit.
  LocalState c2;
  c2.bond = kMoodEvolveMin;
  seed_stage(c2, 1);
  c2.stress = stress_gate_limit() + 1;
  for (std::uint32_t i = 0; i < (stress_gate_limit() + 1u) * 60u; ++i) tick_evolution(c2, 1000);
  check(c2.stage_timer_ms > 0, 119);

  // Too many mistakes blocks the transition.
  LocalState d;
  d.bond = kMoodEvolveMin;
  seed_stage(d, 3);
  d.training_actions = 3;
  d.proficiency = 6;
  d.mistakes = 6;  // cap for 3 -> 4 is 5
  tick_gate_seconds(d, 3);
  check(d.stage == 3, 4);
  d.mistakes = 5;
  tick_evolution(d, 1000);
  check(d.stage == 4, 5);

  // The unmeasured gate (5 -> 6) never advances on its own.
  // The top gate (5 -> 6) uses its model duration with 12 trainings, proficiency 30 and
  // at most 10 mistakes.
  LocalState e;
  e.bond = kMoodEvolveMin;
  seed_stage(e, 5);
  e.training_actions = 12;
  e.proficiency = 30;
  e.mistakes = 11;
  tick_gate_seconds(e, 5);
  check(e.stage == 5, 6);            // too many mistakes
  e.mistakes = 10;
  tick_evolution(e, 1000);
  check(e.stage == 5, 8);            // only Jogress edges matched, so do not fallback
  e.mistakes = 0;
  check(next_species_for(e) == nullptr, 126); // Andromon has no solo branch without its battle terms
  tick_evolution(e, 1000);
  check(e.stage == 5, 127);
  e.battles_for_evolution = 15;
  e.battles = 10;
  e.wins = 8;                         // unlock the real 80% solo branch
  check(next_species_for(e) != nullptr && same_species(next_species_for(e), "Hi Andromon"), 128);
  tick_evolution(e, 1000);
  check(e.stage == 6 && same_species(e.species, "Hi Andromon"), 129);

  // Win-ratio gating. The device table has no battle column, so this model is
  // canonical only; thresholds are exercised for both reference guides because
  // they genuinely differ (Digivice 70% tier vs DMC 60% tier).
  check(evolution_chance_permille(850, WinRatioModel::Digivice) == 1000, 13);
  check(evolution_chance_permille(750, WinRatioModel::Digivice) == 700, 14);
  check(evolution_chance_permille(750, WinRatioModel::DigitalMonsterColor) == 500, 15);
  check(evolution_chance_permille(399, WinRatioModel::Digivice) == 0, 16);
  check(evolution_chance_permille(0, WinRatioModel::None) == 1000, 17);

  // A pet with no battles has no win ratio, so a ratio-gated stage never opens. That gate
  // is only for the late forms — a Baby cannot battle, so it must evolve on its timer.
  LocalState f;
  f.bond = kMoodEvolveMin;
  seed_stage(f, 4);
  const auto gate_f = gate_info(4);
  const auto need_f = evolution_min_battles(4, WinRatioModel::Digivice);
  f.stage_timer_ms = gate_f.seconds * 1000u;
  f.proficiency = gate_f.proficiency;
  f.training_actions = gate_f.trainings;
  f.battles_for_evolution = 0;                  // no battles at all
  for (int i = 0; i < 60; ++i) tick_evolution(f, 1000, WinRatioModel::Digivice, need_f);
  check(f.stage == 4, 18);

  // 90% ratio evolves at the gate, and stats split as the guide says: the
  // lifetime ratio survives while the per-stage battle count resets.
  LocalState g;
  g.bond = kMoodEvolveMin;
  seed_stage(g, 1);
  g.battles = 10;
  g.wins = 9;
  g.battles_for_evolution = 3;
  for (std::uint32_t i = 0; i < gate_info(1).seconds; ++i) tick_evolution(g, 1000, WinRatioModel::Digivice, 3);
  check(g.stage == 2, 19);
  check(g.battles == 10 && g.wins == 9, 20);
  check(g.battles_for_evolution == 0, 21);

  // Fewer battles in this stage than required keeps the gate shut.
  LocalState h;
  h.bond = kMoodEvolveMin;
  // A Baby evolves on its timer alone: it cannot battle at all in this build, so a
  // win-ratio gate here would mean it never evolves.
  seed_stage(h, 1);
  for (std::uint32_t i = 0; i < gate_info(1).seconds; ++i) tick_evolution(h, 1000, WinRatioModel::Digivice, 0);
  check(h.stage == 2, 22);

  // A failed chance roll must not be retried every tick.
  // The published 4 -> 5 branches all require an 80% win ratio, and at 80% the whole
  // Digivice tier is certain, so the roll only exists through the last-15 window: an
  // overall 80% with 11 wins in the window is a 60% chance. Seed 2 fails that roll.
  const auto gate4 = gate_info(4);
  const auto need4 = evolution_min_battles(4, WinRatioModel::Digivice);
  const auto seed_late_pet = [&](LocalState& pet) {
    pet.bond = kMoodEvolveMin;
    seed_stage(pet, 4);
    pet.stage_timer_ms = gate4.seconds * 1000u;
    pet.proficiency = gate4.proficiency;
    pet.training_actions = gate4.trainings;
    for (int i = 0; i < 11; ++i) record_battle(pet, true);
    for (int i = 0; i < 4; ++i) record_battle(pet, false);
    pet.battles = 10;
    pet.wins = 8;                          // overall 80%: the branch itself matches
    pet.battles_for_evolution = need4;
  };

  LocalState i2;
  seed_late_pet(i2);
  i2.rng_state = 2;
  for (int i = 0; i < 60; ++i) tick_evolution(i2, 1000, WinRatioModel::Dm20Window, need4);
  check(i2.stage == 4, 23);
  check(i2.evolution_rolled, 24);

  // Seed 1 passes the same 600-permille roll, so the same state does evolve.
  LocalState i3;
  seed_late_pet(i3);
  i3.rng_state = 1;
  for (int i = 0; i < 60; ++i) tick_evolution(i3, 1000, WinRatioModel::Dm20Window, need4);
  check(i3.stage == 5, 25);

  // "Stage V requires battling to reach": only the 4 -> 5 gate asks for battles,
  // and the faithful profile never does.
  check(evolution_min_battles(4, WinRatioModel::Digivice) == kPerfectStageBattles, 26);
  check(evolution_min_battles(3, WinRatioModel::Digivice) == 0, 27);
  check(evolution_min_battles(4, WinRatioModel::None) == 0, 28);

  // Last-15 window, adopted from the Digiflip DM20 rules: 12 of 15 is the same
  // 80% the Digivice guide quotes, and 6 of 15 is its 40% floor.
  check(dm20_stage_v_chance_permille(0) == 0, 29);
  check(dm20_stage_v_chance_permille(5) == 0, 30);      // 5/15 = 33%
  check(dm20_stage_v_chance_permille(6) == 100, 31);     // 6/15 = 40% -> 10%
  check(dm20_stage_v_chance_permille(11) == 600, 32);    // 11/15 -> 60%
  check(dm20_stage_v_chance_permille(12) == 1000, 33);   // 12/15 = 80% -> certain

  // The window keeps only the last 15 results and counts newest-first.
  LocalState w;
  w.bond = kMoodEvolveMin;
  for (int i = 0; i < 15; ++i) record_battle(w, true);
  check(w.battle_history_count == 15, 34);
  check(recent_victories(w) == 15, 35);
  for (int i = 0; i < 12; ++i) record_battle(w, false);
  check(w.battle_history_count == 15, 36);               // window saturates
  check(recent_victories(w) == 3, 37);                   // only the newest 3 wins survive
  check(w.battles_for_evolution == 27, 38);              // per-stage count keeps rising

  // --- branches: the conditions choose the form -------------------------
  // Branches are tested on a species outside the device's own line, because the
  // line is unconditional and (correctly) wins there. Gabumon flips branch with
  // Condition: 0-2 hearts -> Angemon, 4 -> Vegimon.
  {
    LocalState clean;
    clean.bond = kMoodEvolveMin;
    set_species(clean, "Gabumon");
    clean.mistakes = 0;
    clean.training_actions = 20;
    const char* to = next_species_for(clean);
    check(to != nullptr && same_species(to, "Angemon"), 80);

    LocalState messy;

    messy.bond = kMoodEvolveMin;
    set_species(messy, "Gabumon");
    messy.mistakes = 4;              // Condition hearts are one per care mistake
    messy.training_actions = 20;
    const char* other = next_species_for(messy);
    check(other != nullptr && same_species(other, "Vegimon"), 81);
  }

  // The line's edges now carry the conditions other products state for the same
  // pair (the owner: "безличные надо убрать — они уже есть в другом наборе"), so
  // even our own line branches on real counters.
  {
    LocalState trained;
    trained.bond = kMoodEvolveMin;
    set_species(trained, "Agumon");
    trained.stage = 3;
    trained.mistakes = 0;
    trained.training_actions = 40;      // 32+ trainings is Greymon's own requirement
    const char* to = next_species_for(trained);
    check(to != nullptr && same_species(to, "Greymon"), 82);

    // Without the trainings the same form takes the other branch for the same
    // care-mistake band, which is Devimon in the Digital Monster Color data.
    LocalState lazy;
    lazy.bond = kMoodEvolveMin;
    set_species(lazy, "Agumon");
    lazy.stage = 3;
    lazy.mistakes = 0;
    lazy.training_actions = 0;
    const char* other = next_species_for(lazy);
    check(other != nullptr && same_species(other, "Devimon"), 83);
  }

  // A pair nobody states conditions for keeps its bare edge: Greymon -> Metal
  // Greymon is the device's own line and has no published requirements anywhere.
  {
    LocalState mid;
    mid.bond = kMoodEvolveMin;
    set_species(mid, "Greymon");
    mid.stage = 4;
    // The hand-added "Metal Greymon" form is gone: only the two published ones exist, so
    // Greymon must lead to one of them and never to a name the catalogue does not have.
    // The published branch wants 15+ battles in this form and an 80% win ratio.
    mid.battles_for_evolution = 15;
    mid.battles = 20;
    mid.wins = 17;
    const char* to = next_species_for(mid);
    check(to != nullptr, 84);
    check(to != nullptr && (same_species(to, "Metal Greymon (Virus)") ||
                            same_species(to, "Metal Greymon (Vaccine)")), 120);
  }

  // Jogress targets are never ordinary/forced evolution branches. They must be
  // reached through the Partner menu, which validates the second Digimon.
  {
    for (std::size_t i = 0; i < jogress_rule_count(); ++i) {
      const JogressRule& rule = kJogressRules[i];
      LocalState pet;
      pet.bond = kMoodEvolveMin;
      if (!set_species(pet, rule.from)) continue;
      const BattleForm* target = battle_form_by_name(rule.to);
      if (target == nullptr || target->stage != pet.stage + 1) continue;
      // One pair can be both a fusion and a plain evolution (Garurumon -> Metal Mamemon
      // on Ver.2), so only a pair with no takeable row must be blocked and unreachable.
      bool plain_row = false;
      for (std::size_t k = 0; k < evolution_rule_count(); ++k) {
        const EvolutionRule& er = kEvolutionRules[k];
        if (!same_species(er.from, rule.from) || !same_species(er.to, rule.to))
          continue;
        if ((er.flags & 0x400u) == 0 && (er.flags & 0x80u) == 0) plain_row = true;
      }
      if (!plain_row) {
        check(evolution_rule_is_blocked(rule.from, rule.to), 123);
        check(!evolution_rule_matches(pet, rule.from, rule.to), 124);
        const char* selected = next_species_for(pet);
        check(selected == nullptr || !same_species(selected, rule.to), 125);
      } else {
        check(!evolution_rule_is_blocked(rule.from, rule.to), 123);
      }
    }
  }

  // The gate opening really swaps the form, and the stage-local counters reset.
  {
    LocalState pet;
    pet.bond = kMoodEvolveMin;
    set_species(pet, "Koromon");
    pet.stage = 2;
    pet.stage_timer_ms = gate_info(pet.stage).seconds * 1000u;
    pet.mistakes = 1;
    pet.training_actions = 4;
    pet.proficiency = 2;      // the 2 -> 3 gate wants 1 training and proficiency 2
    tick_evolution(pet, 1000);
    check(pet.species != nullptr && same_species(pet.species, "Agumon"), 84);
    check(pet.stage == 3, 85);
    check(pet.mistakes == 0 && pet.training_actions == 0, 86);
  }

  // No matching branch means the pet waits rather than inventing a form.
  {
    LocalState stuck;
    stuck.bond = kMoodEvolveMin;
    set_species(stuck, "Agumon");
    stuck.stage = 7;                       // nothing evolves past this
    const char* to = next_species_for(stuck);
    check(to == nullptr, 87);
  }

  // --- unmodelled conditions must block an edge, not be stripped -----------
  // The generator marks a rule BLOCKED when its source carries a requirement the
  // model cannot judge. Stripping that requirement instead would turn a
  // conditional branch into an unconditional one, and unconditional branches are
  // the fallback — so a form could be reached through a condition nobody checked.
  {
    int blocked = 0;
    bool never_chosen = true;
    for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
      if ((kEvolutionRules[i].flags & 0x80u) == 0) continue;
      ++blocked;
      const EvolutionRule& rule = kEvolutionRules[i];
      LocalState probe;
      probe.bond = kMoodEvolveMin;
      if (!set_species(probe, rule.from)) continue;
      // Give it every advantage: the gate is passed and every counter is generous.
      probe.stage = static_cast<std::uint8_t>(state_stage_of(rule.from));
      probe.mistakes = 0;
      probe.training_actions = 999;
      probe.battles_for_evolution = 999;
      probe.sleep_disturbances = 0;
      probe.wins = 99;
      probe.battles = 100;
      const char* picked = next_species_for(probe);
      if (picked != nullptr && same_species(picked, rule.to)) never_chosen = false;
    }
    // No edge is blocked any more: quest mode and Mode forms are excluded by
    // decision (listed in data/reports/excluded-evolutions.md), and every other
    // requirement is now evaluable. This assertion is a tripwire — if a future
    // data import brings a requirement the model cannot judge, the generator will
    // mark it blocked and this count becomes non-zero, which fails the suite and
    // forces a decision instead of silently shrinking a rule set.
    check(blocked == 0, 88);
    check(never_chosen, 89);
  }

  // --- version-slot conditions are checked, not guessed --------------------
  // Slots are now a count of human battles (owner: 1 for slot 6, 5 for slot 7), so
  // the test walks every unblocked slot-gated rule and requires that at least one
  // of them actually responds to the slot state. A single hardcoded rule is brittle:
  // regeneration reorders the table and another branch can win.
  {
    int gated = 0;
    bool any_response = false;
    for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
      const EvolutionRule& rule = kEvolutionRules[i];
      if (rule.slot_index == 0 || (rule.flags & 0x80u) != 0) continue;
      ++gated;
      LocalState locked;
      locked.bond = kMoodEvolveMin;
      if (!set_species(locked, rule.from)) continue;
      locked.stage = state_stage_of(rule.from);
      locked.mistakes = 0;
      locked.training_actions = 999;
      locked.battles_for_evolution = 999;
      locked.wins = 99;
      locked.battles = 100;
      locked.slots_unlocked = 0;
      LocalState unlocked = locked;
      unlocked.slots_unlocked = 3;      // both slots open
      const char* a = next_species_for(locked);
      const char* b = next_species_for(unlocked);
      const bool locked_takes = a != nullptr && same_species(a, rule.to);
      const bool unlocked_takes = b != nullptr && same_species(b, rule.to);
      if (locked_takes != unlocked_takes) any_response = true;
    }
    check(gated > 0, 90);              // the data has slot-gated edges
    check(any_response, 91);           // and the gate changes what evolves
  }

  // --- Condition and Effort come from the counters the owner named ---------
  {
    LocalState pet;
    pet.bond = kMoodEvolveMin;
    set_species(pet, "Agumon");
    pet.mistakes = 0;
    check(condition_hearts(pet) == 0, 92);
    pet.mistakes = 2;
    check(condition_hearts(pet) == 2, 93);   // one heart PER care mistake
    pet.mistakes = 9;
    check(condition_hearts(pet) == 4, 94);   // capped at four

    LocalState trained;

    trained.bond = kMoodEvolveMin;
    set_species(trained, "Agumon");
    check(effort_hearts(trained) == 0, 95);
    trained.training_actions = 10;
    check(effort_hearts(trained) == 1, 96);  // one heart per ten actions
    trained.training_actions = 0;
    trained.battles_for_evolution = 25;
    check(effort_hearts(trained) == 2, 97);  // battles count toward effort too
    trained.training_actions = 40;
    trained.battles_for_evolution = 40;
    check(effort_hearts(trained) == 4, 98);  // capped at four
  }

  // --- slots open on human battles, not on the first link battle ----------
  {
    LocalState pet;
    pet.bond = kMoodEvolveMin;
    set_species(pet, "Agumon");
    pet.slots_unlocked = 0;
    record_link_battle(pet);
    check(slot_unlocked(pet, 6), 99);        // first human battle opens slot 6
    check(!slot_unlocked(pet, 7), 100);      // but not slot 7
    for (int i = 0; i < 3; ++i) record_link_battle(pet);
    check(!slot_unlocked(pet, 7), 101);      // four battles is not enough
    record_link_battle(pet);
    check(slot_unlocked(pet, 7), 102);       // the fifth opens slot 7
  }

  // --- a branch belongs to the Digitama family that publishes it ----------
  // Gabumon from a Ver.2 egg has only the Digital Monster Color routes; a Pendulum-born
  // Gabumon has only the Pendulum ones. The screen says which, and the model refuses the
  // other family outright.
  {
    LocalState from_dmc;
    set_species(from_dmc, "Gabumon");
    from_dmc.bond = kMoodEvolveMin;
    from_dmc.origin_egg_id = 1;                    // Ver.2
    from_dmc.training_actions = 48;                // Kabuterimon's Ver.1-5 bound
    from_dmc.mistakes = 0;
    check(evolution_rule_matches(from_dmc, "Gabumon", "Kabuterimon"), 145);
    check(!evolution_rule_matches(from_dmc, "Gabumon", "Leomon"), 146);   // Pendulum

    LocalState from_penc = from_dmc;
    from_penc.origin_egg_id = 5;                   // Nature Spirits
    check(!evolution_rule_matches(from_penc, "Gabumon", "Kabuterimon"), 147);

    // An unknown lineage stays permissive instead of locking every branch.
    LocalState unknown = from_dmc;
    unknown.origin_egg_id = 0xFF;
    check(evolution_rule_matches(unknown, "Gabumon", "Kabuterimon"), 148);
  }

  // --- a curated edge belongs to one exact Digitama ----------------------
  // Mokumon is Baby I on both Nightmare Soldiers (3-00) and Celestial Walker (8-00).
  // The Celestial Walker line continues into Sunmon and Coronamon; scoping those edges
  // only by the Pendulum family let the Nightmare Soldiers pet walk the same path, and
  // the owner hatched Coronamon out of the wrong egg.
  {
    LocalState celestial;
    set_species(celestial, "Mokumon");
    celestial.stage = 2;
    celestial.origin_egg_id = 11;                  // Celestial Walker
    check(evolution_rule_matches(celestial, "Mokumon", "Sunmon"), 149);

    LocalState nightmare = celestial;
    nightmare.origin_egg_id = 7;                   // Nightmare Soldiers
    check(!evolution_rule_matches(nightmare, "Mokumon", "Sunmon"), 150);
    check(next_species_for(nightmare) == nullptr ||
          !same_species(next_species_for(nightmare), "Coronamon"), 151);

    // The lookup that names the egg for a legacy save follows the same scope.
    check(egg_id_for_species("Coronamon") == 11, 152);
    check(egg_id_for_species("Sunmon") == 11, 153);
  }

  // --- two equally good branches are a real choice ------------------------
  // Coronamon publishes Firamon and Leomon with no conditions at all. Taking the first
  // matching row forever meant the card listed two forms and the pet always became the
  // same one, so the second route could never happen.
  {
    LocalState tied;
    set_species(tied, "Coronamon");
    tied.stage = 3;
    tied.origin_egg_id = 11;                       // Celestial Walker
    const char* first = next_species_for(tied, 0); // what the card previews
    const char* second = next_species_for(tied, 1);
    check(same_species(first, "Firamon"), 154);
    check(same_species(second, "Leomon"), 155);
    check(!same_species(first, second), 156);
  }

  // --- one pair can be an evolution and a fusion at once -------------------
  // Garurumon -> Metal Mamemon is a Ver.2 evolution (15+ battles, 80% wins) and a
  // Virus Busters fusion. Judging the pair by name hid the evolution for a Ver.2 pet,
  // so its EVOLUTION card listed nothing it could take.
  {
    LocalState ver2;
    set_species(ver2, "Garurumon");
    ver2.stage = 4;
    ver2.origin_egg_id = 1;                        // Ver.2
    ver2.bond = kMoodEvolveMin;
    ver2.battles_for_evolution = 15;
    ver2.battles = 20;
    ver2.wins = 17;                                // 85%
    const char* branch = next_species_for(ver2);
    check(branch != nullptr && same_species(branch, "Metal Mamemon"), 157);
    check(evolution_rule_matches(ver2, "Garurumon", "Metal Mamemon"), 158);

    // The fusion row for the same pair never becomes an automatic branch.
    for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
      const EvolutionRule& r = kEvolutionRules[i];
      if (!same_species(r.from, "Garurumon") || !same_species(r.to, "Metal Mamemon")) continue;
      if ((r.flags & 0x400u) == 0) continue;       // the fusion row
      LocalState s = ver2;
      check(!evolution_rule_matches(s, r), 159);
    }
  }

  // --- a dual-stage form is counted by its own Digitama family -------------
  // Whamon is an Adult on Ver.2 and a Perfect on the Pendulum. With one catalog stage the
  // DMC pet stood a stage too high and had no row forward at all.
  {
    LocalState ver2;
    set_species(ver2, "Whamon");
    ver2.origin_egg_id = 1;                        // Ver.2: Adult
    ver2.stage = 4;
    ver2.bond = kMoodEvolveMin;
    ver2.battles_for_evolution = 15;
    ver2.battles = 20;
    ver2.wins = 17;
    const char* forward = next_species_for(ver2);
    check(forward != nullptr && same_species(forward, "Metal Mamemon"), 160);

    LocalState pendulum;
    set_species(pendulum, "Whamon");
    pendulum.origin_egg_id = 6;                    // Deep Savers: Perfect
    pendulum.stage = 5;
    pendulum.bond = kMoodEvolveMin;
    pendulum.battles_for_evolution = 15;
    pendulum.battles = 20;
    pendulum.wins = 17;
    pendulum.mistakes = 1;                         // Marin Angemon asks for Condition 1+
    const char* up = next_species_for(pendulum);
    check(up != nullptr, 161);
  }

  // --- quest mode is replaced by 20+ battles against a real person --------
  // Eight Pendulum edges used to read "Clear Area F of Quest Mode as <species>".
  // Quest mode is cut, so the owner replaced that requirement with a count of
  // human battles. The gate must actually gate: 19 is not enough, 20 is.
  {
    const EvolutionRule* gated = nullptr;
    int gated_count = 0;
    for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
      if ((kEvolutionRules[i].flags & 0x200u) == 0) continue;   // bit 9 = link battles
      // A fusion row carries the same terms but is executed from the Partner screen,
      // so it can never be the row this test drives through the stage clock.
      if (evolution_requires_jogress(kEvolutionRules[i].from, kEvolutionRules[i].to)) continue;
      ++gated_count;
      if (gated == nullptr) gated = &kEvolutionRules[i];
    }
    check(gated_count >= 8, 103);       // the eight quest edges are back as battles
    if (gated != nullptr) {
      LocalState pet;
      pet.bond = kMoodEvolveMin;
      if (set_species(pet, gated->from)) {
        // The counter is per form: the lifetime count only opens version slots.
        // Checked on the row itself: a pair can carry several alternative rows now, so
        // asking which branch wins overall would test the scoring order instead of the
        // gate.
        pet.link_battles_form = static_cast<std::uint16_t>(gated->link_min - 1);
        check(!evolution_rule_matches(pet, *gated), 104);   // one battle short is short
        pet.link_battles_form = gated->link_min;
        check(evolution_rule_matches(pet, *gated), 105);    // the threshold unlocks it

        // The per-form counter resets where the other per-form counters reset,
        // while the lifetime count survives because the version slots depend on it.
        LocalState evolving;
        evolving.bond = kMoodEvolveMin;
        set_species(evolving, "Greymon");      // -> Metal Greymon, unconditional edge
        evolving.stage = 4;
        evolving.stage_timer_ms = gate_info(4).seconds * 1000u;
        evolving.proficiency = 30;
        evolving.training_actions = 12;
        evolving.mistakes = 0;
        evolving.battles_for_evolution = 15;
        evolving.battles = 20;
        evolving.wins = 17;
        evolving.evolution_rolled = true;      // the chance roll already passed
        evolving.link_battles = 7;
        evolving.link_battles_form = 7;
        tick_evolution(evolving, 1000);
        check(evolving.stage == 5, 106);            // it really evolved
        check(evolving.link_battles_form == 0, 107); // per-form counter cleared
        check(evolving.link_battles == 7, 108);      // lifetime kept for the slots
      }
    }
  }

  // --- effort values survive evolution but not death ----------------------
  {
    LocalState pet;
    pet.bond = kMoodEvolveMin;
    set_species(pet, "Greymon");
    pet.stage = 4;
    pet.stat_pool[0] = 40;
    pet.stat_pool[3] = 25;
    pet.ev[2] = 17;
    pet.stage_timer_ms = gate_info(pet.stage).seconds * 1000u;
    pet.proficiency = 30;
    pet.training_actions = 12;
    pet.battles_for_evolution = 15;
    pet.battles = 20;
    pet.wins = 17;
    pet.evolution_rolled = true;
    tick_evolution(pet, 1000);
    check(pet.stage == 5, 109);              // it evolved
    check(pet.stat_pool[0] == 40, 110);      // the effort stays on the Digimon
    check(pet.stat_pool[3] == 25, 111);
    check(pet.ev[2] == 17, 112);

    // A new life does not inherit the previous one's training.
    dye_and_reset(pet, EggProduct::DigitalMonsterColor, EggConfig{});
    check(pet.stat_pool[0] == 0, 113);
    check(pet.ev[2] == 0, 114);
  }

  // --- and they survive a save, which they never used to -------------------
  {
    LocalState pet;
    pet.bond = kMoodEvolveMin;
    set_species(pet, "Agumon");
    pet.stat_pool[1] = 33;
    pet.ev[5] = 12;
    std::uint8_t buffer[kSaveSize];
    check(serialize_state(pet, buffer, sizeof(buffer)) == kSaveSize, 115);
    LocalState back;
    back.bond = kMoodEvolveMin;
    check(deserialize_state(back, buffer, sizeof(buffer)), 116);
    check(back.stat_pool[1] == 33, 117);
    check(back.ev[5] == 12, 118);
  }

  // Regression: a Baby that satisfied its 3-minute gate must actually have a branch to
  // walk into. Without this the pet silently waits forever and the owner sees "no
  // evolution from Baby".
  {
    LocalState baby;
    baby.bond = kMoodEvolveMin;
    baby.stage = 1;
    set_species(baby, "Botamon");
    baby.stage_timer_ms = gate_info(baby.stage).seconds * 1000u;
    baby.mistakes = 0;
    baby.proficiency = 0;
    baby.training_actions = 0;
    check(next_species_for(baby) != nullptr, 119);
  }

  // Regression: a Baby whose species has no scraped branch must still evolve through the
  // app's canonical line instead of waiting forever (owner saw EVO 199/180s, no form).
  {
    static const char* const kLine[7] = {"Digi-Egg", "Botamon", "Koromon", "Agumon",
                                         "Greymon", "MetalGreymon", "WarGreymon"};
    set_evolution_fallback(kLine, 7);
    LocalState baby;
    baby.bond = kMoodEvolveMin;
    set_species(baby, "Tomorimon");
    baby.stage_timer_ms = gate_info(baby.stage).seconds * 1000u;
    baby.sleeping = false;
    baby.injured = false;
    baby.stress = 0;
    const std::uint8_t before = baby.stage;
    tick_evolution(baby, 0);
    check(baby.stage == before + 1, 120);
    check(baby.species != nullptr && baby.species[0] != '\0', 121);
  }

  // The app runs with the Digivice win-ratio model. A Baby must still evolve on its gate
  // alone: no battles means a 0% ratio, which used to cancel the transition outright.
  {
    LocalState baby;
    baby.bond = kMoodEvolveMin;
    set_species(baby, "Tomorimon");
    set_evolution_fallback(nullptr, 0);
    baby.stage_timer_ms = gate_info(baby.stage).seconds * 1000u;
    const std::uint8_t before = baby.stage;
    tick_evolution(baby, 0, WinRatioModel::Digivice, 0);
    check(baby.stage == before + 1, 122);
  }

  // --- Mood gates evolution from stage III on ---------------------------
  {
    // Everything the gate wants except Mood: the stage must hold.
    LocalState moody;
    seed_stage(moody, 3);
    moody.proficiency = gate_info(3).proficiency;
    moody.training_actions = gate_info(3).trainings;
    moody.mistakes = 0;
    moody.bond = kMoodEvolveMin - 1;
    for (std::uint32_t i = 0; i < gate_info(3).seconds; ++i) tick_evolution(moody, 1000);
    check(moody.stage == 3, 130);

    // One point more and the same pet evolves.
    moody.bond = kMoodEvolveMin;
    tick_evolution(moody, 1000);
    check(moody.stage == 4, 131);
    // The new form inherits part of the bond but must earn the rest again.
    check(moody.bond == kMoodCarryAfterEvolution, 132);
    check(moody.bond_decay_ms == 0 && moody.bond_mistake_seen == 0, 133);

    // The early gates are not gated on Mood: a Baby with none still evolves.
    LocalState baby2;
    seed_stage(baby2, 2);
    baby2.bond = 0;
    baby2.proficiency = gate_info(2).proficiency;
    baby2.training_actions = gate_info(2).trainings;
    for (std::uint32_t i = 0; i < gate_info(2).seconds + 1u; ++i) tick_evolution(baby2, 1000);
    check(baby2.stage == 3, 134);
  }

  // --- Mood decays with awake time and care mistakes ---------------------
  {
    NeedsConfig cfg;
    cfg.hunger_interval_ms = 1000;
    LocalState pet;
    seed_stage(pet, 3);
    pet.bond = 100;
    pet.hunger_hearts = 100;
    // Two awake hours cost kMoodDecayPerPeriod points (2 since the owner's retune).
    tick_needs(pet, kMoodDecayPeriodMs, cfg);
    check(pet.bond == 100 - kMoodDecayPerPeriod, 135);
    // Sleeping pets do not lose Mood.
    pet.sleeping = true;
    tick_needs(pet, kMoodDecayPeriodMs * 4u, cfg);
    check(pet.bond == 100 - kMoodDecayPerPeriod, 136);
    pet.sleeping = false;
    // A new care mistake costs kMoodMistakePenalty, and only once per mistake.
    pet.mistakes = 1;
    tick_needs(pet, 1000, cfg);
    const std::uint32_t after_decay = 100 - kMoodDecayPerPeriod;
    check(pet.bond == after_decay - kMoodMistakePenalty, 137);
    tick_needs(pet, 1000, cfg);
    check(pet.bond == after_decay - kMoodMistakePenalty, 138);
    // A form reset zeroes the mistake counter; the mark follows instead of charging
    // the same mistakes again.
    pet.mistakes = 0;
    tick_needs(pet, 1000, cfg);
    check(pet.bond == after_decay - kMoodMistakePenalty, 139);
    pet.mistakes = 1;
    tick_needs(pet, 1000, cfg);
    check(pet.bond == after_decay - 2 * kMoodMistakePenalty, 140);
  }

  return failures ? 1 : 0;
}
