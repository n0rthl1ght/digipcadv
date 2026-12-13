// Balance probe: how often a pet of each stage beats the local opponent mix, and how
// long the fights last, with and without trained stats.
//
// Not part of the test suites — it prints a table instead of asserting, and it exists so
// that a coefficient change can be judged by numbers. Build and run it with
// tools/balance_sweep.sh, which compiles against the model exactly like the host tests.
//
// The numbers it prints are the ones quoted in the README's "Measured balance" table.
#include <cstdint>

#include "digiadv_battle.h"
#include "digiadv_local.h"

using namespace digiadv;

namespace {

void emit(const char* s, unsigned long len) {
  asm volatile("syscall" :: "a"(1), "D"(1), "S"(s), "d"(len) : "rcx", "r11", "memory");
}
void emit(const char* s) {
  unsigned long len = 0;
  while (s[len] != '\0') ++len;
  emit(s, len);
}
void number(long value) {
  char buf[16];
  unsigned len = 0;
  bool negative = value < 0;
  unsigned long v = negative ? static_cast<unsigned long>(-value) : static_cast<unsigned long>(value);
  if (v == 0) buf[len++] = '0';
  char digits[16];
  unsigned count = 0;
  while (v > 0) { digits[count++] = static_cast<char>('0' + (v % 10)); v /= 10; }
  if (negative) buf[len++] = '-';
  while (count > 0) buf[len++] = digits[--count];
  emit(buf, len);
}
void space() { emit(" "); }

const BattleCommand kMixed[3] = {BattleCommand::Melee, BattleCommand::Defend,
                                 BattleCommand::Skill};

const char* median_form(std::uint8_t stage) {
  std::uint32_t count = 0;
  for (std::size_t i = 0; i < battle_form_count(); ++i) {
    if (kBattleForms[i].stage == stage && kBattleForms[i].power > 0) ++count;
  }
  const std::uint32_t target = count / 2;
  std::uint32_t seen = 0;
  for (std::size_t i = 0; i < battle_form_count(); ++i) {
    if (kBattleForms[i].stage != stage || kBattleForms[i].power == 0) continue;
    if (seen++ == target) return kBattleForms[i].name;
  }
  return nullptr;
}

int fight(LocalState& pet, int* exchanges) {
  pet.energy = 100;
  pet.battle_active = false;
  battle_action(pet, kMixed[0]);
  int step = 1;
  int guard = 0;
  while (pet.battle_active && guard++ < 400) battle_action(pet, kMixed[step++ % 3]);
  *exchanges = guard;
  pet.injured = false;
  pet.hp = 100;
  return pet.battle_last_result_won ? 1 : 0;
}

}  // namespace

extern "C" int run_tests() {
  // 60 is the second EV budget a pet gets after using the EV Reset item, which zeroes
  // the pools while keeping the stats already earned. It is measured so the cost of that
  // shortcut is visible, not because it is the intended ceiling.
  static const int kLadder[] = {0, 15, 30, 60};
  for (int step = 0; step < 4; ++step) {
    const int trained = kLadder[step];
    emit("== trained +");
    number(trained);
    emit("\n");
    for (std::uint8_t stage = 3; stage <= 6; ++stage) {
      const char* name = median_form(stage);
      if (name == nullptr) continue;
      const BattleForm* form = battle_form_by_name(name);
      LocalState pet;
      set_species(pet, name);
      pet.stage = stage;
      pet.skill_charges = skill_charges_max(pet.stage);
      // The +60 rung is the EV Reset case: the item zeroes the pools so a second budget
      // can be trained, and it also flips the CPU's catch-up share to the higher table.
      pet.ev_reset_item_used = trained >= 60;
      for (int i = 0; i < 6 && trained > 0; ++i) {
        const int value = pet.battle_stat[i] + trained;
        pet.battle_stat[i] = static_cast<std::uint8_t>(value > 255 ? 255 : value);
      }
      const unsigned max_hp = battle_max_hp(*form, pet.battle_stat[0]);
      int wins = 0;
      int exchanges_total = 0;
      const int trials = 400;
      for (int i = 0; i < trials; ++i) {
        int exchanges = 0;
        pet.rng_state = 0x1234u + static_cast<std::uint32_t>(i) * 2654435761u;
        wins += fight(pet, &exchanges);
        exchanges_total += exchanges;
      }
      // Sanity line: how a single fight actually resolves, including the HP the two
      // sides were given, so a broken measurement cannot pass as a result.
      {
        LocalState one;
        set_species(one, name);
        one.stage = stage;
        one.skill_charges = skill_charges_max(one.stage);
        for (int i = 0; i < 6; ++i) {
          const int v = one.battle_stat[i] + trained;
          one.battle_stat[i] = static_cast<std::uint8_t>(v > 255 ? 255 : v);
        }
        one.rng_state = 0x777u;
        int ex = 0;
        const int won = fight(one, &ex);
        emit("   probe single fight: won=");
        number(won);
        emit(" exchanges=");
        number(ex);
        emit(" player_hp_pct=");
        number(one.hp);
        emit(" enemy_hp_left=");
        number(one.battle_enemy_hp);
        emit("\n");
      }
      emit("stage ");
      number(stage);
      emit(" ");
      emit(name);
      emit(" power=");
      number(form->power);
      emit(" life=");
      number(pet.battle_stat[0]);
      emit(" hp=");
      number(static_cast<long>(max_hp));
      emit(" win=");
      number(wins * 100 / trials);
      emit("% exchanges=");
      number(exchanges_total / trials);
      emit(".");
      number((exchanges_total * 10 / trials) % 10);
      emit("\n");
    }
  }
  return 0;
}
