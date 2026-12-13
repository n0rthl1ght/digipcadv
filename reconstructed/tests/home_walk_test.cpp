#include <cstdint>

#include "digiadv_local.h"

using namespace digiadv;

extern "C" void host_note_failure(unsigned int bit);
static unsigned failures = 0;
static void check(bool condition, unsigned bit) {
  if (condition) return;
  ++failures;
  host_note_failure(bit);
}

extern "C" int run_tests() {
  LocalState pet;
  pet.screen = LocalScreen::Home;
  pet.stage = 1;
  pet.sleeping = false;
  pet.energy = 100;
  pet.pet_walk_rng = 0x12345678u;
  const std::uint32_t gameplay_rng = pet.rng_state;
  int long_stops = 0;
  int interior_stops = 0;
  int first_position = -1;
  bool different_position = false;
  std::uint32_t first_duration = 0;
  bool different_duration = false;
  bool resumed_after_long_stop = false;
  bool had_long_stop = false;

  // 30 minutes at the device's 80 ms home tick. Keep energy full so the
  // No automatic sleep schedule can interrupt this cosmetic-walk test.
  for (int i = 0; i < 22500; ++i) {
    pet.energy = 100;
    const std::uint32_t before = pet.pet_pause_ms;
    tick_home(pet, 80);
    check(pet.pet_left_milli >= 8000 && pet.pet_left_milli <= 184000, 1);
    check(pet.pet_pause_ms <= 60000, 2);  // catches underflow/stuck-at-wall
    if (before == 0 && pet.pet_pause_ms >= 20000) {
      ++long_stops;
      const int position = pet.pet_left_milli / 1000;
      if (position > 8 && position < 184) ++interior_stops;
      if (first_position < 0) first_position = position;
      else if (position != first_position) different_position = true;
      if (first_duration == 0) first_duration = pet.pet_pause_ms;
      else if (pet.pet_pause_ms != first_duration) different_duration = true;
      had_long_stop = true;
    }
    if (had_long_stop && before > 0 && pet.pet_pause_ms == 0) {
      resumed_after_long_stop = true;
      had_long_stop = false;
    }
  }
  check(long_stops >= 3, 3);
  check(interior_stops >= 2 && different_position, 4);
  check(different_duration, 5);
  check(resumed_after_long_stop, 6);
  check(pet.rng_state == gameplay_rng, 7);

  // Sleeping freezes the exact position and direction reached while walking.
  // The remaining walk pause must not underflow or elapse while asleep; only
  // the independent Z timer continues.
  pet.sleeping = true;
  pet.pet_pause_ms = 12345;
  const std::int32_t asleep_x = pet.pet_left_milli;
  const std::int8_t asleep_dir = pet.pet_dir;
  const std::uint32_t z_before = pet.sleep_z_ms;
  for (int i = 0; i < 1000; ++i) tick_home(pet, 80);
  check(pet.pet_left_milli == asleep_x && pet.pet_dir == asleep_dir, 8);
  check(pet.pet_pause_ms == 12345 && pet.pet_hop == 0, 9);
  check(pet.sleep_z_ms == z_before + 80000u, 10);

  // Low stamina is not the same as no stamina: the pet only lies down when the tank is
  // empty. The old threshold of ten points put it to sleep with a tenth left, which read
  // as collapsing early, and it also disagreed with the exhaustion alert that fires at
  // zero alone.
  LocalState rested = pet;
  rested.sleeping = false;
  rested.energy = 10;
  tick_home(rested, 80);
  check(!rested.sleeping, 11);

  LocalState drained = pet;
  drained.sleeping = false;
  drained.energy = 1;
  tick_home(drained, 80);
  check(!drained.sleeping, 12);

  LocalState spent = pet;
  spent.sleeping = false;
  spent.energy = 0;
  tick_home(spent, 80);
  check(spent.sleeping, 13);
  check(!spent.manual_sleep, 14);  // exhaustion sleep, not the player's choice
  return failures ? 1 : 0;
}
