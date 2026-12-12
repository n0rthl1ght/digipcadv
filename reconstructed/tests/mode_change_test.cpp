// Mode Change is a device action, not a raised-state gate: no counters, no time,
// no battles. Libc-free host test, same recipe as the other suites.
#include "digiadv_local.h"
#include "digiadv_evolutions.h"
#include "digiadv_mode_changes.h"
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
  // A rule table passed in, never a hardcoded species name.
  static const ModeChangeRule rules[] = {
      {"Erlangmon", "Erlangmon: Blast Mode", 6, 7},
      {"Ravmon", "Ravmon: Burst Mode", 6, 7},
  };
  constexpr std::size_t count = sizeof(rules) / sizeof(rules[0]);

  // Known species: stage advances 6 -> 7 and the mode form is remembered.
  LocalState a;
  a.stage = 6;
  a.stage_timer_ms = 12345;
  a.training_actions = 3;
  a.proficiency = 9;
  a.mistakes = 2;
  check(apply_mode_change(a, "Erlangmon", rules, count), 0);
  check(a.stage == 7, 1);
  check(a.mode_form && a.mode_form[0] == 'E', 2);
  // Instant action: the raising counters must survive untouched.
  check(a.stage_timer_ms == 12345, 3);
  check(a.training_actions == 3 && a.proficiency == 9 && a.mistakes == 2, 4);

  // Unknown species changes nothing.
  LocalState b;
  b.stage = 6;
  check(!apply_mode_change(b, "Agumon", rules, count), 5);
  check(b.stage == 6 && b.mode_form == nullptr, 6);

  // Matching is exact: a prefix or a different case must not trigger it.
  LocalState c;
  c.stage = 6;
  check(!apply_mode_change(c, "Erlang", rules, count), 7);
  check(!apply_mode_change(c, "erlangmon", rules, count), 8);

  // Null inputs are tolerated rather than crashing.
  LocalState d;
  check(!apply_mode_change(d, nullptr, rules, count), 9);
  check(!apply_mode_change(d, "Erlangmon", nullptr, count), 10);
  check(!apply_mode_change(d, "Erlangmon", rules, 0), 11);

  // A real rule from the generated table: the species must become the Mode form,
  // otherwise sprites and Jogress lookups keep the old name at stage 7.
  check(mode_change_count() >= 4, 12);
  LocalState real;
  check(set_species(real, kModeChanges[0].from), 13);
  const char* from_name = real.species;
  check(apply_mode_change(real, from_name, kModeChanges, mode_change_count()), 14);
  check(real.stage == kModeChanges[0].to_stage, 15);
  check(real.mode_form == kModeChanges[0].to, 16);
  check(real.species == kModeChanges[0].to, 17);   // species follows the form

  // --- the M action is the ONLY way into a Mode form ---------------------
  // Owner: "mode формы оставляем по нажатию буквы M". So the timed evolution graph
  // must never target a Mode form — if it did, a pet could reach it by waiting.
  {
    static_assert(sizeof(kEvolutionRules) > 0, "evolution table must exist");
    int mode_targets = 0;
    for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
      for (std::size_t m = 0; m < mode_change_count(); ++m) {
        const char* a = kEvolutionRules[i].to;
        const char* b = kModeChanges[m].to;
        while (*a != '\0' && *a == *b) { ++a; ++b; }
        if (*a == *b) ++mode_targets;
      }
    }
    check(mode_targets == 0, 40);

    // Every rule's `from` is offered by has_mode_change, and a normal species is not.
    bool all_offered = true;
    for (std::size_t m = 0; m < mode_change_count(); ++m) {
      if (!has_mode_change(kModeChanges[m].from)) all_offered = false;
    }
    check(all_offered, 41);
    check(!has_mode_change("Agumon"), 42);

    // The action itself lands on stage 7 and on the named form.
    LocalState pet;
    set_species(pet, "Erlangmon");
    pet.stage = 6;
    check(apply_mode_change(pet, pet.species, kModeChanges, mode_change_count()), 43);
    check(pet.stage == 7, 44);
    const char* want = "Erlangmon: Blast Mode";
    const char* got = pet.species;
    while (got != nullptr && *want != '\0' && *want == *got) { ++want; ++got; }
    check(got != nullptr && *want == *got, 45);
    // And nothing evolves onward from there: 7 is the top of the graph.
    check(next_species_for(pet) == nullptr, 46);

    // Owner decision 2026-12-12: Apollomon has a Mode Change into Apollomon Whispered.
    // The Celestial Walker card is a stub, so the route comes from the curated file.
    LocalState apollo;
    set_species(apollo, "Apollomon");
    apollo.stage = 6;
    check(has_mode_change("Apollomon"), 47);
    check(apply_mode_change(apollo, apollo.species, kModeChanges, mode_change_count()), 48);
    check(apollo.stage == 7, 49);
    const char* want_whispered = "Apollomon Whispered";
    const char* got_whispered = apollo.species;
    while (got_whispered != nullptr && *want_whispered != '\0' && *want_whispered == *got_whispered) {
      ++want_whispered;
      ++got_whispered;
    }
    check(got_whispered != nullptr && *want_whispered == *got_whispered, 50);
  }

  return failures ? 1 : 0;
}
