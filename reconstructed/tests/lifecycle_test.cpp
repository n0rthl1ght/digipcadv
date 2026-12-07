// Whole-life suite: the pieces are each tested, but nothing proved that a pet
// actually *lives* — that care and training move it through evolution instead of
// leaving it parked on one form forever. That gap is exactly where a stuck stage
// gate would hide, so this suite plays the pet for a simulated day.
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

static bool same_species(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return false;
  while (*a != '\0' && *a == *b) {
    ++a;
    ++b;
  }
  return *a == *b;
}

// One complete training session, scored well: this is the only thing that raises
// proficiency, which every gate above stage 2 requires.
static void complete_training(LocalState& pet, std::size_t mode) {
  // This suite isolates life-stage progression; replenish the separate energy
  // resource between test sessions rather than relying on retired action points.
  pet.energy = 100;
  pet.training_mode = static_cast<TrainingMode>(mode % 6);
  training_begin(pet);
  // Any finished session raises proficiency by one (three when the EV award is
  // earned), which is what the higher gates actually require.
  for (int guard = 0; guard < 40000 && !pet.training_finished; ++guard) {
    training_update(pet, 40);
  }
}

// A session that actually scores: Shooting, firing only when a moving target crosses
// target. This is what earns an EV award, so it is the only way to prove that
// training still pays.
static void complete_scoring_training(LocalState& pet) {
  pet.energy = 100;
  pet.training_mode = TrainingMode::Shooting;
  training_begin(pet);
  for (int guard = 0; guard < 40000 && !pet.training_finished; ++guard) {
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

// Runs the clocks for `seconds`, feeding whenever a meal is possible.
static void run_for(LocalState& pet, std::uint32_t seconds) {
  constexpr std::uint32_t kStep = 100;
  for (std::uint32_t t = 0; t < seconds * 10u; ++t) {
    // This scenario isolates evolution/care clocks; energy drain and training
    // costs have their own focused tests and should not force this pet to sleep.
    pet.energy = 100;
    if (pet.item_count == 0) pet.item_count = 5;
    if (pet.hunger_hearts < 50) feed(pet);
    tick_needs(pet, kStep);
    tick_death_clock(pet, kStep);
    // Sleep is covered by sleep_test; this suite isolates evolution clocks and
    // keeps its simulated day from putting the pet to bed mid-run.
    tick_home(pet, kStep);
    tick_evolution(pet, kStep);
  }
}

extern "C" int run_tests() {
  // Passive energy loss is one point per awake minute on any screen, including status.
  {
    LocalState pet;
    pet.stage = 1;
    pet.screen = LocalScreen::StatusPage;
    tick_needs(pet, 59999);
    check(pet.energy == 100, 40);
    tick_needs(pet, 1);
    check(pet.energy == 99, 41);
    pet.sleeping = true;
    for (int i = 0; i < 900; ++i) tick_needs(pet, 80);
    check(pet.energy == 99, 42);
  }

  // --- a cared-for pet climbs the line ------------------------------------
  {
    LocalState pet;
    set_species(pet, "Koromon");
    pet.stage = 2;
    check(pet.stage == 2, 1);

    // Stage 2 -> 3 needs the configured dwell time, proficiency and training gates.
    complete_training(pet, 0);
    complete_training(pet, 0);
    check(pet.proficiency >= 1, 2);
    check(pet.training_actions >= 2, 13);
    run_for(pet, gate_info(2).seconds + 30u * 60u);
    check(pet.stage == 3, 3);
    check(pet.species != nullptr && same_species(pet.species, "Agumon"), 4);

    // Stage 3 -> 4 uses the configured dwell time. Counters are per form, so they
    // start from zero again.
    check(pet.proficiency == 0, 5);
    check(pet.training_actions == 0, 6);
    // Gate 3 -> 4 also requires its configured proficiency and training totals.
    for (int i = 0; i < 6; ++i) complete_training(pet, 1);
    check(pet.proficiency >= 3, 7);
    check(pet.training_actions >= 6, 14);
    run_for(pet, gate_info(3).seconds + 30u * 60u);
    check(pet.stage == 4, 8);

    // Effort values accumulate across all of it: a pet that trained keeps them.
    complete_scoring_training(pet);
    bool any_ev = false;
    for (std::size_t i = 0; i < 6; ++i) {
      if (pet.stat_pool[i] > 0) any_ev = true;
    }
    check(any_ev, 9);
  }

  // --- a pet left alone does not evolve -----------------------------------
  // The gate needs proficiency; without training sessions the stage must hold.
  {
    LocalState pet;
    set_species(pet, "Agumon");
    pet.stage = 3;
    run_for(pet, 40u * 60u);
    check(pet.stage == 3, 10);
    check(pet.proficiency == 0, 11);
  }

  // --- starvation death is the twentieth unreset empty-meter event --------
  {
    LocalState pet;
    set_species(pet, "Agumon");
    pet.stage = 3;
    pet.hunger_empty_count = 19;
    check(death_cause(pet, EggProduct::PendulumColor) == DeathCause::None, 43);
    pet.hunger_empty_count = 20;
    check(death_cause(pet, EggProduct::PendulumColor) == DeathCause::StarvationCount, 12);
  }

  return failures ? 1 : 0;
}
