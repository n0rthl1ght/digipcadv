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

namespace {
void run(LocalState& pet, int seconds) {
  for (int i = 0; i < seconds; ++i) tick_sleep(pet, 1000, 1000);
}
}

extern "C" int run_tests() {
  // Sleep is player-controlled at any time; an ignored old bedtime must do nothing.
  LocalState pet; pet.stage = 3;
  set_species(pet, "Agumon");
  pet.clock_seconds = 21u * 3600u;
  pet.mistakes = 0;
  run(pet, 3 * 60 * 60);
  check(!pet.sleeping, 0);
  check(pet.mistakes == 0, 1);
  check(!pet.bedtime_called && pet.bedtime_wait_ms == 0, 2);

  // Going to bed is free. Recovery continues without depending on time of day.
  pet.energy = 20;
  pet.hp = 40;
  toggle_sleep(pet);
  check(pet.sleeping && pet.manual_sleep, 3);
  check(pet.sleep_disturbances == 0 && pet.mistakes == 0, 4);
  run(pet, 60);
  check(pet.energy == 21 && pet.hp == 41, 5);
  check(pet.sleeping, 6);
  pet.hunger_hearts = 0;
  pet.injured = true;
  tick_death_clock(pet, 13u * 3600u * 1000u);
  check(pet.starving_ms == 0 && pet.injured_ms == 0, 11);

  // Waking early by interaction creates a disturbance, never a care mistake.
  toggle_sleep(pet);
  check(!pet.sleeping, 7);
  check(pet.sleep_disturbances == 1, 8);
  check(pet.mistakes == 0, 9);
  check(!disturb_sleep(pet), 10);

  // Full energy and HP end sleep naturally with no disturbance.
  LocalState restored; restored.stage = 3;
  set_species(restored, "Agumon");
  restored.energy = 99;
  restored.hp = 99;
  toggle_sleep(restored);
  run(restored, 60);
  check(restored.energy == 100 && restored.hp == 100, 11);
  check(!restored.sleeping && !restored.manual_sleep, 12);
  check(restored.sleep_disturbances == 0 && restored.mistakes == 0, 13);
  check(restored.energy_full_pause_ms == 60u * 60u * 1000u, 14);
  check(restored.skill_charges == skill_charges_max(restored.stage), 15);

  // A fully rested pet cannot be put to bed at all (owner's call): it would wake on the
  // next tick, so the sleep action refuses rather than flickering.
  {
    LocalState fresh; fresh.stage = 3;
    set_species(fresh, "Agumon");
    fresh.energy = 100;
    fresh.hp = 100;
    check(!can_sleep(fresh), 60);
    toggle_sleep(fresh);
    check(!fresh.sleeping, 61);
    fresh.hp = 99;
    check(can_sleep(fresh), 62);        // one meter short is enough
    toggle_sleep(fresh);
    check(fresh.sleeping, 63);
    run(fresh, 60);                     // hp reaches 100, energy is already there
    check(!fresh.sleeping, 64);         // and rest ends by itself
  }

  // A disturbance only counts while energy or HP is still recovering.
  LocalState partly; partly.stage = 3;
  partly.energy = 100;
  partly.hp = 99;
  toggle_sleep(partly);
  check(disturb_sleep(partly), 16);
  check(partly.sleep_disturbances == 1 && partly.mistakes == 0, 17);

  // Clock fractions and state survive a save/load cycle.
  LocalState odd; odd.stage = 3;
  for (int i = 0; i < 1000; ++i) tick_sleep(odd, 1, 1000);
  check(odd.clock_seconds == 8u * 3600u + 1u, 18);
  std::uint8_t buffer[kSaveSize];
  check(serialize_state(partly, buffer, sizeof(buffer)) == kSaveSize, 19);
  LocalState back; back.stage = 3;
  check(deserialize_state(back, buffer, sizeof(buffer)), 20);
  check(back.sleep_disturbances == 1, 21);
  check(back.bedtime_called == false && back.bedtime_wait_ms == 0, 22);
  return failures ? 1 : 0;
}
