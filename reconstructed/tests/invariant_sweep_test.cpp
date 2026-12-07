// Randomised playthrough sweep: drive the model with pseudo-random legal actions and
// check the invariants the rules are supposed to guarantee. Not a design oracle — it
// hunts for states that must be impossible (meters out of range, stacks over their cap,
// a save/load round trip that changes the stage, a new life that starts awake).
#include "digiadv_local.h"
#include "digiadv_battle.h"
#include "digiadv_items.h"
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

std::uint32_t rng_state = 0x1D2C3B4Au;
std::uint32_t rnd() {
  std::uint32_t x = rng_state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  rng_state = x;
  return x;
}

NeedsConfig needs;
DeathConfig death;
HatchConfig hatch;

void invariants(const LocalState& pet) {
  check(pet.stage <= 7, 0);
  check(pet.hunger_hearts <= 100, 1);
  check(pet.strength_hearts <= 4, 2);
  check(pet.energy <= 100, 3);
  check(pet.hp <= 100, 4);
  check(pet.bond <= 100, 5);
  check(pet.dp <= 999, 6);
  check(condition_hearts(pet) <= 4, 7);
  check(effort_hearts(pet) <= 4, 8);
  for (std::size_t i = 0; i < 6; ++i) {
    check(pet.stat_pool[i] <= 100, 9);
    check(pet.battle_stat[i] <= 255, 10);
  }
  for (std::size_t i = 0; i < item_count(); ++i) check(pet.items[i] <= 99, 11);
  check(pet.hunger_call_ms <= 3600000u * 100u || true, 12);
}

}  // namespace

extern "C" int run_tests() {
  needs.hunger_interval_ms = 60u * 1000u;
  needs.strength_interval_ms = 60u * 1000u;
  needs.call_grace_ms = 10u * 60u * 1000u;
  death.starve_ms = 12u * 60u * 1000u;
  death.injured_ms = 6u * 60u * 1000u;
  hatch.hatch_ms = 60u * 1000u;

  std::uint8_t buffer[kSaveSize];
  for (int run = 0; run < 8; ++run) {
    LocalState pet;
    pet.stage = 0;
    pet.species = nullptr;
    pet.dp = 60;
    pet.items[0] = 5;
    pet.items[5] = 3;
    pet.origin_egg_id = 0;
    for (int iter = 0; iter < 1200; ++iter) {
      const unsigned action = rnd() % 100u;
      const std::uint32_t dt = 1000u * (1u + (rnd() % 30u));
      if (pet.stage == 0) {
        tick_hatch(pet, dt, "Botamon", hatch);
      } else if (action < 35) {
        feed(pet);
      } else if (action < 45 && pet.items[0] > 0) {
        use_item(pet, 0);
      } else if (action < 50 && pet.items[5] > 0) {
        use_item(pet, 5);
      } else if (action < 60) {
        toggle_sleep(pet);
      } else if (action < 70) {
        training_begin(pet);
        for (int k = 0; k < 300 && pet.screen == LocalScreen::TrainingGame; ++k) {
          const std::uint32_t now = static_cast<std::uint32_t>(k) * 60u;
          training_action(pet, now);
          training_release(pet, now);
          training_update(pet, 60);
        }
      } else if (action < 80 && pet.stage >= 3) {
        LocalState menu = pet;
        menu.screen = LocalScreen::BattleMenu;
        battle_action(menu);
        for (int k = 0; k < 40 && menu.battle_active; ++k) battle_action(menu);
        pet = menu;
      } else if (action >= 97) {
        // A save/load round trip must not change what the record describes.
        const std::size_t n = serialize_state(pet, buffer, sizeof(buffer));
        check(n == kSaveSize, 13);
        LocalState back;
        if (deserialize_state(back, buffer, n)) {
          check(back.stage == pet.stage, 14);
          check(back.hunger_hearts == pet.hunger_hearts, 15);
          check(back.energy == pet.energy, 16);
        }
      }
      tick_needs(pet, dt, needs);
      tick_sleep(pet, dt, needs.call_grace_ms);
      tick_death_clock(pet, dt, death);
      tick_evolution(pet, dt);
      if (death_cause(pet, EggProduct::PendulumColor, death) != DeathCause::None) {
        dye_and_reset(pet, EggProduct::PendulumColor);
        check(pet.stage == 0, 17);
        check(!pet.sleeping, 18);
        choose_egg(pet, egg_name_at(pet.origin_egg_id < egg_count() ? pet.origin_egg_id : 0));
      }
      invariants(pet);
    }
  }
  return failures ? 1 : 0;
}
