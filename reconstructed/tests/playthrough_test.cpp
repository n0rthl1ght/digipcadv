// The whole line, played. Everything else tests a mechanism; this plays a life from
// the egg to the top and asserts the route, because the failure this catches is the
// one nobody sees in a unit test: a form that can never be reached in play.
#include <cstdint>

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

static bool same(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return false;
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

// One scored session: Shooting, firing only when a moving target reaches the lane.
static void session(LocalState& pet) {
  pet.training_mode = TrainingMode::Shooting;
  training_begin(pet);
  for (int g = 0; g < 60000 && !pet.training_finished; ++g) {
    bool ready = false;
    for (std::uint8_t target = 0; target < kShootingTargets; ++target) {
      if ((pet.play.target_mask & (1u << target)) && training_shooting_hit_at(
              pet.play.elapsed_ms, target, kShootingShotX)) ready = true;
    }
    if (ready && pet.play.ammo > 0) {
      training_action(pet, 0);
    }
    training_update(pet, 40);
  }
}

// Plays until the pet reaches `target_stage` or the time budget runs out.
// `stage_three_trainings` is the whole point of the line: 32+ trainings in the
// Agumon form is what sends it to Greymon instead of Devimon.
static void play_to(LocalState& pet, std::uint8_t target_stage, std::uint16_t stage_three_trainings,
                    std::uint32_t budget_ticks) {
  constexpr std::uint32_t kStep = 100;
  // This suite tests the ROUTE, not the energy economy: the pet
  // starts with a full meter as though it had already slept a few nights, so the
  // trainings the branch needs are actually available.
  for (std::uint32_t i = 0; i < budget_ticks && pet.stage < target_stage; ++i) {
    const GateInfo gate = gate_info(pet.stage);
    // The gate is the floor; the extra only applies in the Agumon form, where 32+
    // trainings is what chooses Greymon over Devimon.
    const std::uint16_t want =
        static_cast<std::uint16_t>(gate.trainings + (pet.stage == 3 ? stage_three_trainings : 0));
    if (pet.proficiency < gate.proficiency || pet.training_actions < want) {
      session(pet);
    }
    // The published Greymon -> Metal Greymon branch wants 15+ battles in that form with
    // an 80% win ratio. This suite follows the route, not a battle simulation, so the
    // record the chart asks for is granted instead of fought out.
    if (pet.stage >= 4 && pet.stage <= 5 && pet.battles_for_evolution < 15) {
      pet.battles = 20;
      pet.wins = 17;
      pet.battles_for_evolution = 15;
    }
    if (pet.item_count == 0) pet.item_count = 5;
    if (pet.hunger_hearts < 75) feed(pet);
    tick_needs(pet, kStep);
    tick_death_clock(pet, kStep);
    tick_sleep(pet, kStep, 60000);
    tick_home(pet, kStep);
    tick_evolution(pet, kStep);
    // Sleep has no scheduled call; low-energy rests are handled by the normal model.
    if (pet.hunger_call) feed(pet);
    if (pet.strength_call) {
      pet.strength_hearts = 4;
      pet.strength_call = false;
    }
  }
}

static void hatch(LocalState& pet, const char* egg) {
  choose_egg(pet, egg);
  while (pet.stage == 0) {
    tick_hatch(pet, 1000, egg_hatch_target(pet.species));
  }
}

extern "C" int run_tests() {
  // --- the device's own line, end to end ---------------------------------
  {
    LocalState pet;
    hatch(pet, "Ver.1 Digitama");
    check(pet.stage == 1 && same(pet.species, "Botamon"), 1);

    play_to(pet, 6, 40, 6000000u);      // 46 trainings in the Agumon form: the line
    // With the hand-added Metal Greymon gone the Ver.1 chart runs Agumon -> Greymon ->
    // Metal Greymon (Virus) -> Blitz Greymon, which is what the device publishes for
    // this egg. War Greymon belongs to the Pendulum eggs and is not reachable here.
    check(pet.stage == 6, 2);
    check(same(pet.species, "Blitz Greymon"), 3);
  }

  // --- and the other branch is reachable on purpose ----------------------
  // Barely training leaves Agumon under 32, which is the Devimon side of the chart.
  {
    LocalState pet;
    hatch(pet, "Ver.1 Digitama");
    play_to(pet, 4, 0, 1500000u);       // only the six the gate asks for
    check(pet.stage == 4, 4);
    check(same(pet.species, "Devimon"), 5);
  }

  // --- a second egg gives a different line -------------------------------
  // Ver.2 hatches Punimon, so the same routine must not simply replay Agumon.
  {
    LocalState pet;
    hatch(pet, "Ver.2 Digitama");
    check(pet.stage == 1, 6);
    check(same(pet.species, "Punimon"), 7);
  }

  return failures ? 1 : 0;
}
