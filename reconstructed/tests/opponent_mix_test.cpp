// Opponent stage distribution for local battles: the owner's percentages.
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

// Counts how often each stage appears for a player stage over `rolls` rolls.
static void expect_mix(std::uint8_t player_stage, const int* expected, int bit_base) {
  constexpr int kRolls = 10000;
  int seen[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
  for (int i = 0; i < kRolls; ++i) {
    const std::uint8_t stage = battle_enemy_stage_for(player_stage, static_cast<std::uint32_t>(i));
    if (stage <= 8) ++seen[stage];
  }
  for (int stage = 0; stage <= 8; ++stage) {
    if (expected[stage] < 0) continue;               // not part of this mix
    const int percent = seen[stage] * 100 / kRolls;
    check(percent == expected[stage], bit_base + stage);
  }
}

extern "C" int run_tests() {
  // Child: 75 % Child, 25 % Adult.
  const int child[9] = {-1, -1, 0, 75, 25, -1, -1, -1, -1};
  expect_mix(3, child, 0);
  // Adult: 75 % Adult, 15 % Perfect, 10 % Child.
  const int adult[9] = {-1, -1, -1, 10, 75, 15, -1, -1, -1};
  expect_mix(4, adult, 10);
  // Perfect: 75 % Perfect (stage V), 15 % Ultimate (VI), 10 % Adult (IV).
  const int perfect[9] = {-1, -1, -1, -1, 10, 75, 15, -1, -1};
  expect_mix(5, perfect, 20);
  // Ultimate: 75 % Ultimate (VI), 15 % Super Ultimate (VII), 10 % Perfect (V).
  const int ultimate[9] = {-1, -1, -1, -1, -1, 10, 75, 15, -1};
  expect_mix(6, ultimate, 30);
  // Super Ultimate: 50 / 50 between itself (VII) and Ultimate (VI).
  const int super_ultimate[9] = {-1, -1, -1, -1, -1, -1, 50, 50, -1};
  expect_mix(7, super_ultimate, 40);

  // A baby keeps its own stage (it cannot fight, and the picker must not invent one).
  check(battle_enemy_stage_for(1, 42) == 1, 50);

  // Every stage bucket resolves to a real fightable form.
  for (std::uint8_t stage = 3; stage <= 7; ++stage) {
    for (std::uint32_t seed = 0; seed < 500; ++seed) {
      const BattleForm* form = battle_opponent_for_stage(stage, seed);
      check(form != nullptr && form->power > 0, 51);
    }
  }

  // The opponent is never a baby: the distribution only names stages III..VII.
  for (std::uint32_t seed = 0; seed < 1000; ++seed) {
    for (std::uint8_t stage = 3; stage <= 7; ++stage) {
      const std::uint8_t enemy_stage = battle_enemy_stage_for(stage, seed);
      check(enemy_stage >= 3 && enemy_stage <= 7, 52);
    }
  }

  return failures ? 1 : 0;
}
