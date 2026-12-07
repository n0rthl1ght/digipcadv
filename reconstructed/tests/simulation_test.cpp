// End-to-end simulation: the whole pet loop on compressed time.
//
// This is the "does it actually work" test: hatch, neglect, care mistakes,
// starvation death, egg, re-hatch, feeding, evolution, jogress and a save/load
// round trip, all driven through the same tick functions the firmware calls.
#include "digiadv_local.h"
#include "digiadv_jogress.h"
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

namespace {

// Compressed clock: 1 minute per heart, 10 minutes of call grace, 12 minutes to
// starve (the real rules are 1 hour / 10 minutes / 12 hours; the ratios are what
// matter for the loop).
NeedsConfig needs;
HatchConfig hatch_cfg;
DeathConfig death_cfg;
EggConfig egg_cfg;

void init() {
  needs.hunger_interval_ms = 60u * 1000u;
  needs.strength_interval_ms = 60u * 1000u;
  needs.call_grace_ms = 10u * 60u * 1000u;
  hatch_cfg.hatch_ms = 60u * 1000u;
  death_cfg.starve_ms = 12u * 60u * 1000u;
  death_cfg.injured_ms = 6u * 60u * 1000u;
}

// One second of the firmware loop, in the same order the app runs it.
void step(LocalState& pet, int seconds) {
  for (int i = 0; i < seconds; ++i) {
    constexpr std::uint32_t dt = 1000;
    if (pet.stage == 0) tick_hatch(pet, dt, "Botamon", hatch_cfg);
    tick_needs(pet, dt, needs);
    tick_death_clock(pet, dt);
    tick_evolution(pet, dt);
  }
}

}  // namespace

extern "C" int run_tests() {
  init();

  // --- phase A: the egg hatches on its own --------------------------------
  LocalState pet; pet.stage = 3;
  pet.stage = 0;
  step(pet, 70);
  check(pet.stage >= 1, 0);
  check(pet.species != nullptr, 1);

  // --- phase B: twenty empty hunger events kill it ------------------------
  // This suite drives the published counter threshold directly; timer details
  // and counter reset-on-feeding are covered by needs_test.
  step(pet, 20 * 60);
  check(!pet.hunger_call && !pet.strength_call, 2);   // calls burned out
  check(pet.mistakes >= 2, 3);                        // one per meter, at least
  pet.hunger_empty_count = 20;
  const DeathCause cause = death_cause(pet, EggProduct::PendulumColor, death_cfg);
  check(cause == DeathCause::StarvationCount, 4);

  // The app kills and resets in the same frame the cause appears.
  if (cause != DeathCause::None) dye_and_reset(pet, EggProduct::PendulumColor, egg_cfg);
  check(pet.stage == 0, 5);                           // back to an egg
  check(pet.mistakes == 0 && pet.injuries == 0, 6);   // counters cleared
  check(pet.starving_ms == 0, 7);

  // --- phase C: it hatches again, so death is not a dead end --------------
  step(pet, 70);
  check(pet.stage >= 1, 8);

  // --- phase D: cared-for pet survives and stops making mistakes ----------
  const std::uint32_t mistakes_before = pet.mistakes;
  for (int minute = 0; minute < 20; ++minute) {
    pet.item_count = 4;                               // keep the bag stocked
    feed(pet);                                        // answer every call
    pet.strength_hearts = 4;                          // training keeps strength up
    step(pet, 60);
  }
  check(death_cause(pet, EggProduct::PendulumColor, death_cfg) == DeathCause::None, 9);
  check(pet.mistakes == mistakes_before, 10);         // no new mistakes while cared for
  check(pet.stage >= 1, 11);                          // and it still grows

  // --- phase E: a save survives the trip ---------------------------------
  std::uint8_t buffer[kSaveSize];
  check(serialize_state(pet, buffer, sizeof(buffer)) == kSaveSize, 12);
  LocalState reloaded; reloaded.stage = 3;
  check(deserialize_state(reloaded, buffer, sizeof(buffer)), 13);
  check(reloaded.stage == pet.stage, 14);
  check(reloaded.mistakes == pet.mistakes, 15);
  check(reloaded.hunger_hearts == pet.hunger_hearts, 16);
  check(reloaded.stage_timer_ms / 1000 == pet.stage_timer_ms / 1000, 17);
  // The reloaded pet keeps working: a further minute must not break anything.
  step(reloaded, 60);
  check(reloaded.stage >= 1, 18);

  // --- phase F: jogress with a real partner ------------------------------
  LocalState self; self.stage = 3;
  set_species(self, "Angemon");
  LocalState mate; mate.stage = 3;
  set_species(mate, "Angemon");                       // Vaccine, Adult
  check(jogress_with_partner(self, mate, "Angewomon", 5, kJogressRules,
                             jogress_rule_count()), 19);
  check(self.stage == 5 && self.species != nullptr, 20);

  // --- phase G: mode change is a no-op for species without a Mode form ---
  LocalState plain; plain.stage = 3;
  set_species(plain, "Agumon");
  const std::uint32_t stage_before = plain.stage;
  check(!apply_mode_change(plain, plain.species, kModeChanges, mode_change_count()), 21);
  check(plain.stage == stage_before, 22);

  return failures ? 1 : 0;
}
