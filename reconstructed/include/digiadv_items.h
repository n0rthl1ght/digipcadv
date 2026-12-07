#pragma once

#include <cstddef>
#include <cstdint>

namespace digiadv {

// Five original entries, recovery extensions, and the owner-added EV Reset.
// GENERATED from data/items.json by the build tools.
struct ItemDef {
  const char* name;
  std::uint8_t potion;   // 0 food, 1 stat potion, 2 medicine, 4 special EV item
  std::uint16_t price;   // DP
  std::uint8_t stack;    // max held
  std::uint8_t fullness;
  std::uint8_t mood;
  std::uint8_t stamina;
  std::uint8_t hp_restore; // absolute battle HP points; 0 means no HP recovery
  std::uint8_t permanent;
};

constexpr ItemDef kItems[] = {
    {"Normal Meat", 0, 0, 99, 25, 2, 0, 0, 0},   // free: the basic food of the shop
    {"Large Meat", 0, 12, 99, 60, 3, 0, 0, 0},
    {"Nutritious Meal", 0, 18, 99, 45, 8, 10, 0, 0},
    {"Attack Potion", 1, 25, 99, 0, 0, 0, 0, 1},
    {"Defense Potion", 1, 25, 99, 0, 0, 0, 0, 1},
    {"Healing Medicine", 2, 8, 99, 0, 0, 0, 0, 0},
    {"HP Potion", 3, 10, 99, 0, 0, 0, 50, 0},
    {"EV Reset", 4, 400, 1, 0, 0, 0, 0, 0},
};

constexpr std::size_t item_count() { return sizeof(kItems) / sizeof(kItems[0]); }

}  // namespace digiadv
