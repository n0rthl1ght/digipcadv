#pragma once

#include <cstdint>

namespace digiadv {

// The three commands the original offers during a fight, printed as
// 「1近攻 2防御 3技能 Enter确认」 — melee attack, defend, ranged skill. It lives in its
// own header because both the battle code and the local state need it, and
// digiadv_battle.h already includes digiadv_local.h.
enum class BattleCommand : std::uint8_t { Melee = 0, Defend = 1, Skill = 2 };

}  // namespace digiadv
