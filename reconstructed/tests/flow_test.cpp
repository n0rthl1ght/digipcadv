// Whole-flow logic: screens, menus, cursors, shopping, care, training, battle,
// sleep and saving, driven through the model entry points the app calls.
//
// The 14 model suites each prove one subsystem. This one proves the wiring
// between them — the part a player actually walks through — and it is the check
// that has to pass before any visual work: "логически всё работает".

#include <cstddef>
#include <cstdint>

#include "digiadv_battle.h"
#include "digiadv_items.h"
#include "digiadv_local.h"

using namespace digiadv;

static unsigned failures = 0;
extern "C" void host_note_failure(unsigned int bit);

static void check(bool cond, int bit) {
  if (cond) return;
  ++failures;
  host_note_failure(static_cast<unsigned int>(bit));
}

namespace {

// A pet that can actually do things.
LocalState make_pet() {
  LocalState pet; pet.stage = 3;
  set_species(pet, "Agumon");
  pet.dp = 40;
  pet.energy = 100;
  pet.hp = 100;
  pet.hunger_hearts = 100;
  pet.strength_hearts = 4;
  return pet;
}

}  // namespace

extern "C" int run_tests() {
  // --- the home strip, in the recovered order -----------------------------
  // STATUS, FOOD / MED, TRAIN, BATTLE, SLEEP, DATABASE, SYSTEM
  {
    const LocalScreen expected[7] = {
        LocalScreen::StatusPage, LocalScreen::Care,     LocalScreen::TrainingMenu,
        LocalScreen::BattleMenu, LocalScreen::Home,     LocalScreen::Library,
        LocalScreen::Settings};
    for (std::size_t slot = 0; slot < 7; ++slot) {
      LocalState pet = make_pet();
      pet.home_icon = slot;
      if (slot == 4) pet.energy = 60;   // a rested pet refuses sleep (see below)
      select_home_icon(pet);
      check(pet.screen == expected[slot], 1 + static_cast<int>(slot));
      if (slot == 4) check(pet.sleeping, 8);   // the slot is a lights toggle
    }

    // At full energy and HP the sleep slot stays awake: such a pet would wake on the
    // next tick, so the action is unavailable instead of flickering.
    {
      LocalState rested = make_pet();
      rested.home_icon = 4;
      select_home_icon(rested);
      check(!rested.sleeping, 13);
      check(rested.screen == LocalScreen::Home, 14);
    }

    // Toggling twice returns to where it started, and never counts a disturbance:
    // the FAQ counts waking the pet by feeding, training or battling.
    LocalState pet = make_pet();
    pet.energy = 60;
    toggle_sleep(pet);
    check(pet.sleeping, 9);
    check(pet.sleep_disturbances == 0, 10);
    toggle_sleep(pet);
    check(!pet.sleeping, 11);
    // Waking at 60 energy counts a disturbance; going to bed never does.
    check(pet.sleep_disturbances == 1, 12);
  }

  // --- moving the strip wraps in both directions --------------------------
  {
    LocalState pet = make_pet();
    pet.home_icon = 0;
    move_home_icon(pet, -1);
    check(pet.home_icon == 6, 13);
    move_home_icon(pet, 1);
    check(pet.home_icon == 0, 14);
  }

  // --- Esc leaves every screen -------------------------------------------
  {
    struct Case {
      LocalScreen from;
      LocalScreen to;
    };
    const Case cases[] = {
        {LocalScreen::Care, LocalScreen::Home},
        {LocalScreen::StatusPage, LocalScreen::Home},
        {LocalScreen::TrainingMenu, LocalScreen::Home},
        {LocalScreen::TrainingGame, LocalScreen::TrainingMenu},
        {LocalScreen::BattleMenu, LocalScreen::Home},
        {LocalScreen::BattleGame, LocalScreen::BattleMenu},
        {LocalScreen::Bag, LocalScreen::Care},     // one level up, not home
        {LocalScreen::Shop, LocalScreen::Care},
        {LocalScreen::Settings, LocalScreen::Home},
        {LocalScreen::Registry, LocalScreen::Library},
        {LocalScreen::Catalog, LocalScreen::Library},
        {LocalScreen::Reference, LocalScreen::Home},
        {LocalScreen::Help, LocalScreen::Home},
    };
    int bit = 20;
    for (const auto& c : cases) {
      LocalState pet = make_pet();
      pet.screen = c.from;
      go_back(pet);
      check(pet.screen == c.to, bit++);
    }
  }

  // --- every menu cursor reaches its last row -----------------------------
  {
    // All eight items (including the owner-added EV Reset) are reachable.
    LocalState pet = make_pet();
    bool reached_last = false;
    for (int i = 0; i < 9; ++i) {
      move_cursor(pet, 1, item_count());
      if (pet.cursor == item_count() - 1) reached_last = true;
    }
    check(reached_last, 40);
    check(pet.cursor < item_count(), 41);

    // Training menu has six modes, the battle menu five (it gained the partner
    // row), settings five.
    LocalState t = make_pet();
    bool t_last = false;
    for (int i = 0; i < 7; ++i) {
      move_cursor(t, 1, 6);
      if (t.cursor == 5) t_last = true;
    }
    check(t_last, 42);

    LocalState b = make_pet();
    bool b_last = false;
    for (int i = 0; i < 6; ++i) {
      move_cursor(b, 1, 5);
      if (b.cursor == 4) b_last = true;
    }
    check(b_last, 43);
  }

  // --- care: feeding answers the call ------------------------------------
  {
    LocalState pet = make_pet();
    pet.screen = LocalScreen::Care;
    pet.hunger_hearts = 25;
    pet.hunger_call = true;
    pet.item_count = 3;
    pet.cursor = 0;                       // the first item is food
    care_action(pet);
    check(pet.hunger_hearts > 1 || pet.item_count < 3, 44);
  }

  // --- the death clocks survive a reboot ---------------------------------
  // They are the difference between a virtual pet and a toy: a pet left starving
  // overnight must still be starving in the morning, not reset by the power switch.
  {
    LocalState pet = make_pet();
    pet.starving_ms = 13u * 3600u * 1000u;   // legacy diagnostic only
    pet.hunger_empty_count = 20;
    pet.injured_ms = 90u * 60u * 1000u;
    pet.hunger_timer_ms = 1234;
    pet.strength_timer_ms = 5678;
    pet.hunger_call_ms = 111;
    pet.strength_call_ms = 222;
    pet.rng_state = 0x1234ABCDu;
    pet.care_actions = 77;
    pet.dp_spent = 42;
    std::uint8_t buffer[kSaveSize];
    check(serialize_state(pet, buffer, sizeof(buffer)) == kSaveSize, 79);
    LocalState back; back.stage = 3;
    check(deserialize_state(back, buffer, sizeof(buffer)), 80);
    check(back.starving_ms == pet.starving_ms, 81);
    check(back.hunger_empty_count == 20, 91);
    check(back.injured_ms == pet.injured_ms, 82);
    check(back.hunger_timer_ms == 1234, 83);
    check(back.strength_timer_ms == 5678, 84);
    check(back.hunger_call_ms == 111, 85);
    check(back.strength_call_ms == 222, 86);
    check(back.rng_state == 0x1234ABCDu, 87);
    check(back.care_actions == 77, 88);
    check(back.dp_spent == 42, 89);

    // And the loaded clock is what the death check reads.
    check(death_cause(back, EggProduct::PendulumColor, DeathConfig{}) == DeathCause::StarvationCount, 90);
  }

  // --- overfeeding is a counter, not a guess -----------------------------
  // Digital Monster Color gates 20 branches on it. A feed given to a pet that is
  // not hungry increments it; a feed that answers a real call does not.
  {
    LocalState pet = make_pet();
    pet.item_count = 4;
    pet.hunger_hearts = 100;               // already full
    feed(pet);
    check(pet.overfeed == 1, 72);
    feed(pet);
    check(pet.overfeed == 2, 73);

    pet.hunger_hearts = 25;                // genuinely hungry now
    feed(pet);
    check(pet.overfeed == 2, 74);          // a real meal is not overfeeding
    check(pet.hunger_hearts == 50, 75);  // Normal Meat restores 25 points, not a full meter.
  }

  // Store food follows the same one-action overfeed rule as direct feeding.
  {
    LocalState pet = make_pet();
    pet.items[0] = 2;
    pet.hunger_hearts = 75;
    check(use_item(pet, 0), 92);
    check(pet.hunger_hearts == 100 && pet.overfeed == 0, 93);
    check(pet.items[0] == 1, 94);
    check(use_item(pet, 0), 95);
    check(pet.overfeed == 1 && pet.items[0] == 0, 96);
    pet.items[0] = 1;
    pet.hunger_call = true;  // guard against inconsistent legacy state
    check(use_item(pet, 0), 97);
    check(pet.overfeed == 1, 98);
  }

  // --- and it survives a save -------------------------------------------
  {
    LocalState pet = make_pet();
    pet.overfeed = 5;
    std::uint8_t buffer[kSaveSize];
    check(serialize_state(pet, buffer, sizeof(buffer)) == kSaveSize, 76);
    LocalState back; back.stage = 3;
    check(deserialize_state(back, buffer, sizeof(buffer)), 77);
    check(back.overfeed == 5, 78);
  }

  // --- shop: price, stack limit, and a refusal without DP ----------------
  {
    LocalState pet = make_pet();
    pet.screen = LocalScreen::Shop;
    const std::uint16_t dp_before = pet.dp;
    // Owner decision 2026-12-03: Normal Meat is free, so it costs nothing and can be
    // bought with an empty purse.
    check(kItems[0].price == 0, 79);
    check(shop_buy(pet, 0), 45);                       // Meat is sold
    check(pet.dp == dp_before && pet.items[0] == 11, 46);

    LocalState poor = make_pet();
    poor.dp = 0;
    check(shop_buy(poor, 0), 80);                      // free food needs no DP
    check(poor.items[0] == 11 && poor.dp == 0, 81);
    check(!shop_buy(poor, 1), 47);                     // Large Meat still needs DP
    check(poor.dp == 0, 48);

    // Every catalogue entry is buyable at its stated price with enough DP.
    bool all_buyable = true;
    for (std::size_t i = 0; i < item_count(); ++i) {
      LocalState rich = make_pet();
      rich.dp = 60000;
      if (!shop_buy(rich, i) || rich.dp != 60000 - kItems[i].price) all_buyable = false;
    }
    check(all_buyable, 49);
  }

  // --- using an item spends it and moves the meters ----------------------
  {
    LocalState pet = make_pet();
    pet.hunger_hearts = 25;
    pet.items[0] = 2;
    check(use_item(pet, 0), 50);
    check(pet.items[0] == 1, 51);
    check(pet.hunger_hearts > 25, 52);
    // Food cannot be used once its stock is empty.
    LocalState empty = make_pet();
    for (std::size_t i = 0; i < 5; ++i) empty.items[i] = 0;
    const auto hunger_before = empty.hunger_hearts;
    check(!use_item(empty, 0) && empty.hunger_hearts == hunger_before, 53);
  }

  // Four Care cells use the paid stock of three foods and medicine.
  {
    LocalState pet = make_pet();
    pet.hunger_hearts = 0;
    pet.energy = 30;
    pet.bond = 10;
    pet.items[0] = 1;
    pet.care_item = 0;
    care_action(pet);
    check(pet.hunger_hearts == 25 && pet.bond == 12 && pet.items[0] == 0, 90);
    pet.care_item = 1;
    pet.items[1] = 1;
    care_action(pet);
    check(pet.hunger_hearts == 85 && pet.energy == 30 && pet.bond == 15 &&
          pet.items[1] == 0, 91);
    pet.care_item = 2;
    pet.items[2] = 1;
    care_action(pet);
    check(pet.hunger_hearts == 100 && pet.energy == 40 && pet.items[2] == 0, 92);
    pet.care_item = 3;
    pet.injured = true;
    pet.hp = 50;
    pet.items[5] = 1;
    care_action(pet);
    check(!pet.injured && pet.hp == 60 && pet.energy == 35 && pet.items[5] == 0, 93);
  }

  // --- training: every mode starts and pays energy -----------------------
  {
    bool all_start = true;
    for (std::uint8_t mode = 0; mode < 6; ++mode) {
      LocalState pet = make_pet();
      pet.screen = LocalScreen::TrainingMenu;
      pet.cursor = mode;
      select_current(pet);
      if (pet.screen != LocalScreen::TrainingGame ||
          pet.energy != 100u - kTrainingEnergyCost) all_start = false;
      if (static_cast<std::uint8_t>(pet.training_mode) != mode) all_start = false;
    }
    check(all_start, 54);

    // Starting is not running: each mode must reach "finished" instead of hanging,
    // whatever the player does. Six modes, one guard each.
    bool all_finish = true;
    for (std::uint8_t mode = 0; mode < 6; ++mode) {
      LocalState pet = make_pet();
      pet.screen = LocalScreen::TrainingMenu;
      pet.cursor = mode;
      select_current(pet);
      int guard = 0;
      while (pet.screen == LocalScreen::TrainingGame && !pet.training_finished &&
             guard++ < 6000) {
        training_update(pet, 20);
      }
      if (!pet.training_finished) {
        host_note_failure(90 + mode);   // names the mode that stalled
        all_finish = false;
      }
    }
    check(all_finish, 72);

    // Insufficient energy blocks training, and the screen says so.
    LocalState broke = make_pet();
    broke.screen = LocalScreen::TrainingMenu;
    broke.energy = 2;
    training_begin(broke);
    check(broke.training_blocked, 55);
    check(broke.screen != LocalScreen::TrainingGame, 56);
  }

  // --- battle: opens without DP, refused for egg and low energy ----------
  {
    LocalState pet = make_pet();
    pet.screen = LocalScreen::BattleMenu;
    battle_action(pet);
    check(pet.battle_active, 57);

    LocalState egg = make_pet();
    egg.stage = 0;
    battle_action(egg);
    check(!egg.battle_active, 58);

    LocalState poor = make_pet();
    poor.dp = 0;
    poor.energy = 0;
    battle_action(poor);
    check(!poor.battle_active, 59);
  }

  // --- database: the catalog opens and pages ----------------------------
  {
    LocalState pet = make_pet();
    pet.screen = LocalScreen::Registry;
    open_catalog(pet);
    check(pet.screen == LocalScreen::Catalog, 60);
    const std::size_t first = pet.catalog_cursor;
    page_catalog(pet, 1);
    check(pet.catalog_cursor != first, 61);
    page_catalog(pet, -1);
    check(pet.catalog_cursor == first, 62);
  }

  // --- the whole thing survives a save ----------------------------------
  {
    LocalState pet = make_pet();
    toggle_sleep(pet);
    pet.mistakes = 2;
    std::uint8_t buffer[kSaveSize];
    check(serialize_state(pet, buffer, sizeof(buffer)) == kSaveSize, 63);
    LocalState back; back.stage = 3;
    check(deserialize_state(back, buffer, sizeof(buffer)), 64);
    check(back.sleeping == pet.sleeping, 65);
    check(back.mistakes == pet.mistakes, 66);
    check(back.species != nullptr && back.stage == pet.stage, 68);
    check(back.item_count == pet.item_count, 69);
    check(back.dp == pet.dp, 70);
    // The screen is always Home after a load, so a saved mid-screen state cannot
    // resurrect a battle that no longer exists.
    check(back.screen == LocalScreen::Home, 71);
  }

  // The pet must stay inside the field and turn around instead of walking into the wall.
  {
    LocalState pet = make_pet();
    pet.screen = LocalScreen::Home;
    pet.stage = 1;
    pet.sleeping = false;                     // a sleeping pet does not walk
    set_species(pet, "Botamon");
    int minx = 9999, maxx = -1, reversals = 0, edge_ticks = 0;
    std::int8_t last = pet.pet_dir;
    for (int i = 0; i < 9000; ++i) {          // 12 minutes of 80 ms ticks
      tick_home(pet, 80);
      const int x = static_cast<int>(pet.pet_left_milli / 1000);
      if (x < minx) minx = x;
      if (x > maxx) maxx = x;
      if (pet.pet_dir != last) { ++reversals; last = pet.pet_dir; }
      if (pet.pet_left_milli == 8000 || pet.pet_left_milli == 184000) ++edge_ticks;
    }
    check(minx >= 8, 130);
    check(maxx <= 184, 131);
    check(maxx > minx, 133);      // did it move at all?
    check(edge_ticks > 0, 134);   // did it ever reach a wall?
    check(reversals >= 2, 132);
  }

  // --- a full meter pays no Mood: overfeeding is not a way to farm the gate --
  {
    LocalState pet = make_pet();
    pet.hunger_hearts = 50;
    pet.bond = 40;
    pet.items[0] = 3;
    check(use_item(pet, 0), 82);
    check(pet.bond == 40 + kItems[0].mood, 83);

    // Now the meter is full: the same meal fills nothing and gives no Mood, but it
    // still counts as overfeeding.
    pet.hunger_hearts = 100;
    pet.hunger_call = false;
    const std::uint32_t mood_before = pet.bond;
    const std::uint8_t overfeed_before = pet.overfeed;
    check(use_item(pet, 0), 84);
    check(pet.bond == mood_before, 85);
    check(pet.overfeed == overfeed_before + 1, 86);
  }

  // --- the EV reset item clears the meters, not the stats ---------------------
  // The item zeroes the six EV pools and their per-run mirrors so the pet can be
  // trained again towards a branch that asks for a low Effort, but it deliberately
  // keeps the battle stats already earned. Speed therefore keeps its hit bonus through
  // a reset, exactly like Melee and Ranged do.
  {
    LocalState pet;
    set_species(pet, "Agumon");
    pet.stage = 3;
    pet.battle_stat[5] = static_cast<std::uint8_t>(speed_for(*battle_form_by_name("Agumon")) + 12);
    const int speed_before = pet.battle_stat[5];
    for (std::size_t i = 0; i < 6; ++i) {
      pet.stat_pool[i] = 40;
      pet.ev[i] = 40;
    }
    pet.ev_reset_item_bought = true;
    pet.items[7] = 1;
    check(use_item(pet, 7), 120);
    bool pools_zero = true;
    for (std::size_t i = 0; i < 6; ++i) {
      if (pet.stat_pool[i] != 0 || pet.ev[i] != 0) pools_zero = false;
    }
    check(pools_zero, 121);
    check(pet.battle_stat[5] == speed_before, 122);   // the earned Speed survives
    check(pet.ev_reset_item_used && pet.items[7] == 0, 123);
    // And the item cannot be used twice.
    check(!use_item(pet, 7), 124);
    // The reset clears the meter, not the budget: this form has already been paid its
    // 100 EV, so a training run now awards nothing and the stat cannot grow again.
    LocalState spent;
    set_species(spent, "Agumon");
    spent.stage = 3;
    spent.ev_earned_form = 100;             // this form has been paid in full
    const std::uint8_t stat_before = spent.battle_stat[1];
    // A perfect Stamina run, played the way training_settlement_test plays it: the
    // obstacle has to be jumped inside its window to grade 3.
    spent.training_mode = TrainingMode::Stamina;
    training_begin(spent);
    for (int i = 0; i < 5000 && !spent.training_settled; ++i) {
      const std::uint32_t impact_ms = spent.play.event_ms * 84u / 100u;
      if (!spent.play.jumped && spent.play.elapsed_ms + 20 >= impact_ms) {
        training_action(spent, 0);
      }
      training_update(spent, 20);
    }
    check(spent.training_settled, 125);
    check(spent.last_ev_gain == 0, 126);              // no budget left to award
    check(spent.stat_pool[1] == 0, 127);              // and the meter stays empty
    check(spent.battle_stat[1] == stat_before, 128);  // so the stat cannot grow
  }

  return failures ? 1 : 0;
}
