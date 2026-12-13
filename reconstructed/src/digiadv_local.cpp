#include "digiadv_local.h"

#include "digiadv_evolutions.h"
#include "digiadv_species_catalog.h"
#include "digiadv_hunger_loss.h"

#include "digiadv_battle.h"
#include "digiadv_mode_changes.h"
#include "digiadv_items.h"
#include "digiadv_jogress.h"
#include "digiadv_species_catalog.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace digiadv {

// Optional diagnostic sink: the firmware points this at its event log. Keeping it
// nullable means the host tests and any other consumer stay console-free.
void (*g_model_log_training)(std::uint8_t mode, std::uint8_t ev_gain,
                             std::uint8_t pool, std::uint8_t stat) = nullptr;
void (*g_model_stat_note)(std::uint8_t stat, unsigned stat_value, unsigned form_base,
                          unsigned pool) = nullptr;

const char* screen_title(LocalScreen screen) {
  switch (screen) {
    case LocalScreen::Home: return "DigiADV";
    case LocalScreen::Care: return "Care";
    case LocalScreen::StatusPage: return "Status";
    case LocalScreen::TrainingMenu: return "Training";
    case LocalScreen::TrainingGame: return "Training";
    case LocalScreen::BattleMenu: return "Battle";
    case LocalScreen::BattleGame: return "Battle";
    case LocalScreen::Bag: return "Bag";
    case LocalScreen::Shop: return "Shop";
    case LocalScreen::Wifi: return "Wi-Fi";
    case LocalScreen::Settings: return "Settings";
    case LocalScreen::Registry: return "Registry";
    case LocalScreen::Catalog: return "Catalog";
    case LocalScreen::Reference: return "Reference";
    case LocalScreen::Help: return "Help";
    case LocalScreen::Link: return "Link";
    case LocalScreen::EggSelect: return "Digitama";
    case LocalScreen::Library: return "Library";
    case LocalScreen::Guide: return "Guide";
    case LocalScreen::Backdrops: return "Background";
    case LocalScreen::Partner: return "Partner";
  }
  return "DigiADV";
}

const char* stage_name(std::uint32_t stage) {
  switch (stage) {
    case 0: return "Digitama";
    case 1: return "Baby I";
    case 2: return "Baby II";
    case 3: return "Child";
    case 4: return "Adult";
    case 5: return "Perfect";
    case 6: return "Ultimate";
    default: return "Unknown";
  }
}

void move_menu(LocalState& state, int delta) {
  const auto count = menu_count();
  const auto current = static_cast<int>(state.menu_index);
  state.menu_index = static_cast<std::size_t>((current + delta + static_cast<int>(count)) % static_cast<int>(count));
}

void select_menu(LocalState& state) {
  switch (state.menu_index) {
    case 0: state.screen = LocalScreen::Care; break;
    case 1: state.screen = LocalScreen::StatusPage; break;
    case 2: state.screen = LocalScreen::TrainingMenu; break;
    case 3: state.screen = LocalScreen::BattleMenu; break;
    case 4: state.screen = LocalScreen::Bag; break;
    case 5: state.screen = LocalScreen::Shop; break;
    case 6: state.screen = LocalScreen::Registry; break;
    case 7: state.screen = LocalScreen::Settings; break;
    case 8: state.screen = LocalScreen::Wifi; break;
    default: state.screen = LocalScreen::Home; break;
  }
  state.cursor = 0;
}

void move_home_icon(LocalState& state, int delta) {
  constexpr std::size_t kHomeIconCount = 7;
  const auto current = static_cast<int>(state.home_icon);
  state.home_icon = static_cast<std::size_t>((current + delta + static_cast<int>(kHomeIconCount)) % static_cast<int>(kHomeIconCount));
}

bool can_sleep(const LocalState& state) {
  // A pet with nothing to recover would wake on the next frame, so the sleep action is
  // simply unavailable at full energy and HP (owner's call). This is the same condition
  // that ends sleep by itself, which keeps the two rules describing one state.
  return state.energy < 100 || state.hp < 100;
}

void toggle_sleep(LocalState& state) {
  // Sleep can begin at any time. Waking before full recovery is a disturbance.
  if (state.sleeping) {
    disturb_sleep(state);
    state.sleep_z_ms = 0;
    state.pet_hop = 0;
  } else {
    if (!can_sleep(state)) return;   // fully rested: nothing to sleep off
    state.sleeping = true;
    state.manual_sleep = true;
  }
}

void select_home_icon(LocalState& state) {
  // Slot order recovered from the caption table at image 0x3c135ccc:
  // STATUS, FOOD / MED, TRAIN, BATTLE, SLEEP, DATABASE, SYSTEM (spec points F, G).
  // Slot 4 used to be routed through the old menu map, which opened the bag — the
  // owner saw that as "the sleep button opens the shop".
  if (state.sleeping && state.home_icon >= 1 && state.home_icon <= 3) return;
  switch (state.home_icon) {
    case 0: state.screen = LocalScreen::StatusPage; break;
    case 1: state.screen = LocalScreen::Care; break;
    case 2: state.screen = LocalScreen::TrainingMenu; break;
    case 3: state.screen = LocalScreen::BattleMenu; break;
    case 4: toggle_sleep(state); break;   // stays on Home: this is a toggle
    case 5: state.screen = LocalScreen::Library; break;   // catalog / partner chooser
    default: state.screen = LocalScreen::Settings; break;
  }
}

namespace {

// Evolution gates transcribed from the device terminal help page
// ("阶段分钟 / 训练 / 熟练 / 失误上限"). The page lists the transitions as:
//   幼1 -> 幼2   : 3 минуты, иных требований нет
//   幼2 -> 成长  : 8 минут, 1 тренировка, 熟练 2, не более 12 ошибок
//   成长 -> 成熟 : 20 минут, 3, 6, 5
//   成熟 -> 完全 : 45 минут, 7, 15, 8
//   完全 -> 究极 : 90 минут, 12, 30, 10
// The egg -> 幼1 hatch time was never shown, so its gate stays unknown and the
// pet will not hatch on its own until that number is measured.
// Training/proficiency/mistake columns come from the original image at 0x3c1343e0.
// The image's decoded time values are retained in RECONSTRUCTION-SPEC.md; the
// dwell times below are the owner's pacing choice (2026-11-22) and deliberately
// use uint32_t seconds so the 24h/48h gates fit without truncation.
constexpr std::uint16_t kNoMistakeLimit = 65535;

struct EvolutionGate {
  std::uint32_t seconds;      // owner-selected dwell time required in this stage
  std::uint16_t trainings;    // training sessions started in this stage
  std::uint16_t proficiency;  // 熟练 accumulated in this stage
  std::uint16_t mistake_cap;  // 失误 allowed in this stage; 65535 = unlimited
};

constexpr EvolutionGate kGates[6] = {
    {0, 0, 0, 0},                          // 0 -> 1 uses the separate hatch timer
    {30u * 60u, 0, 0, kNoMistakeLimit},    // 1 -> 2: 30 minutes
    {60u * 60u, 1, 2, 12},                 // 2 -> 3: 1 hour
    {12u * 60u * 60u, 3, 6, 5},            // 3 -> 4: 12 hours
    {24u * 60u * 60u, 7, 15, 8},           // 4 -> 5: 24 hours
    {48u * 60u * 60u, 12, 30, 10},         // 5 -> 6: 48 hours
};

}  // namespace

std::uint32_t win_ratio_permille(const LocalState& state) {
  if (state.battles == 0) return 0;
  const std::uint32_t ratio = (static_cast<std::uint32_t>(state.wins) * 1000u) / state.battles;
  return ratio > 1000u ? 1000u : ratio;
}

std::uint32_t evolution_chance_permille(std::uint32_t ratio, WinRatioModel model) {
  if (model == WinRatioModel::None) return 1000u;
  // Tier tables read straight from the two reference guides. They differ, which
  // is why the model is a parameter instead of a single magic number.
  struct Tier { std::uint32_t min_ratio; std::uint32_t chance; };
  static constexpr Tier kDigivice[] = {{800, 1000}, {700, 700}, {400, 400}};
  static constexpr Tier kDmc[] = {{800, 1000}, {600, 500}, {400, 250}};
  const Tier* tiers = model == WinRatioModel::Digivice ? kDigivice : kDmc;
  // Indexed loop on purpose: a range-for needs std::begin/std::end, which the
  // freestanding host build does not provide.
  for (std::size_t i = 0; i < 3; ++i) {
    if (ratio >= tiers[i].min_ratio) return tiers[i].chance;
  }
  return 0;  // below 40%: the guides agree evolution is impossible
}

std::uint16_t evolution_min_battles(std::uint32_t stage, WinRatioModel model) {
  if (model == WinRatioModel::None) return 0;
  return stage == 4 ? kPerfectStageBattles : 0;
}

std::uint32_t next_random(LocalState& state) {
  // xorshift32: no libc, deterministic from the seed, good enough for a 40% roll.
  std::uint32_t x = state.rng_state ? state.rng_state : 0x2545F491u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  state.rng_state = x;
  return x;
}

std::uint32_t next_walk_random(LocalState& state) {
  std::uint32_t x = state.pet_walk_rng ? state.pet_walk_rng : 0x8D1B92A5u;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  state.pet_walk_rng = x;
  return x;
}

std::uint8_t recent_victories(const LocalState& state) {
  std::uint8_t victories = 0;
  std::uint16_t history = state.battle_history;
  for (std::uint8_t i = 0; i < state.battle_history_count; ++i) {
    victories += static_cast<std::uint8_t>(history & 1u);
    history >>= 1;
  }
  return victories;
}

std::uint32_t dm20_stage_v_chance_permille(std::uint8_t victories) {
  if (victories < 6) return 0;          // below 6 of 15 (40%): impossible
  if (victories >= 12) return 1000;     // 12 of 15 (80%): certain
  return static_cast<std::uint32_t>(victories - 5) * 100u;  // 6..11 -> 10%..60%
}

void record_battle(LocalState& state, bool won) {
  state.battle_dp_gain = 0;
  if (!won && state.battle_started_below_half_hp && state.condition_bonus < 4) {
    ++state.condition_bonus;
  }
  state.battle_started_below_half_hp = false;
  ++state.battles_for_evolution;
  if (won) {
    ++state.wins;
    // A won fight is deliberate engagement, worth the same as a training run.
    const unsigned mood = state.bond + kMoodPerWonBattle;
    state.bond = mood > 100u ? 100u : mood;
    // Battle wins award DP; battle entry itself is paid for with energy, not DP.
    // Owner's call 2026-12-06: a won fight pays five DP.
    constexpr std::uint16_t kDpPerWin = 5;
    constexpr std::uint16_t kDpCap = 999;
    const auto dp_before_reward = state.dp;
    state.dp = static_cast<std::uint16_t>(
        state.dp + kDpPerWin > kDpCap ? kDpCap : state.dp + kDpPerWin);
    state.battle_dp_gain = static_cast<std::uint16_t>(state.dp - dp_before_reward);
  }
  // Newest result enters at bit 0, and only the last 15 survive.
  state.battle_history = static_cast<std::uint16_t>((state.battle_history << 1u) | (won ? 1u : 0u));
  if (state.battle_history_count < 15) ++state.battle_history_count;
}

namespace {

// Local comparison instead of <cstring>: the host test build is freestanding and
// links no libc, so the model must not depend on strcmp.
bool same_text(const char* a, const char* b) {
  if (!a || !b) return false;
  std::size_t i = 0;
  while (a[i] && b[i]) {
    if (a[i] != b[i]) return false;
    ++i;
  }
  return a[i] == b[i];
}

}  // namespace

std::uint16_t egg_mask_for(std::uint8_t egg_id) {
  return egg_id < 16 ? static_cast<std::uint16_t>(1u << egg_id) : 0u;
}

bool jogress_egg_allows(const JogressRule& rule, std::uint16_t egg_mask) {
  // A rule with no egg bits is not version-bound; otherwise the pet's egg must be one
  // of the versions the fusion is published for.
  return rule.eggs == 0 || (rule.eggs & egg_mask) != 0;
}

const JogressRule* find_jogress_any(const char* self, std::uint8_t partner_attribute,
                                    std::uint8_t partner_stage, const char* partner_name,
                                    const JogressRule* rules, std::size_t count,
                                    std::uint16_t egg_mask) {
  if (!self || !rules) return nullptr;
  for (std::size_t i = 0; i < count; ++i) {
    const JogressRule& rule = rules[i];
    if (!rule.from || !same_text(rule.from, self)) continue;
    if (!jogress_egg_allows(rule, egg_mask)) continue;
    if (jogress_partner_matches(rule, partner_attribute, partner_stage, partner_name)) {
      return &rule;
    }
  }
  return nullptr;
}

std::uint8_t stat_gain_for_pool(std::uint8_t pool) {
  const unsigned gain = static_cast<unsigned>(pool) * 3u / 5u;
  return static_cast<std::uint8_t>(gain > 255u ? 255u : gain);
}

void seed_battle_stats(LocalState& state) {
  const BattleForm* form = battle_form_by_name(state.species);
  const std::uint16_t power = form != nullptr ? form->power : 10;
  // Derived from power with the same ratios the enemy side uses, so a form's stats and
  // its generated power stay in step. Documented as our mapping: the binary gives the
  // stat list and the training gains, not the seeding formula.
  // Ratios as before, but with a floor of 1: a Baby I has power 1 in the source tables
  // (Pitchmon 1, Botamon basePower 5), so the plain division rounded every stat to 0 and
  // the status screen looked like it was showing placeholders for a living pet.
  const auto stat = [](std::uint16_t value) {
    return static_cast<std::uint8_t>(value == 0 ? 1 : (value > 255 ? 255 : value));
  };
  state.battle_stat[0] = stat(static_cast<std::uint16_t>(power / 2 + 1));   // LIFE
  state.battle_stat[1] = stat(static_cast<std::uint16_t>(power / 4));       // MEL ATK
  state.battle_stat[2] = stat(static_cast<std::uint16_t>(power / 5));       // MEL DEF
  state.battle_stat[3] = stat(static_cast<std::uint16_t>(power / 5));       // RNG ATK
  state.battle_stat[4] = stat(static_cast<std::uint16_t>(power / 6));       // RNG DEF
  state.battle_stat[5] = stat(static_cast<std::uint16_t>(power / 8));       // SPEED
}

// Forms that older saves may still carry but the catalogue no longer has. The
// replacement depends on the egg that produced the pet, which is the same rule the
// published charts use: Ver.1 ships the Virus form, the Pendulum eggs the Vaccine one.
// The form our own line has at each stage. Used only to repair a save whose species
// name was lost, never to choose an evolution.
const char* line_form_for_stage(std::uint8_t stage) {
  switch (stage) {
    case 1: return "Botamon";
    case 2: return "Koromon";
    case 3: return "Agumon";
    case 4: return "Greymon";
    case 5: return "Metal Greymon (Virus)";
    case 6:
    case 7: return "Blitz Greymon";
    default: return nullptr;
  }
}

const char* legacy_species_name(std::uint8_t origin_egg_id, const char* name) {
  if (name == nullptr) return nullptr;
  if (!same_text(name, "Metal Greymon")) return nullptr;
  // Egg ids follow egg_name_at(): 0..4 are Ver.1..Ver.5, 8 is Metal Empire and
  // 10 is Virus Busters. Anything else keeps the Ver.1 form, the one our line used.
  switch (origin_egg_id) {
    case 8:   // Metal Empire
    case 10:  // Virus Busters
      return "Metal Greymon (Vaccine)";
    default:
      return "Metal Greymon (Virus)";
  }
}

bool set_species(LocalState& state, const char* name) {
  if (name == nullptr) return false;
  const BattleForm* form = battle_form_by_name(name);
  if (form != nullptr) {
    const bool changed = state.species == nullptr || !same_text(state.species, form->name);
    std::uint8_t trained_bonus[6] = {};
    if (changed) {
      // battle_stat stores the current form's base plus permanent training gains.
      // Keep only the gained portion when rebasing onto a new form.
      const BattleForm* old_form = battle_form_by_name(state.species);
      if (old_form != nullptr) {
        const std::uint8_t old_base[6] = {
            static_cast<std::uint8_t>(old_form->power / 2 + 1),
            static_cast<std::uint8_t>(old_form->power / 4 ? old_form->power / 4 : 1),
            static_cast<std::uint8_t>(old_form->power / 5 ? old_form->power / 5 : 1),
            static_cast<std::uint8_t>(old_form->power / 5 ? old_form->power / 5 : 1),
            static_cast<std::uint8_t>(old_form->power / 6 ? old_form->power / 6 : 1),
            static_cast<std::uint8_t>(old_form->power / 8 ? old_form->power / 8 : 1),
        };
        for (std::size_t i = 0; i < 6; ++i)
          trained_bonus[i] = state.battle_stat[i] > old_base[i]
              ? static_cast<std::uint8_t>(state.battle_stat[i] - old_base[i]) : 0;
      }
    }
    state.species = form->name;
    state.stage = form->stage;
    // A new form gets its own base stats while keeping permanent training gains.
    if (changed) {
      seed_battle_stats(state);
      for (std::size_t i = 0; i < 6; ++i) {
        const unsigned sum = static_cast<unsigned>(state.battle_stat[i]) + trained_bonus[i];
        state.battle_stat[i] = static_cast<std::uint8_t>(sum > 255u ? 255u : sum);
      }
    }
    return true;
  }
  // Eggs and other non-fighting forms are not in the battle table (they have no
  // power, so no stats), but they are still species with a stage. Without this
  // fallback a Digitama could never be chosen at all — which is exactly why the
  // egg stage used to keep the dead pet's name.
  for (std::size_t i = 0; i < sizeof(kSpeciesCatalog) / sizeof(kSpeciesCatalog[0]); ++i) {
    if (same_text(kSpeciesCatalog[i].name, name)) {
      state.species = kSpeciesCatalog[i].name;
      state.stage = kSpeciesCatalog[i].stage;
      return true;
    }
  }
  return false;
}

bool jogress_with_partner(LocalState& self, const LocalState& partner, const char* to,
                          std::uint8_t target_stage, const JogressRule* rules,
                          std::size_t count, std::uint16_t egg_mask) {
  if (!self.species || !partner.species) return false;
  const BattleForm* partner_form = battle_form_by_name(partner.species);
  if (!partner_form) return false;
  return apply_jogress(self, self.species, to, target_stage, partner_form->attribute,
                       static_cast<std::uint8_t>(partner_form->stage), partner_form->name,
                       rules, count);
}

std::uint8_t attribute_mask_bit(std::uint8_t attribute) {
  switch (attribute) {
    case 0: return 1;  // Vaccine
    case 1: return 2;  // Virus
    case 2: return 4;  // Data
    default: return 8; // Free
  }
}

bool jogress_partner_matches(const JogressRule& rule, std::uint8_t partner_attribute,
                             std::uint8_t partner_stage, const char* partner_name) {
  if (rule.kind == 0) {
    if ((rule.attributes & attribute_mask_bit(partner_attribute)) == 0) return false;
    return partner_stage == rule.stage;
  }
  // Named partner: the name is the requirement, the product is documentation.
  if (!rule.partner || !partner_name) return false;
  return same_text(rule.partner, partner_name);
}

const JogressRule* find_jogress(const char* self, const char* to,
                                std::uint8_t partner_attribute,
                                std::uint8_t partner_stage, const char* partner_name,
                                const JogressRule* rules, std::size_t count,
                                std::uint16_t egg_mask) {
  if (!self || !to || !rules) return nullptr;
  for (std::size_t i = 0; i < count; ++i) {
    const JogressRule& rule = rules[i];
    if (!rule.from || !rule.to) continue;
    if (!same_text(rule.from, self) || !same_text(rule.to, to)) continue;
    if (!jogress_egg_allows(rule, egg_mask)) continue;
    if (jogress_partner_matches(rule, partner_attribute, partner_stage, partner_name)) {
      return &rule;
    }
  }
  return nullptr;
}

bool apply_jogress(LocalState& state, const char* self, const char* to,
                   std::uint8_t target_stage, std::uint8_t partner_attribute,
                   std::uint8_t partner_stage, const char* partner_name,
                   const JogressRule* rules, std::size_t count,
                   std::uint16_t egg_mask) {
  const JogressRule* rule = find_jogress(self, to, partner_attribute, partner_stage,
                                         partner_name, rules, count, egg_mask);
  if (!rule) return false;
  // Super Ultimate is a real stage (7): a fusion into Grace Novamon is not clamped to
  // stage 6, which left the pet one stage short of the form it just became.
  state.stage = target_stage > 7 ? 7 : target_stage;
  // A Jogress is immediate, so the stage clock restarts but the accumulated
  // trainings, proficiency and mistakes are left alone.
  state.stage_timer_ms = 0;
  state.evolution_rolled = false;
  return true;
}

// The egg a species came from, found by walking the evolution table forward from each
// Digitama. A pet that never went through choose_egg (console species/stage, a legacy
// save) carries origin_egg_id == 0xFF; without this lookup the death animation and the
// trait both fell back to the generic egg instead of the Digitama the player picked.
bool egg_line_reaches(std::uint8_t egg, const char* species) {
  if (species == nullptr || egg >= egg_count()) return false;
  const char* start = egg_name_at(egg);
  if (start == nullptr) return false;
  constexpr std::size_t kQueueMax = 512;
  const char* queue[kQueueMax];
  std::size_t head = 0;
  std::size_t tail = 1;
  queue[0] = start;
  while (head < tail) {
    const char* current = queue[head++];
    if (same_text(current, species)) return true;
    for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
      const EvolutionRule& rule = kEvolutionRules[i];
      if (rule.to == nullptr || !same_text(rule.from, current)) continue;
      if (!evolution_egg_allows(rule.eggs, egg)) continue;
      bool seen = false;
      for (std::size_t j = 0; j < tail; ++j) {
        if (same_text(queue[j], rule.to)) {
          seen = true;
          break;
        }
      }
      if (!seen && tail < kQueueMax) queue[tail++] = rule.to;
    }
  }
  return false;
}

std::uint8_t egg_id_for_species(const char* species) {
  if (species == nullptr) return 0xFF;
  for (std::size_t egg = 0; egg < egg_count(); ++egg) {
    if (egg_line_reaches(static_cast<std::uint8_t>(egg), species))
      return static_cast<std::uint8_t>(egg);
  }
  return 0xFF;
}

std::uint16_t traited_power_bonus(std::uint8_t dying_stage) {
  // Digital Monster Color FAQ, quoted: the traited egg "will increase the power of the
  // Digimon that hatches from it by a specific amount depending on its current
  // evolutionary stage: 5, 8, 15 and 25 for Stages III, IV, V and VI respectively".
  // One fixed value per egg — there is no accumulation, so a second trait replaces the
  // first instead of adding to it.
  switch (dying_stage) {
    case 3: return 5;
    case 4: return 8;
    case 5: return 15;
    case 6: return 25;
    default: return 0;
  }
}

bool traited_egg_awarded(LocalState& state, const EggContext& context,
                         EggProduct product, const EggConfig& config) {
  (void)product;  // Pendulum Color decides eligibility, the DMC table the amount.
  if (context.stage < config.min_stage) return false;
  // Owner-adjusted Stage IV+ rule: missed the next evolution gate in Stage
  // IV/V, or held the current form >= 48h; win ratio >= 60%.
  const bool evolved_window =
      context.stage_four_failed_to_evolve || context.stage_five_failed_to_evolve ||
      context.hours_in_current_form >= config.trait_hours;
  const bool awarded = evolved_window &&
      context.win_ratio_permille >= config.pendulum_min_win_permille;

  if (awarded) {
    // The trait is attached to the egg the pet came from: the canon bonus belongs to
    // "the Digimon that hatches from it", so showing or granting it on any other egg
    // was wrong. A fresh award replaces whatever trait was waiting.
    const std::uint8_t egg = state.origin_egg_id < egg_count()
        ? state.origin_egg_id
        : egg_id_for_species(state.species);
    state.traited_egg_pending = egg < egg_count();
    state.traited_egg_id = egg;
    state.traited_egg_bonus = traited_power_bonus(context.stage);
  }
  return awarded;
}

std::uint8_t injury_death_limit(EggProduct product, std::uint8_t stage) {
  (void)product;  // The injury threshold is shared across device variants.
  // 12 injuries through Stage III; 20 starting at Stage IV.
  return stage >= 4 ? 20 : 12;
}

void tick_death_clock(LocalState& state, std::uint32_t dt_ms,
                      const DeathConfig& config) {
  // Rest pauses need decay and the stage clock; the starvation/injury death
  // clocks must pause as well. Otherwise a pet can die in its sleep despite the
  // documented lifecycle rule that sleep suspends the death clock.
  if (state.sleeping) return;
  // Keep the legacy elapsed-empty timer for diagnostics/save compatibility;
  // Pendulum Color death is based on empty-meter events, not elapsed hours.
  if (state.hunger_hearts == 0 || state.strength_hearts == 0) {
    state.starving_ms += dt_ms;
  } else {
    state.starving_ms = 0;
  }
  // Injury: a prolonged injury earns one Condition heart, once per injury episode
  // (owner: the mechanic is wanted). Two things made the old version wrong. First,
  // `injured_ms += dt_ms` counted a single stalled frame as an hour of suffering, so
  // the heart could arrive instantly after a clock jump; each tick now contributes at
  // most kMaxInjuryTickMs, and a real hour has to be accumulated frame by frame.
  // Second, the accumulator survived inside the episode only, which is correct, but
  // the flag was also cleared by any heal-then-hurt within one frame; it is now reset
  // exactly where the exposure it guards is reset.
  constexpr std::uint32_t kMaxInjuryTickMs = 60u * 1000u;
  if (state.injured) {
    state.injured_ms += dt_ms > kMaxInjuryTickMs ? kMaxInjuryTickMs : dt_ms;
    if (!state.injury_condition_awarded &&
        state.injured_ms >= config.injury_condition_ms) {
      if (state.condition_bonus < 4) ++state.condition_bonus;
      state.injury_condition_awarded = true;
    }
  } else {
    state.injured_ms = 0;
    state.injury_condition_awarded = false;
  }
}

namespace {
bool death_evolution_requirements_met(const LocalState& state, WinRatioModel model);
}

DeathCause death_cause(const LocalState& state, EggProduct product,
                       const DeathConfig& config, WinRatioModel model) {
  if (state.injuries >= injury_death_limit(product, state.stage)) return DeathCause::Injuries;
  if (state.hunger_empty_count >= 20) return DeathCause::StarvationCount;
  if (state.injured_ms >= config.injured_ms) return DeathCause::InjuredTooLong;
  const bool mistake_threshold = state.mistakes >= config.neglect_mistakes;
  if (mistake_threshold && (state.stage == 4 || state.stage == 5)) {
    const auto& gate = kGates[state.stage];
    const bool timer_expired = state.stage_timer_ms >= gate.seconds * 1000u;
    if (timer_expired && !death_evolution_requirements_met(state, model))
      return DeathCause::Neglect;
  }
  if (mistake_threshold && state.stage >= 6 &&
      state.stage_timer_ms >= 48u * 60u * 60u * 1000u)
    return DeathCause::Neglect;
  return DeathCause::None;
}

bool check_death(const LocalState& state, EggProduct product, const DeathConfig& config) {
  return death_cause(state, product, config) != DeathCause::None;
}

void dye_and_reset(LocalState& state, EggProduct product, const EggConfig& config) {
  const char* dying_species = state.species;
  std::uint8_t origin_egg_id = state.origin_egg_id;
  if (origin_egg_id >= egg_count()) origin_egg_id = egg_id_for_species(dying_species);
  EggContext context;
  context.stage = static_cast<std::uint8_t>(state.stage);
  // Reaching the next-stage gate without evolving counts as "failed" for IV/V.
  const bool stage_four_failed =
      state.stage == 4 && state.stage_timer_ms >= kGates[4].seconds * 1000u;
  const bool stage_five_failed =
      state.stage == 5 && state.stage_timer_ms >= kGates[5].seconds * 1000u;
  context.stage_four_failed_to_evolve = stage_four_failed;
  context.stage_five_failed_to_evolve = stage_five_failed;
  context.hours_in_current_form = state.stage_timer_ms / 3600000u;
  context.win_ratio_permille = win_ratio_permille(state);

  const bool traited = traited_egg_awarded(state, context, product, config);
  const std::uint8_t traited_egg_id = state.traited_egg_id;
  const std::uint16_t traited_bonus = traited ? state.traited_egg_bonus : 0;

  // A death starts a genuinely new life. Only the device clock/random streams and the
  // trait earned for an egg carry over; pet stats, inventory, resources, records and
  // unlock slots all return to their fresh-save defaults. Egg unlocks live outside
  // LocalState and therefore remain profile-wide.
  const std::uint32_t clock = state.clock_seconds;
  const std::uint16_t clock_remainder = state.clock_remainder_ms;
  const std::uint32_t rng = state.rng_state;
  const std::uint32_t walk_rng = state.pet_walk_rng;
  state = LocalState{};
  state.clock_seconds = clock;
  state.clock_remainder_ms = clock_remainder;
  state.hatched_clock_seconds = clock;
  state.rng_state = rng;
  state.pet_walk_rng = walk_rng;
  // No power carries over by itself. Only an egg that earned a trait keeps one, and
  // that trait is spent when that egg is chosen (see choose_egg). Stacking a new trait
  // on an old one is not in the rules and used to inflate every later generation.
  state.trait_power = 0;
  state.traited_egg_pending = traited && traited_bonus != 0;
  state.traited_egg_id = traited ? traited_egg_id : 0xFF;
  state.traited_egg_bonus = traited ? traited_bonus : 0;
  state.origin_egg_id = origin_egg_id;
  state.cursor = origin_egg_id < egg_count() ? origin_egg_id : 0;
}

void hatch_egg(LocalState& state, std::uint8_t to_stage) {
  state.stage = to_stage > 6 ? 6 : to_stage;
  state.stage_timer_ms = 0;
  state.injuries = 0;
  // A pet that starts life at Child or above starts with half a bar. Evolution already
  // carries kMoodCarryAfterEvolution into every new form; this covers the paths that
  // skip evolution (a debug console stage jump, a legacy save, a hatched grown form),
  // where the pet used to sit at Mood 0 and could not open the Child gate at all.
  if (state.stage >= kMoodGateFromStage && state.bond < kMoodCarryAfterEvolution) {
    state.bond = kMoodCarryAfterEvolution;
    state.bond_decay_ms = 0;
  }
  // The trait was spent when the egg carrying it was chosen (choose_egg), so hatching
  // has nothing left to do here. Clearing the flag again kept an unused trait alive in
  // the save, which then appeared on whatever egg was picked next.
}

std::uint16_t bonus_power(const LocalState& state) { return state.trait_power; }

bool slot_unlocked(const LocalState& state, std::uint8_t slot) {
  if (slot < 6 || slot > 7) return false;
  return (state.slots_unlocked & (1u << (slot - 6))) != 0;
}

void record_link_battle(LocalState& state) {
  if (state.link_battles < 0xFFFF) ++state.link_battles;
  if (state.link_battles_form < 0xFFFF) ++state.link_battles_form;
  // Owner decision (2026-11-18): the slots open on a count of human battles,
  // not on "any link battle at all".
  //   slot 6 — at least one battle against another person;
  //   slot 7 — five of them.
  if (state.link_battles >= 1) unlock_slot(state, 6);
  if (state.link_battles >= 5) unlock_slot(state, 7);
}

void record_link_result(LocalState& state, bool won) {
  record_link_battle(state);
  std::uint16_t& counter = won ? state.link_wins : state.link_losses;
  if (counter < 0xFFFF) ++counter;
}

bool apply_battle_injury(LocalState& state, std::uint8_t canon_chance_pct) {
  // The config values are the published percentages (25% after a win, 50% after a
  // loss). Owner requested half those odds, so roll against 200: 25/200 is exactly
  // 12.5% and 50/200 is exactly 25%.
  if ((next_random(state) % 200u) >= canon_chance_pct) return false;
  state.injured = true;
  state.injured_ms = 0;
  state.injury_condition_awarded = false;
  // Injuries accumulate per form and are the death cause the model can track. The
  // link fight used to set the flag without counting it, so a pet could lose an
  // online fight, sit injured, and still never reach the injury limit.
  if (state.injuries < 0xFFFF) ++state.injuries;
  return true;
}

std::uint8_t condition_hearts(const LocalState& state) {
  // Condition combines one heart per care mistake with one heart per loss after
  // entering battle below half HP. Both counters are per-form; total is capped at 4.
  const std::uint8_t mistakes = state.mistakes > 4 ? 4 : static_cast<std::uint8_t>(state.mistakes);
  const unsigned total = static_cast<unsigned>(mistakes) + state.condition_bonus;
  return static_cast<std::uint8_t>(total > 4 ? 4 : total);
}

std::uint8_t effort_hearts(const LocalState& state) {
  // Owner, 2026-11-18: "effort будет насчитываться по 1 сердцу за 10 тренировок\боев"
  // — one heart per ten trainings or battles combined, capped at four.
  constexpr std::uint16_t kUnitsPerHeart = 10;
  const std::uint32_t units = static_cast<std::uint32_t>(state.training_actions) +
                              static_cast<std::uint32_t>(state.battles_for_evolution);
  const std::uint32_t hearts = units / kUnitsPerHeart;
  return static_cast<std::uint8_t>(hearts > 4 ? 4 : hearts);
}

void unlock_slot(LocalState& state, std::uint8_t slot) {
  if (slot < 6 || slot > 7) return;
  state.slots_unlocked = static_cast<std::uint8_t>(
      state.slots_unlocked | (1u << (slot - 6)));
}

bool slot_requirement_satisfied(const LocalState& state, bool needs_slot,
                                std::uint8_t slot) {
  // A requirement labelled "Slot N unlocked" needs the slot open; one labelled
  // "Slot N not unlocked" needs it closed. Both are real evolution paths.
  if (slot < 6 || slot > 7) return true;  // no slot involved
  const bool open = slot_unlocked(state, slot);
  return needs_slot ? open : !open;
}

bool has_mode_change(const char* species) {
  if (!species) return false;
  for (std::size_t i = 0; i < mode_change_count(); ++i) {
    if (kModeChanges[i].from && same_text(kModeChanges[i].from, species)) return true;
  }
  return false;
}

bool apply_mode_change(LocalState& state, const char* species,
                       const ModeChangeRule* rules, std::size_t count) {
  if (!species || !rules) return false;
  for (std::size_t i = 0; i < count; ++i) {
    const ModeChangeRule& rule = rules[i];
    if (!rule.from || !rule.to) continue;
    if (!same_text(rule.from, species)) continue;
    state.stage = rule.to_stage;
    state.mode_form = rule.to;
    // The species itself changes into the Mode form: without this the pet keeps
    // its old name for sprites and Jogress lookups while standing at stage 7.
    state.species = rule.to;
    return true;
  }
  return false;
}

GateInfo gate_info(std::uint32_t stage) {
  const EvolutionGate& gate = kGates[stage > 5 ? 5 : stage];
  return GateInfo{gate.seconds, gate.trainings, gate.proficiency, gate.mistake_cap};
}

std::uint32_t stress_gate_limit() { return 80; }

std::uint8_t skill_charges_max(std::uint8_t stage) {
  if (stage < 3) return 0;                       // babies do not fight
  const std::uint8_t max = static_cast<std::uint8_t>(5u * (stage - 2u));   // 5, 10, 15, 20
  return max > 20 ? 20 : max;
}

namespace {

constexpr std::uint16_t kEvCare = 1u << 0;
constexpr std::uint16_t kEvTrain = 1u << 1;
constexpr std::uint16_t kEvBattles = 1u << 2;
constexpr std::uint16_t kEvDisturb = 1u << 3;
constexpr std::uint16_t kEvCondition = 1u << 4;
constexpr std::uint16_t kEvEffort = 1u << 5;
constexpr std::uint16_t kEvWinRatio = 1u << 6;
constexpr std::uint16_t kEvBlocked = 1u << 7;
// The byte is full (0..6 counters, 7 blocked), so flags are 16-bit: overfeeding takes
// bit 8, link battles bit 9, and bit 10 marks a row that lists a Jogress route.
constexpr std::uint16_t kEvOverfeed = 1u << 8;
// A row that exists for the card's Jogress block: the requirement is a partner, not a
// counter, so it is never taken by the stage clock. Marked per row, because one pair can
// be both a plain evolution and a fusion (Garurumon -> Metal Mamemon on Ver.2).
constexpr std::uint16_t kEvJogressRow = 1u << 10;
// Battles against a real person. This stands in for quest mode, which the owner cut.
constexpr std::uint16_t kEvLink = 1u << 9;

// Conditions we actually have a faithful field for. Condition and effort hearts
// are NOT among them: the model has no such counters, and inventing a mapping from
// hunger or EV pools would be a guess dressed as data. The generator marks any
// rule that needs them as BLOCKED, and a blocked rule is never selected — not even
// as a fallback, which is what used to let the game reach a form through
// conditions that were never checked.
constexpr std::uint16_t kEvEvaluable =
    kEvCare | kEvTrain | kEvBattles | kEvDisturb | kEvWinRatio | kEvCondition | kEvEffort |
    kEvOverfeed | kEvLink;

std::uint8_t species_stage_of(const char* name) {
  if (name == nullptr) return 0;
  for (std::size_t i = 0; i < sizeof(kSpeciesCatalog) / sizeof(kSpeciesCatalog[0]); ++i) {
    const char* a = kSpeciesCatalog[i].name;
    const char* b = name;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a == *b) return kSpeciesCatalog[i].stage;
  }
  return 0;
}

// The stage of a form as the pet's own Digitama family sees it. Almost every species has
// one stage; kDualStageSpecies lists the exceptions, where the DMC and Pendulum cards
// disagree (Whamon is Adult on Ver.2 and Perfect on the Pendulum). Using the catalog
// value for both made such a pet stand one stage too high and lose every row into the
// next stage.
bool species_is_dual_stage(const char* name) {
  if (name == nullptr) return false;
  for (std::size_t i = 0; i < dual_stage_count(); ++i) {
    const char* a = kDualStageSpecies[i].name;
    const char* b = name;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a == *b) return true;
  }
  return false;
}

std::uint8_t species_stage_for_egg(const char* name, std::uint8_t egg) {
  const std::uint8_t stage = species_stage_of(name);
  if (name == nullptr || egg >= egg_count()) return stage;
  for (std::size_t i = 0; i < dual_stage_count(); ++i) {
    const SpeciesStageByFamily& entry = kDualStageSpecies[i];
    const char* a = entry.name;
    const char* b = name;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a != *b) continue;
    return egg < 5 ? entry.dmc_stage : entry.pend_stage;
  }
  return stage;
}

bool rule_matches(const LocalState& state, const EvolutionRule& rule) {
  // Egg scope first: the published charts are per product family, so a branch that
  // belongs to the Ver.1-5 eggs is not a route for a Pendulum-born pet. A curated
  // edge is narrower still and names one Digitama (0x80|id): Mokumon hatches from
  // both Nightmare Soldiers and Celestial Walker, and without the exact scope the
  // Nightmare Soldiers pet walked straight into the Celestial Walker line.
  if (!evolution_egg_allows(rule.eggs, state.origin_egg_id)) return false;
  // One shape for every axis: a flagged bound must contain the current value.
  // Digital Monster Color and Pendulum differ only in which axes they set, so
  // there is no per-product evaluation path to keep in sync.
  const auto within = [](unsigned value, unsigned lo, unsigned hi) {
    return value >= lo && value <= hi;
  };
  if ((rule.flags & kEvCare) && !within(state.mistakes, rule.care_min, rule.care_max))
    return false;
  if ((rule.flags & kEvTrain) &&
      !within(state.training_actions, rule.train_min, rule.train_max)) return false;
  if ((rule.flags & kEvBattles) &&
      !within(state.battles_for_evolution, rule.battle_min, rule.battle_max)) return false;
  if ((rule.flags & kEvDisturb) &&
      !within(state.sleep_disturbances, rule.disturb_min, rule.disturb_max)) return false;
  if ((rule.flags & kEvCondition) &&
      !within(condition_hearts(state), rule.condition_min, rule.condition_max)) return false;
  if ((rule.flags & kEvEffort) &&
      !within(effort_hearts(state), rule.effort_min, rule.effort_max)) return false;
  if ((rule.flags & kEvLink) &&
      !within(state.link_battles_form, rule.link_min, rule.link_max)) return false;
  if ((rule.flags & kEvOverfeed) &&
      !within(state.overfeed, rule.overfeed_min, rule.overfeed_max)) return false;
  // The published threshold is a percentage ("Win Ratio 60% or higher"), while the
  // meter is permille. Comparing them directly made an 80% branch pass at 8%, so every
  // win-rate condition in the table was ten times too easy.
  if ((rule.flags & kEvWinRatio) &&
      win_ratio_permille(state) < static_cast<std::uint32_t>(rule.win_ratio_min) * 10u)
    return false;
  // Version slots are a real field, so this condition is checked rather than
  // guessed: 1 means the slot must be unlocked, 0 means it must still be locked.
  if (rule.slot_index != 0) {
    const bool unlocked = slot_unlocked(state, rule.slot_index);
    if (rule.slot_state != 0 ? !unlocked : unlocked) return false;
  }
  return true;
}

}  // namespace

bool is_egg_species(const char* name) { return name != nullptr && species_stage_of(name) == 0; }

namespace {

const EvolutionRule* find_rule(const char* from, const char* to) {
  if (from == nullptr || to == nullptr) return nullptr;
  for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
    const EvolutionRule& rule = kEvolutionRules[i];
    const char* a = rule.from;
    const char* b = from;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a != *b) continue;
    a = rule.to;
    b = to;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a == *b) return &rule;
  }
  return nullptr;
}

bool is_jogress_edge(const char* from, const char* to) {
  if (from == nullptr || to == nullptr) return false;
  for (std::size_t i = 0; i < jogress_rule_count(); ++i) {
    const JogressRule& rule = kJogressRules[i];
    if (same_text(rule.from, from) && same_text(rule.to, to)) return true;
  }
  return false;
}

bool has_recorded_evolution_to_stage(const char* from, std::uint8_t stage) {
  if (from == nullptr) return false;
  for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
    const EvolutionRule& rule = kEvolutionRules[i];
    if (same_text(rule.from, from) && species_stage_of(rule.to) == stage) return true;
  }
  return false;
}

}  // namespace

bool form_is_final(const LocalState& state) {
  if (state.stage == 0) return false;          // the egg runs on its hatch clock
  if (state.species == nullptr) return false;
  const std::uint8_t next = static_cast<std::uint8_t>(state.stage + 1);
  for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
    const EvolutionRule& rule = kEvolutionRules[i];
    if (!same_text(rule.from, state.species)) continue;
    if (species_stage_of(rule.to) != next) continue;
    // A Jogress needs a partner, not a dwell time, and a blocked edge is no route at
    // all: neither gives this form a stage gate.
    if ((rule.flags & kEvJogressRow) != 0) continue;
    if ((rule.flags & kEvBlocked) != 0) continue;
    return false;
  }
  return true;
}

bool evolution_rule_is_blocked(const char* from, const char* to) {
  if (from == nullptr || to == nullptr) return true;
  // "Blocked" is a property of every row for the pair: a pair that is a fusion on one
  // product and a plain evolution on another is not blocked, because the plain row can
  // still be taken by the stage clock.
  bool any_row = false;
  for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
    const EvolutionRule& rule = kEvolutionRules[i];
    if (!same_text(rule.from, from) || !same_text(rule.to, to)) continue;
    any_row = true;
    if ((rule.flags & kEvBlocked) == 0 && (rule.flags & kEvJogressRow) == 0) return false;
  }
  return true || !any_row;
}

bool evolution_requires_jogress(const char* from, const char* to) {
  return is_jogress_edge(from, to);
}

bool evolution_is_jogress_row(std::uint16_t flags) { return (flags & kEvJogressRow) != 0; }

bool evolution_rule_matches(const LocalState& state, const EvolutionRule& rule) {
  if ((rule.flags & kEvBlocked) != 0) return false;
  // A fusion ROW is executed from the Partner screen, never by the stage clock, so it
  // must never read as an available evolution even when its bounds look satisfied. The
  // check is per row: Garurumon -> Metal Mamemon is a plain Ver.2 evolution and a fusion
  // on Virus Busters, and judging the name hid the evolution.
  if ((rule.flags & kEvJogressRow) != 0) return false;
  return rule_matches(state, rule);
}

bool evolution_rule_matches(const LocalState& state, const char* from, const char* to) {
  if (from == nullptr || to == nullptr) return false;
  // A pair can carry several rows once alternatives are kept apart: the edge is open
  // when any one of them holds, not only the first row in the table.
  for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
    const EvolutionRule& rule = kEvolutionRules[i];
    if (!same_text(rule.from, from) || !same_text(rule.to, to)) continue;
    if (evolution_rule_matches(state, rule)) return true;
  }
  return false;
}

namespace {
const char* const* g_fallback_names = nullptr;
std::size_t g_fallback_count = 0;
}  // namespace

void set_evolution_fallback(const char* const* names, std::size_t count) {
  g_fallback_names = names;
  g_fallback_count = count;
}

const char* next_species_for(const LocalState& state, std::uint32_t roll) {
  if (state.species == nullptr) return nullptr;
  const std::uint8_t next_stage = static_cast<std::uint8_t>(state.stage + 1);
  // A dual-stage species is counted the way its own Digitama family counts it; every
  // other form uses the stage it actually stands on (which the gate also uses).
  const std::uint8_t self_stage = species_is_dual_stage(state.species)
      ? species_stage_for_egg(state.species, state.origin_egg_id)
      : state.stage;
  int best_priority = 256;
  int best_score = -1;
  int ties = 0;
  int pick = -1;

  for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
    const EvolutionRule& rule = kEvolutionRules[i];
    // Only edges from this form into the next stage: a Mode form (stage 7) is a
    // device action, not a timed evolution.
    const char* a = rule.from;
    const char* b = state.species;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a != *b) continue;
    if (species_stage_for_egg(rule.to, state.origin_egg_id) !=
        static_cast<std::uint8_t>(self_stage + 1)) continue;
    // A Jogress row needs a partner, so it is not a branch this clock can take. The
    // pair lookup this replaces also hid a plain evolution sharing its name.
    if ((rule.flags & kEvJogressRow) != 0) continue;
    // A rule with requirements we cannot judge is out of reach entirely. This is
    // the difference between "no conditions" and "conditions we dropped".
    if ((rule.flags & kEvBlocked) != 0) continue;

    // A rule is "judged" if it has a counter condition OR a version-slot gate.
    const bool judged = (rule.flags & kEvEvaluable) != 0 || rule.slot_index != 0;
    int score = 0;
    if (judged) {
      if (!rule_matches(state, rule)) continue;
      for (std::uint16_t bit = 0; bit < 10; ++bit) {
        if (rule.flags & (1u << bit)) ++score;
      }
      if (rule.slot_index != 0) ++score;   // a slot gate is a real condition too
    }

    // The source decides first: the device's own line must not be preempted by
    // another product's branch. Only within one source does specificity decide.
    if (rule.priority < best_priority ||
        (rule.priority == best_priority && score > best_score)) {
      best_priority = rule.priority;
      best_score = score;
      ties = 1;
      pick = static_cast<int>(i);
    } else if (rule.priority == best_priority && score == best_score) {
      // Equally good routes. Taking the first row forever is what made a form with
      // several condition-less branches advertise routes that could never happen:
      // the card listed two forms and the pet always became the first one. The roll
      // turns that tie into a real choice; roll 0 (the UI preview) keeps the first.
      ++ties;
      const std::uint32_t slot = roll ? roll % static_cast<std::uint32_t>(ties) : 0;
      if (slot == static_cast<std::uint32_t>(ties - 1)) pick = static_cast<int>(i);
    }
  }
  return pick >= 0 ? kEvolutionRules[pick].to : nullptr;
}

namespace {
bool death_evolution_requirements_met(const LocalState& state, WinRatioModel model) {
  if (state.stage < 4 || state.stage > 5) return false;
  const EvolutionGate& gate = kGates[state.stage];
  if (state.stage_timer_ms < gate.seconds * 1000u ||
      state.proficiency < gate.proficiency ||
      (gate.mistake_cap != kNoMistakeLimit && state.mistakes > gate.mistake_cap) ||
      state.training_actions < gate.trainings) return false;

  if (model != WinRatioModel::None) {
    if (state.battles_for_evolution < evolution_min_battles(state.stage, model)) return false;
    const std::uint32_t chance = model == WinRatioModel::Dm20Window
        ? dm20_stage_v_chance_permille(recent_victories(state))
        : evolution_chance_permille(win_ratio_permille(state), model);
    if (chance == 0 || (chance < 1000 && state.evolution_rolled)) return false;
  }

  if (next_species_for(state) != nullptr) return true;
  // Match tick_evolution's generic fallback, but never bypass a known branch
  // whose actual requirements are unmet.
  const auto next = static_cast<std::size_t>(state.stage + 1u);
  return !has_recorded_evolution_to_stage(state.species,
                                           static_cast<std::uint8_t>(state.stage + 1u)) &&
      g_fallback_names != nullptr && next < g_fallback_count &&
      g_fallback_names[next] != nullptr;
}
}  // namespace

void tick_evolution(LocalState& state, std::uint32_t dt_ms, WinRatioModel model,
                    std::uint16_t min_battles) {
  // Eggs have a separate hatch clock (`egg_timer_ms`); never advance the
  // post-hatch stage clock while stage==0.
  if (state.stage == 0) return;
  // Stage VI has no next form on this clock, but its timer must keep running:
  // `death_cause` bills negligence at stage 6 after 48 hours, and freezing the timer
  // here made that death rule unreachable in play (the unit test only ever reached it
  // by assigning the field by hand). Run the clock, then stop before the gate.
  const bool terminal_stage = state.stage >= 6;
  // Sleeping slowly relieves stress; the original's rate is not measured, so a
  // gentle one point per 10 seconds is used.
  if (state.stress > 0) {
    // Sleep is the fast way down (one point per ten seconds). Awake it also settles,
    // but slowly: without that, stress only ever climbed — training adds two per
    // session, nothing removed it while the pet was up, and once it passed the gate
    // the stage clock froze for good. Both rates are OUR tuning; the original's help
    // documents the threshold ("压力<%u"), not the recovery.
    std::uint32_t acc = static_cast<std::uint32_t>(state.stress_acc_ms) + dt_ms;
    const std::uint32_t period = state.sleeping ? 10000u : 60000u;
    while (acc >= period && state.stress > 0) {
      acc -= period;
      --state.stress;
    }
    state.stress_acc_ms = static_cast<std::uint16_t>(acc);
  }
  // The limit lives in stress_gate_limit() (it is documented as "压力<%u" in the
  // original help); comparing against a bare 80 here meant changing the function
  // would silently leave the gate behind.
  const bool fit = !state.sleeping && !state.injured && state.stress < stress_gate_limit();
  if (fit) state.stage_timer_ms += dt_ms;
  if (terminal_stage) return;
  // A final form has no evolution to gate, but its time in the form still counts:
  // neglect must be able to kill it like any other (owner, 2026-12-10).
  if (form_is_final(state)) return;
  const EvolutionGate& gate = kGates[state.stage > 5 ? 5 : state.stage];
  if (gate.seconds == 0) return;  // unknown gate: never auto-evolve
  const auto needed_ms = static_cast<std::uint32_t>(gate.seconds) * 1000u;
  if (state.stage_timer_ms < needed_ms) return;
  if (state.proficiency < gate.proficiency) return;
  if (gate.mistake_cap != kNoMistakeLimit && state.mistakes > gate.mistake_cap) return;
  if (state.training_actions < gate.trainings) return;
  // Mood gate: a pet that is not fond enough of its keeper does not change form. It
  // sits after the counters so the card can still show what is missing, and before the
  // win-ratio roll so a low Mood never burns the one roll this stage gets.
  if (state.stage >= kMoodGateFromStage && state.bond < kMoodEvolveMin) return;
  // The win-ratio requirement comes from the Digivice rule for the late forms; applied
  // to a Baby it blocks evolution forever, because a pet that has never fought has a
  // 0%% ratio and the chance comes out as 0. Gate it to the stages the guide covers.
  const bool win_gate = model != WinRatioModel::None && state.stage >= 4;
  if (win_gate) {
    if (state.battles_for_evolution < min_battles) return;
    const std::uint32_t chance = model == WinRatioModel::Dm20Window
                                     ? dm20_stage_v_chance_permille(recent_victories(state))
                                     : evolution_chance_permille(win_ratio_permille(state), model);
    if (chance == 0) return;  // win ratio too low: evolution is impossible
    if (chance < 1000) {
      // One roll per stage. A stage whose roll already failed must never evolve
      // on a later tick -- without this return the flag did nothing and the pet
      // evolved anyway a second later, which is how a "failed roll" test passed
      // its stage check by accident and hid the defect at bit 23.
      if (state.evolution_rolled) return;
      state.evolution_rolled = true;
      if (next_random(state) % 1000u >= chance) return;  // this stage's roll failed
    }
  }
  // Transition. All four gate counters are stage-local and start over, which
  // is both the canonical franchise rule ("Upon evolution, the following stats
  // will reset: ... Condition, Effort, Injury count, Sickness count, Weight,
  // Starvation count and your number of Battles for Evolution") and the only
  // reading that makes our own table consistent: the mistake caps run
  // 无 -> 12 -> 5 -> 8 -> 10, which no single lifetime counter can satisfy.
  // Win ratio is the one counter the franchise keeps, and we do not model it.
  // The form changes, not just the counter. Without a matching branch the gate
  // stays satisfied and the next tick tries again: the pet waits for a branch
  // whose conditions hold instead of evolving into an arbitrary form.
  const char* target = next_species_for(state, next_random(state));
  if (target == nullptr) {
    // Use the app's generic line only when no source edge exists at all. If known
    // branches exist but their requirements are unmet (or they are Jogress/blocked),
    // do not route around those requirements with a fallback species.
    if (has_recorded_evolution_to_stage(state.species,
                                       static_cast<std::uint8_t>(state.stage + 1))) return;
    const std::uint8_t next = static_cast<std::uint8_t>(state.stage + 1);
    if (g_fallback_names != nullptr && next < g_fallback_count) target = g_fallback_names[next];
    if (target == nullptr) return;
  }
  // The target's stage as this pet's family counts it, not a blind +1: a dual-stage form
  // (Whamon on Ver.2) advances into a form the catalog also lists one stage apart.
  state.stage = species_stage_for_egg(target, state.origin_egg_id);
  set_species(state, target);   // stores the canonical name and its stage
  state.stage_timer_ms = 0;
  state.training_actions = 0;
  state.proficiency = 0;
  state.mistakes = 0;
  // Mood is per form: it has to be earned again, but a well-kept pet carries part of it
  // over so the climb is not identical every time.
  state.bond = kMoodCarryAfterEvolution;
  state.bond_decay_ms = 0;
  state.bond_mistake_seen = 0;
  state.injuries = 0;           // injuries are counted per form
  state.hunger_empty_count = 0;
  state.condition_bonus = 0;
  state.overfeed = 0;          // per-form, like mistakes and trainings
  state.link_battles_form = 0;
  // "your number of Battles for Evolution" resets; wins and battles do not, so
  // the win ratio carries across evolutions exactly as the guide specifies.
  state.battles_for_evolution = 0;
  state.evolution_rolled = false;
  state.skill_charges = skill_charges_max(state.stage);
}

void tick_home(LocalState& state, std::uint32_t dt_ms,
               std::int32_t walk_min_milli, std::int32_t walk_max_milli) {
  if (state.screen != LocalScreen::Home) return;
  // Sleep begins when stamina is actually gone, not when it is merely low. The old
  // threshold of ten points was left over from the strength meter and laid the pet down
  // with a tenth of its stamina still in the tank, which reads as the pet collapsing
  // early. This is also the state the exhaustion alert reports, so the two agree.
  if (state.energy == 0 && !state.sleeping) {
    state.sleeping = true;
    state.manual_sleep = false;
  }
  // Sleep freezes movement, direction, walk animation, and RNG, but the Z timer
  // must keep advancing so the home renderer can animate the sleep letters.
  if (state.sleeping) {
    state.sleep_z_ms += dt_ms;
    state.pet_hop = 0;
    return;
  }
  ++state.home_ticks;
  state.home_frame = static_cast<std::uint8_t>((state.home_frame + 1) % 4);
  // Owner tuning: 20 px/s feels calmer than the previous 24 px/s. The older
  // capture suggested roughly 20-28 px/s; this stays within that range.
  constexpr std::int32_t kPetSpeedMilli = 20 * 1000;
  const std::int32_t walk_speed = state.injured ? kPetSpeedMilli / 2 : kPetSpeedMilli;
  if (walk_min_milli > walk_max_milli) {
    const std::int32_t swap = walk_min_milli;
    walk_min_milli = walk_max_milli;
    walk_max_milli = swap;
  }
  // An egg does not walk. The original shows it sitting still, and it cannot
  // blink either: everything that animates a pet is skipped until it hatches.
  if (state.stage == 0) {
    state.pet_hop = 0;
    state.pet_pause_ms = 0;
    return;
  }
  if (!state.sleeping) {
    // A 64 px sprite is drawn from x-8 through x+56. When two pets share Home,
    // lane limits leave an 8 px gap between their complete sprite bounds. Keep
    // clamping inside the awake path so sleep freezes both position and facing.
    if (state.pet_left_milli < walk_min_milli) {
      state.pet_left_milli = walk_min_milli;
      if (state.pet_dir < 0) state.pet_dir = 1;
    } else if (state.pet_left_milli > walk_max_milli) {
      state.pet_left_milli = walk_max_milli;
      if (state.pet_dir > 0) state.pet_dir = -1;
    }
    if (state.pet_pause_ms > 0) {
      // A rest can happen anywhere along the path, with slow breathing.
      // Saturating subtract: a plain -= underflowed once the remaining pause was shorter
      // than one tick, giving ~4.29e9 ms — the pet then stood still forever, which is the
      // "stuck at the wall" the owner kept reporting.
      state.pet_pause_ms = state.pet_pause_ms > dt_ms ? state.pet_pause_ms - dt_ms : 0;
      state.pet_anim_ms += dt_ms;
      state.pet_hop = static_cast<std::int8_t>((state.pet_anim_ms / 450u) % 2u);
    } else {
      // Independent roll each moving tick gives random stopping positions,
      // including the middle of the field. A long rest lasts 20-60 seconds;
      // the short edge pause below is only a turnaround, not a full rest.
      const std::uint32_t rnd = next_walk_random(state);
      if ((rnd % 700u) == 0u) {
        state.pet_pause_ms = 20000u + next_walk_random(state) % 40001u;
        if ((next_walk_random(state) & 1u) == 0u)
          state.pet_dir = static_cast<std::int8_t>(-state.pet_dir);
        state.pet_anim_ms = 0;
        state.pet_hop = 0;
      } else {
        state.pet_left_milli += state.pet_dir * walk_speed * static_cast<std::int32_t>(dt_ms) / 1000;
        state.pet_anim_ms += dt_ms;
        // [OUR IMPROVEMENT] One-pixel step bob while walking.
        state.pet_hop = state.injured
            ? static_cast<std::int8_t>((state.pet_anim_ms / 260u) % 3u == 0u)
            : static_cast<std::int8_t>((state.pet_anim_ms / 140u) % 2u);
        const bool hit_edge = state.pet_left_milli <= walk_min_milli ||
                              state.pet_left_milli >= walk_max_milli;
        if (hit_edge) {
          // Stop AT the wall, stand there a moment, then walk the other way. The position is
          // clamped before the turn so the sprite never overlaps the screen edge.
          state.pet_left_milli = state.pet_left_milli <= walk_min_milli
                                     ? walk_min_milli : walk_max_milli;
          state.pet_dir = static_cast<std::int8_t>(-state.pet_dir);
          state.pet_pause_ms = 700u + next_walk_random(state) % 900u;
          state.pet_anim_ms = 0;
          state.pet_hop = 0;
        }
      }
    }
  }
  // [OUR IMPROVEMENT] Blink every 2.2-4.8 s for ~130 ms.
  if (state.screen == LocalScreen::Home && !state.sleeping) {
    if (state.pet_blinking) {
      if (state.pet_blink_ms <= dt_ms) {
        state.pet_blinking = false;
        state.pet_blink_ms = 0;
        state.pet_blink_wait_ms = 2200u + (state.home_ticks * 53u) % 2600u;
      } else {
        state.pet_blink_ms -= dt_ms;
      }
    } else if (state.pet_blink_wait_ms > dt_ms) {
      state.pet_blink_wait_ms -= dt_ms;
    } else {
      state.pet_blinking = true;
      state.pet_blink_ms = 130;
    }
  }
  state.sleep_z_ms = 0;
}

void go_back(LocalState& state) {
  // Esc always steps one level UP, never straight home from a nested screen:
  //   game → its menu, bag/shop → food, link → battle menu, lists → library.
  if (state.screen == LocalScreen::TrainingGame) state.screen = LocalScreen::TrainingMenu;
  else if (state.screen == LocalScreen::BattleGame) state.screen = LocalScreen::BattleMenu;
  else if (state.screen == LocalScreen::Catalog) state.screen = LocalScreen::Library;
  else if (state.screen == LocalScreen::Registry) state.screen = LocalScreen::Library;
  else if (state.screen == LocalScreen::Bag || state.screen == LocalScreen::Shop) state.screen = LocalScreen::Care;
  else if (state.screen == LocalScreen::Link) state.screen = LocalScreen::BattleMenu;
  else state.screen = LocalScreen::Home;
  state.cursor = 0;
}

void move_digimon(LocalState& state, int delta, std::size_t count) {
  if (count == 0) return;
  const auto current = static_cast<long long>(state.digimon_index);
  const auto size = static_cast<long long>(count);
  state.digimon_index = static_cast<std::size_t>((current + delta + size) % size);
}

void move_arena(LocalState& state, int delta) {
  const auto count = arena_count();
  const auto current = static_cast<int>(state.arena_index);
  state.arena_index = static_cast<std::size_t>((current + delta + static_cast<int>(count)) % static_cast<int>(count));
}

void advance_local_battle(LocalState& state) {
  if (state.hp > 0) state.hp = state.hp > 7 ? state.hp - 7 : 0;
  // Energy is charged once when battle_action opens the fight, not per exchange.
  if (state.hp == 0) state.screen = LocalScreen::BattleMenu;
}

namespace {
void apply_food(LocalState& state, std::uint8_t fullness, std::uint8_t mood,
                std::uint8_t energy) {
  // Overfeed is one event per consumed item, and only when the meter was full
  // before eating. A lit hunger call means this is answering hunger, even if
  // an old save contains an inconsistent full meter.
  if (state.hunger_hearts >= 100 && !state.hunger_call && state.overfeed < 255)
    ++state.overfeed;
  const std::uint8_t hunger_before = state.hunger_hearts;
  state.hunger_hearts = static_cast<std::uint8_t>(
      state.hunger_hearts + fullness > 100 ? 100 : state.hunger_hearts + fullness);
  // Canon, quoted from the Pendulum Color FAQ: one death condition is "letting the
  // hunger meter empty 20 times WITHOUT refilling it completely". A partial meal
  // therefore does not clear the count — only a meter back at full does. Resetting on
  // any nonzero meal (the old rule) capped the counter at one and made the death
  // unreachable in play; the tests missed it because they assigned the field.
  if (state.hunger_hearts >= 100) state.hunger_empty_count = 0;
  if (hunger_before < 100 && state.hunger_hearts == 100) {
    state.hunger_timer_ms = 0;
    state.hunger_full_pause_ms = 60u * 60u * 1000u;
  }
  state.hunger_call = false;
  state.hunger_call_ms = 0;
  // Mood only grows when the meal answered a real need. Feeding a full meter is
  // overfeeding, and paying Mood for it made overfeeding the cheapest way to farm the
  // evolution gate (owner decision 2026-12-03).
  if (hunger_before < 100) {
    state.bond = state.bond + mood > 100 ? 100 : state.bond + mood;
  }
  const std::uint32_t energy_before = state.energy;
  state.energy = state.energy + energy > 100 ? 100 : state.energy + energy;
  if (energy_before < 100 && state.energy == 100) {
    state.energy_decay_ms = 0;
    state.energy_full_pause_ms = 60u * 60u * 1000u;
  }
  ++state.care_actions;
}
}  // namespace

void feed(LocalState& state) {
  if (state.sleeping) return;        // a sleeping pet cannot be fed
  if (state.stage == 0) return;      // an egg does not eat
  if (state.item_count == 0) return;
  state.item_count--;
  apply_food(state, 25, 5, 5);
}

void train(LocalState& state) {
  if (state.sleeping) return;        // a sleeping pet cannot be trained
  if (state.stage == 0) return;      // an egg does not train
  // Same rule as the training session start: the last points are still spendable, so
  // stamina reaches zero instead of stranding the pet at one or two.
  if (state.energy == 0) return;
  state.energy = state.energy > kTrainingEnergyCost
      ? static_cast<std::uint8_t>(state.energy - kTrainingEnergyCost) : 0;
  state.bond = state.bond > 98 ? 100 : state.bond + kMoodPerTrainingRun;  // per session
  // NOTE: an earlier placeholder evolved the pet right here via a bond
  // threshold. That bypassed the whole gate table and fired independently of
  // tick_evolution, so evolution could happen twice or at the wrong time. The
  // stage may only change through tick_evolution now.
  ++state.training_actions;  // sessions count whether successful or not
  if (state.lifetime_training_actions < 0xFFFF) ++state.lifetime_training_actions;
}

void move_cursor(LocalState& state, int delta, std::size_t count) {
  if (!count) return;
  const auto current = static_cast<int>(state.cursor);
  state.cursor = static_cast<std::size_t>((current + delta + static_cast<int>(count)) % static_cast<int>(count));
}

void page_status(LocalState& state, int delta) {
  // Three cards: status (identity, stats, care counters, record), training
  // (pools and effort) and evolution (gate and branches).
  const int page = static_cast<int>(state.status_page) % 3;
  state.status_page = static_cast<std::uint8_t>((page + delta + 3) % 3);
}

void page_training(LocalState& state, int delta) {
  const int page = static_cast<int>(state.training_page);
  state.training_page = static_cast<std::uint8_t>((page + delta + 4) % 4);
}

void page_battle(LocalState& state, int delta) {
  const int page = static_cast<int>(state.battle_page);
  state.battle_page = static_cast<std::uint8_t>((page + delta + 3) % 3);
}

namespace {

void put16(std::uint8_t* p, std::uint16_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
void put32(std::uint8_t* p, std::uint32_t v) {
  p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}
std::uint16_t get16(const std::uint8_t* p) {
  return static_cast<std::uint16_t>(p[0] | (p[1] << 8));
}
std::uint32_t get32(const std::uint8_t* p) {
  return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
         (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
}

void put_name(std::uint8_t* p, const char* name, std::size_t field) {
  for (std::size_t i = 0; i < field; ++i) p[i] = 0;
  if (!name) return;
  for (std::size_t i = 0; i + 1 < field && name[i]; ++i) p[i] = static_cast<std::uint8_t>(name[i]);
}

}  // namespace

std::size_t serialize_state(const LocalState& state, std::uint8_t* buffer,
                            std::size_t size) {
  if (!buffer || size < kSaveSize) return 0;
  // A hatched pet without a species would write an empty name, erasing the form for the
  // next boot — that is how a pet became nameless when its species left the catalogue.
  // Store the line's form for its stage instead, so the record always names something.
  const char* stored_name = state.species;
  if (stored_name == nullptr && state.stage > 0) stored_name = line_form_for_stage(state.stage);
  for (std::size_t i = 0; i < kSaveSize; ++i) buffer[i] = 0;

  put16(buffer + 0, kSaveVersion);
  put_name(buffer + 2, stored_name, 24);            // 2..25
  buffer[26] = static_cast<std::uint8_t>(state.stage & 0xFF);
  buffer[27] = state.hunger_hearts;
  buffer[28] = state.strength_hearts;
  std::uint8_t flags = 0;
  if (state.sleeping) flags |= 1u;
  if (state.injured) flags |= 2u;
  if (state.traited_egg_pending) flags |= 4u;
  if (state.hunger_call) flags |= 8u;
  if (state.strength_call) flags |= 16u;
  if (state.evolution_rolled) flags |= 32u;
  if (state.injury_condition_awarded) flags |= 64u;
  buffer[29] = flags;
  buffer[30] = state.slots_unlocked;

  put32(buffer + 31, state.stage_timer_ms);
  put32(buffer + 35, state.proficiency);
  put32(buffer + 39, state.mistakes);
  put32(buffer + 43, state.stress);
  put32(buffer + 47, state.energy);
  put32(buffer + 51, state.hp);
  put32(buffer + 55, state.bond);
  put32(buffer + 59, state.egg_timer_ms);
  put16(buffer + 63, state.training_actions);
  put16(buffer + 65, state.injuries);
  put16(buffer + 67, state.battles_for_evolution);
  put16(buffer + 69, state.trait_power);
  put16(buffer + 71, state.item_count);
  put16(buffer + 73, state.dp);
  // Bytes 75..76 stay zero, preserving compatibility with the legacy save layout.
  put16(buffer + 77, state.battles);
  put16(buffer + 79, state.wins);
  put16(buffer + 81, state.battle_history);
  buffer[83] = state.battle_history_count;
  put16(buffer + 84, state.link_battles);
  // Inventory and permanent potion bonuses live in the tail of the record.
  for (std::size_t i = 0; i < 5; ++i) buffer[86 + i] = state.items[i];
  buffer[183] = state.items[5];
  put16(buffer + 91, state.perm_attack);
  put16(buffer + 93, state.perm_defense);
  put32(buffer + 96, state.clock_seconds);
  put16(buffer + 100, state.sleep_disturbances);
  buffer[102] = state.bedtime_called ? 1u : 0u;
  put32(buffer + 103, state.bedtime_wait_ms);
  put32(buffer + 107, state.bedtime_day);
  buffer[111] = 0;
  buffer[112] = state.overfeed;
  put16(buffer + 113, state.link_battles_form);
  // Effort values survive evolution, so they have to survive a power cycle too.
  // They were missing from the save until now: the pool lived only in RAM.
  for (std::size_t i = 0; i < 6; ++i) buffer[115 + i] = state.stat_pool[i];
  for (std::size_t i = 0; i < 6; ++i) buffer[121 + i] = state.ev[i];
  // The clocks. Without these a reboot silently wiped how long the pet had been
  // starving or injured, so starvation death could never fire on a device that is
  // switched off at night — the counter restarted from zero every boot.
  put32(buffer + 127, state.starving_ms);
  put32(buffer + 131, state.injured_ms);
  put32(buffer + 135, state.hunger_timer_ms);
  put32(buffer + 139, state.strength_timer_ms);
  put32(buffer + 143, state.hunger_call_ms);
  put32(buffer + 147, state.strength_call_ms);
  put32(buffer + 151, state.rng_state);
  put16(buffer + 155, state.care_actions);
  put16(buffer + 157, state.dp_spent);
  put16(buffer + 159, state.traited_egg_bonus);
  buffer[161] = state.origin_egg_id;
  buffer[162] = 0;    // reserved
  put16(buffer + 163, state.clock_remainder_ms);
  put16(buffer + 165, state.stress_acc_ms);
  put16(buffer + 167, state.sleep_recovery_acc_ms);
  buffer[169] = state.manual_sleep ? 1u : 0u;
  buffer[170] = 0;    // reserved
  put32(buffer + 171, state.hatched_clock_seconds);
  buffer[175] = state.skill_charges;
  // v26: which egg carries the trait. Before that the bonus sat on the pet and every
  // egg advertised it.
  buffer[176] = state.traited_egg_id;
  // The trained stats were never serialized, so every reboot threw the training away.
  for (std::size_t i = 0; i < 6; ++i) buffer[177 + i] = state.battle_stat[i];
  put16(buffer + 184, state.link_wins);
  put16(buffer + 186, state.link_losses);
  buffer[188] = state.items[6];
  buffer[189] = state.condition_bonus;
  buffer[190] = state.items[7];
  buffer[191] = state.ev_reset_item_bought ? 1u : 0u;
  buffer[192] = state.ev_reset_item_used ? 1u : 0u;
  put32(buffer + 193, state.energy_decay_ms);
  put32(buffer + 197, state.hunger_full_pause_ms);
  put32(buffer + 201, state.energy_full_pause_ms);
  buffer[205] = state.hunger_empty_count;
  // v24: the Mood decay accumulator and the mistake mark that charges care mistakes
  // against Mood.
  put32(buffer + 206, state.bond_decay_ms);
  put32(buffer + 210, state.bond_mistake_seen);
  // v25: the lifetime training count, which evolution does not reset. Without it a pet
  // that trained before evolving looked like it had banked stats out of nowhere.
  put16(buffer + 214, state.lifetime_training_actions);
  return kSaveSize;
}

// The save grew a field at a time (clocks, clock remainder, stress carry, recovery carry,
// manual sleep, hatch stamp, skill charges, battle stats). Bumping the version used to
// reject every older file, which reset the pet for no reason the player could see.
// Older versions are now read: a field the file does not contain keeps its default.
// Version history and the byte where its extra data starts:
//   9  169  (transfer, stress carry, sleep recovery carry)
//  10  171  manual sleep
//  11  175  hatch stamp
//  12  177  skill charges
//  13  183  battle stats
//  14  184  Healing Medicine stock; former free stock receives starter grant
//  15  184  hunger meter unit changes from hearts to points
//  16  188  lifetime online battle wins/losses
//  17  189  HP Potion stock
//  18  190  current-form bonus Condition count
//  19  193  EV Reset stock and lifetime purchase/use flags
//  20  197  awake-Home energy decay remainder
//  21  197  selected Digitama lineage in a former reserved byte
//  22  205  hunger full-meter pause and full-energy idle grace
//  23  206  per-form hunger-empty death counter
static constexpr std::uint16_t kOldestReadableVersion = 9;

bool deserialize_state(LocalState& state, const std::uint8_t* buffer, std::size_t size) {
  if (!buffer) return false;
  const std::uint16_t version = get16(buffer);
  if (version < kOldestReadableVersion || version > kSaveVersion) return false;
  // Minimum size per version, so a truncated file is still refused.
  static const std::size_t kMinSize[18] = {169, 171, 175, 177, 183, 184, 184, 188, 189, 190,
                                           193, 197, 197, 205, 206, 214, 216, 216};
  const std::size_t need = kMinSize[version - kOldestReadableVersion];
  if (size < need) return false;

  char name[24];
  for (std::size_t i = 0; i < sizeof(name); ++i) name[i] = static_cast<char>(buffer[2 + i]);
  name[sizeof(name) - 1] = '\0';
  state.species = nullptr;

  state.stage = buffer[26];
  // Version 15 changes the unit from 0..4 hearts to 0..100 fullness points.
  state.hunger_hearts = version >= 15
      ? (buffer[27] > 100 ? 100 : buffer[27])
      : static_cast<std::uint8_t>((buffer[27] > 4 ? 4 : buffer[27]) * 25);
  state.strength_hearts = buffer[28];
  const std::uint8_t flags = buffer[29];
  state.sleeping = (flags & 1u) != 0;
  state.injured = (flags & 2u) != 0;
  state.injury_condition_awarded = (flags & 64u) != 0;
  state.traited_egg_pending = (flags & 4u) != 0;
  state.hunger_call = (flags & 8u) != 0;
  state.strength_call = (flags & 16u) != 0;
  state.evolution_rolled = (flags & 32u) != 0;
  state.slots_unlocked = buffer[30];

  state.stage_timer_ms = get32(buffer + 31);
  state.proficiency = get32(buffer + 35);
  state.mistakes = get32(buffer + 39);
  state.condition_bonus = version >= 18 && buffer[189] <= 4 ? buffer[189] : 0;
  state.stress = get32(buffer + 43);
  state.energy = get32(buffer + 47);
  state.hp = get32(buffer + 51);
  state.bond = get32(buffer + 55);
  state.egg_timer_ms = get32(buffer + 59);
  state.training_actions = get16(buffer + 63);
  state.injuries = get16(buffer + 65);
  state.battles_for_evolution = get16(buffer + 67);
  state.trait_power = get16(buffer + 69);
  state.item_count = get16(buffer + 71);
  state.dp = get16(buffer + 73);
  state.battles = get16(buffer + 77);
  state.wins = get16(buffer + 79);
  state.battle_history = get16(buffer + 81);
  state.battle_history_count = buffer[83];
  state.link_battles = get16(buffer + 84);
  state.link_wins = version >= 16 ? get16(buffer + 184) : 0;
  state.link_losses = version >= 16 ? get16(buffer + 186) : 0;
  for (std::size_t i = 0; i < 5; ++i) state.items[i] = buffer[86 + i];
  if (version >= 14) {
    state.items[5] = buffer[183];
  } else {
    // Earlier builds used slot 0 as an infinite ration. Give existing players
    // the new starting stock without discarding purchased Nutrition Meals.
    state.items[0] = 10;
    state.items[2] = state.items[2] > 94 ? 99 : state.items[2] + 5;
    state.items[5] = 5;
  }
  state.items[6] = version >= 17 ? buffer[188] : 0;
  state.items[7] = version >= 19 ? buffer[190] : 0;
  state.ev_reset_item_bought = version >= 19 && buffer[191] != 0;
  state.ev_reset_item_used = version >= 19 && buffer[192] != 0;
  state.energy_decay_ms = version >= 20 ? get32(buffer + 193) : 0;
  state.hunger_full_pause_ms = version >= 22 ? get32(buffer + 197) : 0;
  state.energy_full_pause_ms = version >= 22 ? get32(buffer + 201) : 0;
  state.hunger_empty_count = version >= 23 && size > 205 ? buffer[205] : 0;
  state.bond_decay_ms = version >= 24 && size > 209 ? get32(buffer + 206) : 0;
  state.bond_mistake_seen = version >= 24 && size > 213 ? get32(buffer + 210) : 0;
  state.lifetime_training_actions = version >= 25 && size > 215 ? get16(buffer + 214)
                                                                : state.training_actions;
  state.perm_attack = get16(buffer + 91);
  state.perm_defense = get16(buffer + 93);
  state.clock_seconds = get32(buffer + 96);
  state.sleep_disturbances = get16(buffer + 100);
  state.bedtime_called = buffer[102] != 0;
  state.bedtime_wait_ms = get32(buffer + 103);
  state.bedtime_day = get32(buffer + 107);
  state.overfeed = buffer[112];
  state.link_battles_form = get16(buffer + 113);
  for (std::size_t i = 0; i < 6; ++i) state.stat_pool[i] = buffer[115 + i];
  for (std::size_t i = 0; i < 6; ++i) state.ev[i] = buffer[121 + i];
  state.starving_ms = get32(buffer + 127);
  state.injured_ms = get32(buffer + 131);
  state.hunger_timer_ms = get32(buffer + 135);
  state.strength_timer_ms = get32(buffer + 139);
  state.hunger_call_ms = get32(buffer + 143);
  state.strength_call_ms = get32(buffer + 147);
  state.rng_state = get32(buffer + 151);
  state.care_actions = get16(buffer + 155);
  state.dp_spent = get16(buffer + 157);
  state.traited_egg_bonus = get16(buffer + 159);
  state.origin_egg_id = version >= 21 && buffer[161] < egg_count() ? buffer[161] : 0xFF;
  state.clock_remainder_ms = get16(buffer + 163);
  state.stress_acc_ms = get16(buffer + 165);
  state.sleep_recovery_acc_ms = get16(buffer + 167);
  state.manual_sleep = buffer[169] != 0;
  state.hatched_clock_seconds = get32(buffer + 171);
  // v26 moved the trait from the pet onto the egg. An older save only knows the bonus,
  // so the egg that produced the pet is the one that keeps it.
  state.traited_egg_id = version >= 26 && buffer[176] < egg_count()
      ? buffer[176] : state.origin_egg_id;
  state.traited_egg_pending = state.traited_egg_bonus != 0 &&
      state.traited_egg_id < egg_count();
  if (version >= 12) {
    state.skill_charges = buffer[175];
  }
  if (version >= 13) {
    for (std::size_t i = 0; i < 6; ++i) state.battle_stat[i] = buffer[177 + i];
  } else {
    // A file from before the stats existed: seed them for its form so the pet can
    // fight the moment it loads.
    seed_battle_stats(state);
  }

  // The species name must resolve again: pointers cannot be stored, so the saved
  // string is matched against the generated table. An unknown name leaves the pet
  // without a species rather than inventing one.
  //
  // set_species also writes the species' base stage, which would undo every
  // evolution on load: a pet that reached stage 4 still carries the name it had
  // when it was set, and restoring that name would reset it to stage 3. The saved
  // stage is the pet's actual state, so it is put back afterwards.
  const std::uint8_t saved_stage = state.stage;
  // set_species() seeds form-base battle stats when it resolves a null species.
  // For current saves those values already include permanent training gains, so
  // keep the serialized stats across species resolution instead of replacing them.
  std::uint8_t saved_battle_stats[6];
  for (std::size_t i = 0; i < 6; ++i) saved_battle_stats[i] = state.battle_stat[i];
  if (name[0]) set_species(state, name);
  // A save can name a form that has since left the catalogue. "Metal Greymon" was our
  // own hand-added entry; the published charts split it into a Virus form (Ver.1) and a
  // Vaccine form (Pendulum). Rename such a pet to the form its egg actually has instead
  // of leaving it nameless and drawn with the fallback art.
  if (state.species == nullptr && name[0]) {
    const char* migrated = legacy_species_name(state.origin_egg_id, name);
    if (migrated != nullptr) set_species(state, migrated);
  }
  // Nothing to work with at all: an empty or unknown name on a hatched pet. A build
  // that saved such a record (the name was dropped when a form left the catalogue) used
  // to leave the pet nameless — no sprite, no battle power, no way into a fight. Repair
  // it with the line form for its stage so the pet is playable again; the record says
  // which stage the pet had, so nothing is invented beyond the name.
  if (state.species == nullptr && saved_stage > 0) {
    const char* repaired = line_form_for_stage(saved_stage);
    if (repaired != nullptr) set_species(state, repaired);
  }
  // The species and the stage are two records of the same fact, and a save that went
  // through a rename or a repair can carry a stage that no longer matches the form. The
  // form's own stage is authoritative: a stage that is one step out would put the pet in
  // the wrong battle bracket and show stats that do not belong to its bar.
  if (state.species != nullptr) {
    const BattleForm* saved_form = battle_form_by_name(state.species);
    // The catalog stage is a summary; a dual-stage species (Whamon) has to be read the
    // way its own Digitama family counts it, or the pet stands one stage too high and
    // every row into the next stage disappears.
    if (saved_form != nullptr)
      state.stage = species_stage_for_egg(state.species, state.origin_egg_id);
    else state.stage = saved_stage;
  } else {
    state.stage = saved_stage;
  }
  if (state.origin_egg_id == 0xFF && saved_stage == 0 && name[0]) {
    for (std::size_t i = 0; i < egg_count(); ++i) {
      if (same_text(egg_name_at(i), name)) {
        state.origin_egg_id = static_cast<std::uint8_t>(i);
        break;
      }
    }
  }
  // A pet the corrected egg scope can no longer explain. Coronamon used to be reachable
  // from Nightmare Soldiers because the curated edges were unscoped, and such a save now
  // sits on a line its own egg cannot produce: without this it could never evolve again.
  // Only an egg that cannot reach the form at all is replaced, so a pet that really did
  // come from a shared Baby I keeps the Digitama the player picked.
  if (state.species != nullptr && state.origin_egg_id < egg_count() &&
      !egg_line_reaches(state.origin_egg_id, state.species)) {
    const std::uint8_t derived = egg_id_for_species(state.species);
    if (derived < egg_count()) {
      // A trait filed against the old egg follows the lineage it was earned on.
      if (!state.traited_egg_pending && state.traited_egg_id == state.origin_egg_id)
        state.traited_egg_id = derived;
      state.origin_egg_id = derived;
    }
  }
  // Keep the resolved form's base before restoring any persisted values.
  std::uint8_t form_base[6];
  for (std::size_t i = 0; i < 6; ++i) form_base[i] = state.battle_stat[i];
  for (std::size_t i = 0; i < 6; ++i) {
    const unsigned persisted = version >= 13 ? saved_battle_stats[i] : form_base[i];
    // Pre-v13 records kept EV pools but had no battle_stat field. Some of those
    // records were subsequently rewritten as current saves with freshly seeded
    // base stats, so the format version alone cannot identify every affected pet.
    // Recover a conservative guaranteed minimum from the pool: a Good run awards
    // 3 EV and at least +1 stat; a Perfect run awards 5 EV and +3. Thus pool/3
    // cannot overstate growth supported by the current settlement rules. max()
    // makes this safe and idempotent for saves that already contain the gains.
    const unsigned recovered_minimum = static_cast<unsigned>(form_base[i]) +
                                       state.stat_pool[i] / 3u;
    const unsigned restored = persisted > recovered_minimum ? persisted : recovered_minimum;
    // A stat well above what its own pool could ever have paid for is not a training
    // result: it means the pool was zeroed at some point while the earned stats stayed.
    // Said once per stat per load through the same sink the training log uses, so a save
    // that arrives in this state explains itself instead of looking like a bug later.
    if (persisted > static_cast<unsigned>(form_base[i]) + static_cast<unsigned>(state.stat_pool[i]) + 5u &&
        g_model_stat_note != nullptr) {
      g_model_stat_note(i, persisted, form_base[i], state.stat_pool[i]);
    }
    state.battle_stat[i] = static_cast<std::uint8_t>(restored > 255u ? 255u : restored);
  }
  state.screen = LocalScreen::Home;
  return true;
}

std::size_t egg_count() {
  return 15;
}

const char* egg_name_at(std::size_t index) {
  // Stable unlock order: base versions, numbered versions, then themed eggs.
  static const char* const kEggs[] = {
      "Ver.1 Digitama", "Ver.2 Digitama", "Ver.3 Digitama", "Ver.4 Digitama",
      "Ver.5 Digitama", "Nature Spirits Digitama", "Deep Savers Digitama",
      "Nightmare Soldiers Digitama", "Metal Empire Digitama", "Wind Guardians Digitama",
      "Virus Busters Digitama", "Celestial Walker Digitama", "Astral Sentinel Digitama",
      "Saiyu Warriors Digitama", "Toho Braves Digitama"};
  return index < sizeof(kEggs) / sizeof(kEggs[0]) ? kEggs[index] : nullptr;
}

bool evolution_egg_is_other_device(std::uint16_t eggs) {
  return (eggs & 0x8000u) != 0 && (eggs & 0x7FFFu) == 0;
}

bool evolution_egg_allows(std::uint16_t eggs, std::uint8_t origin_egg_id) {
  // An unknown lineage (0xFF, old saves and console-built pets) stays permissive
  // instead of locking the player out of every branch.
  if (eggs == 0 || origin_egg_id >= egg_count()) return true;
  // One bit per Digitama id, so a route published on Nightmare Soldiers only cannot be
  // taken by a Virus Busters pet even though both are Pendulum eggs.
  return (eggs & (1u << origin_egg_id)) != 0;
}

const char* evolution_egg_label(std::uint16_t eggs) {
  if (eggs == 0) return "any Digitama";
  if ((eggs & 0x7FFFu) == 0 && (eggs & 0x8000u) != 0) return "Vital Bracelet card";
  if (eggs == 0x001Fu) return "Ver.1-5 Digitama";
  if (eggs == 0x7FE0u) return "Pendulum Digitama";
  // A single version names itself; a handful are summarised, because the line on the
  // card is 40 columns and the alternative is printing five egg names in a row.
  int bits = 0;
  int only = -1;
  for (int i = 0; i < 15; ++i) {
    if ((eggs & (1u << i)) == 0) continue;
    ++bits;
    only = i;
  }
  if (bits == 1) {
    const char* name = egg_name_at(static_cast<std::size_t>(only));
    return name != nullptr ? name : "this Digitama";
  }
  return "several Digitama";
}

const char* egg_hatch_target(const char* egg_name) {
  if (egg_name == nullptr) return nullptr;
  const char* best = nullptr;
  std::uint8_t best_stage = 0xFF;
  for (std::size_t i = 0; i < evolution_rule_count(); ++i) {
    const EvolutionRule& rule = kEvolutionRules[i];
    const char* a = rule.from;
    const char* b = egg_name;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a != *b) continue;
    // The lowest stage this egg leads to is what hatches out of it. Usually that
    // is a Baby I; "Virus Busters Digitama" names Nyaromon, which our data records
    // as Baby II, so the rule is "lowest available" rather than "must be stage 1".
    const std::uint8_t stage = species_stage_of(rule.to);
    if (stage != 0 && stage < best_stage) {
      best_stage = stage;
      best = rule.to;
    }
  }
  return best;
}

bool choose_egg(LocalState& state, const char* egg_name) {
  if (egg_name == nullptr) return false;
  if (species_stage_of(egg_name) != 0) return false;   // must be a Digitama
  if (!set_species(state, egg_name)) return false;
  state.stage = 0;
  state.egg_timer_ms = 0;
  state.hunger_empty_count = 0;
  state.origin_egg_id = 0xFF;
  for (std::size_t i = 0; i < egg_count(); ++i) {
    if (same_text(egg_name_at(i), egg_name)) {
      state.origin_egg_id = static_cast<std::uint8_t>(i);
      state.cursor = i;
      break;
    }
  }
  // The trait belongs to one egg and is spent by it. Choosing any other egg leaves the
  // pet at its normal power, and the pending trait stays where it is until its own egg
  // is picked.
  const bool carries_trait = state.traited_egg_pending &&
      state.traited_egg_id < egg_count() && state.origin_egg_id == state.traited_egg_id;
  state.trait_power = carries_trait ? state.traited_egg_bonus : 0;
  if (carries_trait) {
    state.traited_egg_pending = false;
    state.traited_egg_id = 0xFF;
    state.traited_egg_bonus = 0;
  }
  return true;
}

bool tick_hatch(LocalState& state, std::uint32_t dt_ms, const char* hatch_species,
                const HatchConfig& config) {
  if (state.stage != 0) return false;
  state.egg_timer_ms += dt_ms;
  if (state.egg_timer_ms < config.hatch_ms) return false;
  if (!hatch_species) return false;
  if (!set_species(state, hatch_species)) return false;
  hatch_egg(state, state.stage);
  state.egg_timer_ms = 0;
  // Stamp the moment so the record screen can show a real age.
  state.hatched_clock_seconds = state.clock_seconds;
  state.skill_charges = skill_charges_max(state.stage);
  return true;
}

bool shop_buy(LocalState& state, std::size_t index, std::uint8_t quantity) {
  if (index >= item_count() || quantity == 0) return false;
  constexpr std::size_t kEvResetItem = 7;
  if (index == kEvResetItem &&
      (quantity != 1 || state.ev_reset_item_bought || state.ev_reset_item_used)) return false;
  const ItemDef& item = kItems[index];
  if (state.dp < static_cast<std::uint32_t>(item.price) * quantity) return false;
  if (state.items[index] + quantity > item.stack) return false;
  state.dp = static_cast<std::uint16_t>(state.dp - item.price * quantity);
  state.dp_spent = state.dp_spent + item.price * quantity > 65535u
                       ? 65535u : state.dp_spent + item.price * quantity;
  state.items[index] = static_cast<std::uint8_t>(state.items[index] + quantity);
  if (index == kEvResetItem) state.ev_reset_item_bought = true;
  return true;
}

bool use_item(LocalState& state, std::size_t index) {
  if (state.sleeping) return false;  // food and care items are locked during sleep
  if (state.stage == 0) return false;   // medicine and meals are for a hatched pet
  if (index >= item_count() || state.items[index] == 0) return false;
  constexpr std::size_t kEvResetItem = 7;
  if (index == kEvResetItem) {
    if (!state.ev_reset_item_bought || state.ev_reset_item_used) return false;
    // Reset the six training EV meters shown on the status/training screens and
    // their per-run mirrors, but keep the battle stats already earned from them.
    for (std::size_t i = 0; i < 6; ++i) state.stat_pool[i] = 0;
    for (std::size_t i = 0; i < 6; ++i) state.ev[i] = 0;
    state.last_ev_gain = 0;
    state.ev_reset_item_used = true;
    --state.items[index];
    return true;
  }
  const ItemDef& item = kItems[index];
  if (item.hp_restore != 0) {
    if (state.hp >= 100) return false;
    const BattleForm* form = state.species ? battle_form_by_name(state.species) : nullptr;
    const std::uint16_t max_hp = form ? battle_max_hp(*form, state.battle_stat[0]) : 100;
    const std::uint16_t current_hp = battle_hp_from_percent(state.hp, max_hp);
    const std::uint16_t healed_hp = current_hp + item.hp_restore > max_hp
                                        ? max_hp
                                        : current_hp + item.hp_restore;
    state.hp = battle_hp_to_percent(healed_hp, max_hp);
    ++state.care_actions;
  } else if (item.potion == 2) {
    if (state.energy < 5 || (!state.injured && state.hp >= 100)) return false;
    state.injured = false;
    state.injured_ms = 0;
    state.injury_condition_awarded = false;
    state.hp = state.hp > 90 ? 100 : state.hp + 10;
    state.energy -= 5;
    ++state.care_actions;
  } else if (item.potion == 1) {
    // The original text says a permanent +5. On this model's scale that is far too
    // strong: power is the dominant damage term, so one 25 DP bottle would buy more
    // than hundreds of EV of training. Owner decision: permanent instead of temporary,
    // but +1 per bottle and capped, so a stock of potions cannot erase the fights.
    constexpr std::uint16_t kPot = 1;
    constexpr std::uint16_t kPotCap = 40;
    // Refuse at the cap instead of silently burning the bottle: the bonus is clamped,
    // so a potion above the cap would cost 25 DP and change nothing.
    const std::uint16_t& current = item.name[0] == 'A' ? state.perm_attack : state.perm_defense;
    if (current >= kPotCap) return false;
    if (item.name[0] == 'A') {
      state.perm_attack = static_cast<std::uint16_t>(
          state.perm_attack + kPot > kPotCap ? kPotCap : state.perm_attack + kPot);
    } else {
      state.perm_defense = static_cast<std::uint16_t>(
          state.perm_defense + kPot > kPotCap ? kPotCap : state.perm_defense + kPot);
    }
  } else {
    apply_food(state, item.fullness, item.mood, item.stamina);
  }
  --state.items[index];
  return true;
}

void tick_sleep(LocalState& state, std::uint32_t dt_ms, std::uint32_t grace_ms) {
  // Keep the monotonic clock for age and other timers; sleep itself has no schedule.
  (void)grace_ms;  // retained for compatibility with existing callers
  const std::uint32_t elapsed_ms = static_cast<std::uint32_t>(state.clock_remainder_ms) + dt_ms;
  state.clock_seconds += elapsed_ms / 1000u;
  state.clock_remainder_ms = static_cast<std::uint16_t>(elapsed_ms % 1000u);

  const auto wake_fully_recovered = [&state]() {
    state.sleeping = false;
    state.manual_sleep = false;
    state.skill_charges = skill_charges_max(state.stage);
    state.bedtime_called = false;  // legacy save fields; no longer used
    state.bedtime_wait_ms = 0;
    if (state.hunger_hearts == 0 && !state.hunger_call) {
      state.hunger_call = true;
      state.hunger_call_ms = 0;
    }
  };

  // Sleeping restores energy and HP by one point per minute.
  if (state.sleeping) {
    if (state.energy < 100 || state.hp < 100) {
      std::uint32_t recovery_acc = static_cast<std::uint32_t>(state.sleep_recovery_acc_ms) + dt_ms;
      while (recovery_acc >= 60000u) {
        recovery_acc -= 60000u;
        if (state.energy < 100) {
          ++state.energy;
          if (state.energy == 100) {
            state.energy_decay_ms = 0;
            state.energy_full_pause_ms = 60u * 60u * 1000u;
          }
        }
        if (state.hp < 100) ++state.hp;
      }
      state.sleep_recovery_acc_ms = static_cast<std::uint16_t>(recovery_acc);
    } else {
      state.sleep_recovery_acc_ms = 0;
    }
    // Rest ends naturally once both recovery meters are full.
    if (state.energy >= 100 && state.hp >= 100) wake_fully_recovered();
  }

  // Clear old scheduled-call state from saves created by earlier firmware.
  state.bedtime_called = false;
  state.bedtime_wait_ms = 0;
}

bool disturb_sleep(LocalState& state) {
  if (!state.sleeping) return false;
  state.sleeping = false;
  if (state.hunger_hearts == 0 && !state.hunger_call) {
    state.hunger_call = true;
    state.hunger_call_ms = 0;
  }
  state.manual_sleep = false;
  if ((state.energy < 100 || state.hp < 100) && state.sleep_disturbances < 0xFFFF)
    ++state.sleep_disturbances;
  state.bedtime_called = false;
  state.bedtime_wait_ms = 0;
  return true;
}

bool needs_calling(const LocalState& state) {
  return state.hunger_call;   // strength's call is gone: stamina is energy now
}

std::uint8_t fullness_to_hearts(std::uint8_t fullness) {
  if (fullness == 0) return 0;
  const unsigned whole_hearts = static_cast<unsigned>(fullness) * 4u / 100u;
  return static_cast<std::uint8_t>(whole_hearts == 0 ? 1 : (whole_hearts > 4 ? 4 : whole_hearts));
}

namespace {
// The DMC card prints a heart interval for a stage as it plays on the device. Baby I
// lasts ten minutes there; our 1 -> 2 gate keeps it for thirty, so the printed
// three-minute heart emptied the whole four-heart meter every twelve minutes and the
// baby asked for food almost nonstop — the owner hit exactly that. The published rate
// is therefore stretched for Baby I only: a heart every six minutes, a full meter in
// twenty-four, so one feeding carries the stage while the meter still visibly moves.
// Every other stage keeps its published interval unchanged.
constexpr std::uint32_t kBabyOneHungerScale = 2;
constexpr std::uint8_t kBabyOneStage = 1;

std::uint32_t hunger_interval_for_stage(std::uint8_t stage) {
  for (std::size_t i = 0; i < stage_hunger_loss_rule_count(); ++i) {
    if (kStageHungerLossRules[i].stage == stage) {
      std::uint32_t minutes = static_cast<std::uint32_t>(kStageHungerLossRules[i].minutes);
      if (stage == kBabyOneStage) minutes *= kBabyOneHungerScale;
      return minutes * 60000u;
    }
  }
  return 0;  // eggs/unknown stages have no measured hunger interval
}
}  // namespace

void tick_needs(LocalState& state, std::uint32_t dt_ms, const NeedsConfig& config) {
  // Hunger, strength, their call grace periods, and passive energy all pause during rest.
  if (state.sleeping) return;
  // --- hunger -------------------------------------------------------------
  // A call raised in the middle of a long tick must not be aged by the whole
  // tick: only the time after the meter emptied counts toward the grace period.
  bool hunger_just_raised = false;
  const std::uint32_t hunger_interval_ms = config.hunger_interval_ms
      ? config.hunger_interval_ms : hunger_interval_for_stage(state.stage);
  std::uint32_t hunger_dt_ms = dt_ms;
  if (state.hunger_full_pause_ms) {
    if (hunger_dt_ms < state.hunger_full_pause_ms) {
      state.hunger_full_pause_ms -= hunger_dt_ms;
      hunger_dt_ms = 0;
    } else {
      hunger_dt_ms -= state.hunger_full_pause_ms;
      state.hunger_full_pause_ms = 0;
    }
  }
  state.hunger_timer_ms += hunger_dt_ms;
  // The meter is drained one point at a time, not one heart at a time. The rate is
  // identical (a heart still takes hunger_interval_ms), but the home indicator now
  // moves continuously instead of jumping by 25 units.
  const unsigned hunger_points = config.hearts
      ? (100u + config.hearts - 1u) / config.hearts : 25u;
  const std::uint32_t hunger_step_ms = hunger_points && hunger_interval_ms
      ? (hunger_interval_ms / hunger_points ? hunger_interval_ms / hunger_points : 1u)
      : hunger_interval_ms;
  while (hunger_step_ms && state.hunger_timer_ms >= hunger_step_ms) {
    state.hunger_timer_ms -= hunger_step_ms;
    if (state.hunger_hearts > 0) {
      state.hunger_hearts = static_cast<std::uint8_t>(state.hunger_hearts - 1);
      if (state.hunger_hearts == 0 && state.hunger_empty_count < 255)
        ++state.hunger_empty_count;
      if (state.hunger_hearts == 0 && !state.hunger_call && !state.sleeping) {
        // Hearts just emptied: the call light comes on and the grace period runs.
        state.hunger_call = true;
        state.hunger_call_ms = 0;
        hunger_just_raised = true;
      }
    }
  }
  // Mood is a gate on evolution, so it has to be maintained rather than paid once:
  // one point per awake hour, and two more for every new care mistake. The mistake
  // charge compares against a stored mark instead of hooking every place that writes
  // `mistakes`, and the mark follows a form reset because the count starts over.
  if (state.bond_mistake_seen > state.mistakes) state.bond_mistake_seen = 0;
  if (state.mistakes > state.bond_mistake_seen) {
    const std::uint32_t fresh = state.mistakes - state.bond_mistake_seen;
    state.bond_mistake_seen = state.mistakes;
    const std::uint32_t penalty = fresh * kMoodMistakePenalty;
    state.bond = state.bond > penalty ? state.bond - penalty : 0;
  }
  state.bond_decay_ms += dt_ms;
  while (state.bond_decay_ms >= kMoodDecayPeriodMs && state.bond > 0) {
    state.bond_decay_ms -= kMoodDecayPeriodMs;
    state.bond -= kMoodDecayPerPeriod;
  }
  if (state.bond == 0) state.bond_decay_ms = 0;

  // Passive energy is real elapsed awake time, not Home-animation time: keep it
  // ticking on status, setup, training and battle screens as well.
  if (state.stage > 0) {
    std::uint32_t energy_dt_ms = dt_ms;
    if (state.energy_full_pause_ms) {
      if (energy_dt_ms < state.energy_full_pause_ms) {
        state.energy_full_pause_ms -= energy_dt_ms;
        energy_dt_ms = 0;
      } else {
        energy_dt_ms -= state.energy_full_pause_ms;
        state.energy_full_pause_ms = 0;
      }
    }
    state.energy_decay_ms += energy_dt_ms;
    while (state.energy_decay_ms >= 60000u) {
      state.energy_decay_ms -= 60000u;
      if (state.energy > 0) --state.energy;
    }
    // Stamina spent to nothing is not a mistake: the pet lies down by itself. The
    // firmware flashes the blue light on this transition; sleep then restores one
    // point a minute, and the pet wakes when energy and HP are both full.
    // A fight or a training run that is still in progress is allowed to finish: going
    // to sleep mid-session froze the pet under the player's hands. The sleep lands as
    // soon as the session ends, and the firmware walks back to the home screen then.
    // The screen, not just the flag: the result of a finished run is still part of the
    // session, and the player has to be able to read it.
    const bool session_running = state.screen == LocalScreen::BattleGame ||
        state.screen == LocalScreen::TrainingGame;
    if (state.energy == 0 && !state.sleeping && !session_running) {
      state.sleeping = true;
      state.manual_sleep = false;
      state.sleep_z_ms = 0;
      state.pet_hop = 0;
      state.energy_decay_ms = 0;
    }
  }
  if (state.hunger_call) {
    if (hunger_just_raised) {
      state.hunger_call_ms = state.hunger_timer_ms;  // surplus after the emptiness
      state.hunger_timer_ms = 0;
    } else {
      state.hunger_call_ms += dt_ms;
    }
    if (state.hunger_call_ms >= config.call_grace_ms) {
      // Unanswered: one care mistake, and the light goes out. The pet calls again
      // when the hunger timer next ends, exactly as the source describes.
      ++state.mistakes;
      state.hunger_call = false;
      state.hunger_call_ms = 0;
      state.hunger_timer_ms = 0;
    }
  }

  // Strength is no longer a meter of its own: stamina is energy (owner decision
  // 2026-12-08). Training costs three points of energy, a battle five, and running
  // out puts the pet to sleep below instead of booking a care mistake.
}

void care_action(LocalState& state) {
  if (state.sleeping) return;
  if (state.stage == 0) return;
  // Care exposes the three shop foods and the owner-priced medicine.
  static constexpr std::size_t kCareItems[] = {0, 1, 2, 5};
  if (state.care_item < 4) use_item(state, kCareItems[state.care_item]);
}

void select_current(LocalState& state) {
  if (state.sleeping && (state.screen == LocalScreen::Care ||
                         state.screen == LocalScreen::TrainingMenu ||
                         (state.screen == LocalScreen::BattleMenu && state.cursor == 0))) return;
  if (state.screen == LocalScreen::Care) {
    care_action(state);
  }
  else if (state.screen == LocalScreen::TrainingMenu) {
    state.training_mode = static_cast<TrainingMode>(state.cursor % 6);
    training_begin(state);
  }
  else if (state.screen == LocalScreen::BattleMenu) {
    if (state.cursor == 0) {
      if (state.injured) return;
      state.screen = LocalScreen::BattleGame;
      // The attempt counter lives in battle_action now: counting here meant every
      // fight started another way (the console, a link battle) was invisible to the
      // win-ratio gates.
      battle_action(state);      // open the session immediately
    }
  } else if (state.screen == LocalScreen::Shop) shop_buy(state, state.bag_item);
  else if (state.screen == LocalScreen::Bag) use_item(state, state.bag_item);
}

void move_care_item(LocalState& state, int delta) { move_cursor(state, delta, 4); state.care_item = state.cursor; }
void move_bag_item_count(LocalState& state, int delta, std::size_t count) {
  if (count == 0) return;
  const int next = (static_cast<int>(state.bag_item) + delta + static_cast<int>(count)) %
                   static_cast<int>(count);
  state.bag_item = static_cast<std::size_t>(next);
}

void move_bag_item(LocalState& state, int delta) { move_cursor(state, delta, 3); state.bag_item = state.cursor; }
void move_registry(LocalState& state, int delta, std::size_t count) { move_digimon(state, delta, count); state.registry_cursor = state.digimon_index; }

// The staged multi-species roster is kept as a browsable reference. It is not
// the original DigiADV roster, so it lives behind Registry instead of replacing
// the recovered seven-form line.
void open_catalog(LocalState& state) {
  state.screen = LocalScreen::Catalog;
  state.catalog_cursor = 0;
}

void move_catalog(LocalState& state, int delta) {
  const auto total = species_count();
  if (total == 0) return;
  const auto size = static_cast<long long>(total);
  const auto next = static_cast<long long>(state.catalog_cursor) + delta;
  state.catalog_cursor = static_cast<std::size_t>((next % size + size) % size);
}

void page_catalog(LocalState& state, int delta) {
  move_catalog(state, delta * 6);
}

// ---------------------------------------------------------------------------
// Training games. Confirmed from the app image: the six game identities, their
// controls, required trial counts (4/3/3/1/3/1), the per-trial event times, the
// key-timing bands, the Strength gauge, Shooting's 6 targets / 10 shots / 20 s,
// Resist lane comparison, Agility height+chain formula, and the grade/EV tables.
// The motion physics and pixel geometry below are a reconstruction of the
// behaviour; they are not claimed to be byte-identical to the original.
// ---------------------------------------------------------------------------

namespace {

constexpr std::uint8_t kTrainingFieldTop = 20;
constexpr std::uint8_t kTrainingFieldBottom = 106;

std::uint8_t training_roll(LocalState& state) {
  // Bounded 0..4 roll, matching the original's fallback range for modes 2 and 4.
  state.home_ticks = state.home_ticks * 1664525u + 1013904223u;
  return static_cast<std::uint8_t>((state.home_ticks >> 16) % 5u);
}

void training_next_trial(LocalState& state);

void reset_training_play(TrainingPlay& play) {
  std::memset(&play, 0, sizeof(play));
  play.object_x = 240;
  play.catcher_lane = 1;
  play.projectile_lane = 1;
  play.projectile_x = 240;
  play.player_y = 10.0f;
  play.player_vy = 255.0f;
  play.player_x = 120.0f;
  play.max_height_cm = 10.0f;
  play.agility_best_landing_y = 10.0f;
  play.agility_x = 120;
  play.last_platform_x = 120.0f;
  play.last_platform_y = 10.0f;
  play.last_platform_width = 48.0f;
  play.agility_rng = 0x6d2b79f5u;
}

void training_score(LocalState& state, std::uint8_t points) {
  state.play.resolved = true;
  if (!training_record_trial(state.training_session, points)) return;
  state.training_feedback_ms = 1;
  // Strength's cursor is a per-strike indicator, not a persistent score. Reset it
  // before the next trial so the marker visibly returns to the left edge.
  if (state.training_mode == TrainingMode::Strength) state.training_hold = 0;
  state.training_round = state.training_session.completed_trials;
  state.training_score = static_cast<std::uint8_t>(
      state.training_session.accumulated_points / 100u);
  state.training_combo = points ? static_cast<std::uint8_t>(state.training_combo + 1) : 0;
  if (state.training_session.finished) {
    // Stamina keeps its final obstacle alive through the pass animation before
    // switching to the result screen; other modes have no travelling obstacle.
    // A successful final Strength strike gets its crack/split animation before
    // transitioning to the result screen. Misses still resolve immediately.
    state.training_finished = state.training_mode != TrainingMode::Stamina &&
        state.training_mode != TrainingMode::Defense &&
        !(state.training_mode == TrainingMode::Strength && points > 0);
    const auto reward = training_base_ev(state.training_session.grade);
    // Measured at the cap: with the pool already at 100 the EV award becomes 0
    // and the stat does not move (RAM record: ev=0, pool 100 -> 100,
    // stat 345 -> 345, gain 0). So the award is limited by the remaining
    // headroom.
    {
      const auto mode = static_cast<std::size_t>(state.training_mode) % 6u;
      static const std::uint8_t kPrimary[6] = {0, 1, 2, 3, 4, 5};
      const auto headroom = 100u - state.stat_pool[kPrimary[mode]];
      const auto award = static_cast<unsigned>(reward);
      state.last_ev_gain = static_cast<std::uint8_t>(award < headroom ? award : headroom);
    }
    // Measured on the device over JTAG (2026-11-17), verified against the RAM
    // settlement record (ev / pool_before / pool_after / stat_before /
    // stat_after / gain):
    //   * the mode's pool grows by exactly the EV award (5 top, 3 good, 0 miss);
    //   * Good stat gain is round(average / 50); Perfect is +3, evaluated only
    //     when EV > 0. The Perfect bonus is the current game-design rule.
    const auto grade = state.training_session.grade;
    state.last_stat_gain = 0;
    const auto trials = training_required_trials(
        static_cast<std::uint8_t>(state.training_session.mode));
    const auto average = trials
        ? state.training_session.accumulated_points / trials : 0u;
    if (grade >= 2 && state.last_ev_gain) {  // EV award decides whether growth happens at all
      const auto gain = grade >= 3 ? 3u : (average + 25u) / 50u;
      static const std::uint8_t kModeStats[6][2] = {
          {0, 0},  // Stamina: Life only; the mode no longer trains Speed
          {1, 1},  // Strength: Melee ATK
          {2, 2},  // Defense: Melee DEF
          {3, 3},  // Shooting: Ranged ATK
          {4, 4},  // Resist: Ranged DEF
          {5, 5},  // Agility: Speed
      };
      const auto mode = static_cast<std::size_t>(state.training_mode) % 6u;
      std::uint8_t total = 0;
      for (int k = 0; k < 2; ++k) {
        const auto idx = kModeStats[mode][k];
        if (k == 1 && kModeStats[mode][0] == kModeStats[mode][1]) break;
        const auto sum = static_cast<unsigned>(state.battle_stat[idx]) + gain;
        state.battle_stat[idx] = static_cast<std::uint8_t>(sum > 255u ? 255u : sum);
        total = static_cast<std::uint8_t>(total + gain);
      }
      state.last_stat_gain = total;
      const auto pool_before = state.stat_pool[kModeStats[mode][0]];
      // A pool at its cap has nothing left to train, so the session gives no Mood
      // either: otherwise a maxed pet could farm the gate with empty repetitions.
      const bool fed_a_pool = pool_before < 100u && state.last_ev_gain > 0;
      if (fed_a_pool) {
        const unsigned mood = state.bond + kMoodPerTrainingRun;
        state.bond = mood > 100u ? 100u : mood;
      }
      const auto pool = static_cast<unsigned>(state.stat_pool[kModeStats[mode][0]])
                        + state.last_ev_gain;
      state.stat_pool[kModeStats[mode][0]] =
          static_cast<std::uint8_t>(pool > 100u ? 100u : pool);
      state.ev[mode] = state.stat_pool[kModeStats[mode][0]];
      // The pools are only ever raised here, so recording each award makes a later
      // "it reset to zero" report answerable from the log alone. The firmware
      // installs the sink and owns the formatting; the model has no console.
      if (g_model_log_training != nullptr) {
        g_model_log_training(static_cast<std::uint8_t>(mode), state.last_ev_gain,
                             state.stat_pool[kModeStats[mode][0]],
                             state.battle_stat[kModeStats[mode][0]]);
      }
    }
    // Proficiency grows by roughly 2-3 per completed training (device series:
    // 2 runs -> 85 -> 90 ... measured +5 for two runs and +3 for one). +3 is
    // used for an EV-paying run, +1 otherwise; both numbers stay approximate.
    state.proficiency += state.last_ev_gain ? 3 : 1;
    // The session counter the gates and 45 evolution edges read. It used to be
    // incremented only inside train(), which nothing in the firmware calls — so
    // playing the training mini-games never satisfied a single "N trainings"
    // requirement, and the pet could not leave stage 2 at all.
    if (state.training_actions < 0xFFFF) ++state.training_actions;
    if (state.lifetime_training_actions < 0xFFFF) ++state.lifetime_training_actions;
    // Stress rises with every training: the device series showed 0 -> 4 over
    // two runs and 6 after a third, i.e. +2 per attempt. Decay is applied in
    // tick_evolution while the pet sleeps (the original's rate is unmeasured).
    state.stress = state.stress + 2 > 255u ? 255u : state.stress + 2;
    state.training_settled = true;
  } else if (state.training_mode == TrainingMode::Defense) {
    // Keep the resolved shot and its feedback visible for one second. Starting
    // the next trial here used to make the projectile/ready state change before
    // the player could see what their block did.
  } else if (state.training_mode != TrainingMode::Stamina) {
    training_next_trial(state);
  }
}

std::uint32_t agility_random(TrainingPlay& play, std::uint32_t bound) {
  // The original calls the firmware's bounded RNG. Keep the same inclusive
  // candidate ranges while using a per-run generator so runs remain independent.
  auto x = play.agility_rng;
  x ^= x << 13; x ^= x >> 17; x ^= x << 5;
  play.agility_rng = x ? x : 0x6d2b79f5u;
  return bound ? play.agility_rng % bound : 0;
}

void agility_generate_platform(TrainingPlay& play, std::size_t index) {
  if (index >= 6) return;
  auto& platform = play.agility_platforms[index];
  // Recovered from sub_42016e40: gap 20..28, width 30..42, horizontal
  // displacement 36..72 with a random sign, and 24 candidate attempts.
  float x = play.last_platform_x;
  float y = play.last_platform_y + 20.0f;
  float width = 42.0f;
  bool accepted = false;
  for (unsigned attempt = 0; attempt < 24; ++attempt) {
    const float gap = 20.0f + static_cast<float>(agility_random(play, 9));
    const float offset = 36.0f + static_cast<float>(agility_random(play, 37));
    const float candidate_x = play.last_platform_x +
        (agility_random(play, 2) ? offset : -offset);
    const float candidate_width = 30.0f + static_cast<float>(agility_random(play, 13));
    // Exact sub_42016d68 placement/reachability gate, recovered from the C
    // export: compare horizontal gap plus half-widths against the flight range.
    constexpr float kScale = 0.5f, kPlayerRadius = 6.0f;
    constexpr float kFlightHeight = 54.1875f, kGravity = 420.0f;
    constexpr float kTakeoffBias = 0.425f, kHorizontalSpeed = 165.0f;
    constexpr float kReachScale = 0.8f;
    const float margin = std::abs(candidate_x - play.last_platform_x) +
                         play.last_platform_width * kScale + kPlayerRadius;
    const float slack = kFlightHeight - gap;
    const float airtime = std::sqrt((2.0f * slack) / kGravity) + kTakeoffBias;
    const float reach = candidate_width * kScale + airtime * kHorizontalSpeed * kReachScale + kPlayerRadius;
    if (candidate_x >= 25.0f && candidate_x <= 215.0f && margin <= reach) {
      x = candidate_x; y = play.last_platform_y + gap; width = candidate_width;
      accepted = true;
      break;
    }
  }
  if (!accepted) {
    width = 42.0f;
    const float sign = play.last_platform_x > 120.0f ? -1.0f : 1.0f;
    x = std::clamp(play.last_platform_x + sign * 36.0f, 25.0f, 215.0f);
    y = play.last_platform_y + 20.0f;
  }
  platform = {x, y, width};
  play.last_platform_x = x;
  play.last_platform_y = y;
  play.last_platform_width = width;
}

void agility_init(TrainingPlay& play, std::uint32_t seed) {
  play.agility_rng ^= seed + 0x9e3779b9u + (play.agility_rng << 6) + (play.agility_rng >> 2);
  if (!play.agility_rng) play.agility_rng = 0x6d2b79f5u;
  play.agility_platforms[0] = {120.0f, 10.0f, 48.0f};
  play.last_platform_x = 120.0f;
  play.last_platform_y = 10.0f;
  play.last_platform_width = 48.0f;
  for (std::size_t i = 1; i < 6; ++i) agility_generate_platform(play, i);
  play.player_y = 10.0f;
  play.player_vy = 255.0f;
  play.player_x = 120.0f;
  play.agility_x = 120;
  play.camera_y = 0;
  play.agility_best_landing_y = 10.0f;
  play.max_height_cm = 10.0f;
  play.height_cm = 10.0f;
  play.chain = play.max_chain = 0;
  play.agility_accumulator_ms = 0;
  play.agility_direction = 0;
  play.agility_failed = false;
}

void training_next_trial(LocalState& state) {
  auto& play = state.play;
  const auto mode = static_cast<OriginalTrainingMode>(state.training_mode);
  const auto trial = state.training_session.completed_trials;
  reset_training_play(play);
  play.roll = training_roll(state);
  play.event_ms = training_event_ms(mode, trial, play.roll);
  play.ammo = kShootingAmmo;
  switch (state.training_mode) {
    case TrainingMode::Stamina:
      play.object_x = 240;
      break;
    case TrainingMode::Defense:
      // The projectile starts inside the launcher muzzle, not beyond the screen.
      play.object_x = 202;
      break;
    case TrainingMode::Shooting:
      play.target_mask = 0x3F;  // six targets, original 6-hit score band
      play.ammo = kShootingAmmo;
      break;
    case TrainingMode::Resist:
      play.catcher_lane = 1;
      play.projectile_lane = static_cast<std::uint8_t>(play.roll % 3u);
      play.projectile_x = 240;
      break;
    case TrainingMode::Agility:
      agility_init(play, state.home_ticks + state.training_session.accumulated_points + state.training_actions);
      break;
    default:
      break;
  }
}

}  // namespace

void training_begin(LocalState& state) {
  if (state.sleeping) return;
  state.training_blocked = false;
  state.training_settled = false;
  state.last_ev_gain = 0;
  if (state.stage == 0) {
    // Nothing to train yet: an egg cannot enter a training session.
    state.training_blocked = true;
    state.training_finished = true;
    return;
  }
  if (state.energy == 0) {
    state.training_blocked = true;
    state.training_finished = true;
    return;
  }
  // Durable debit before play; a failed save in the original aborts the start. The last
  // run costs whatever is left, so stamina reaches zero instead of stranding at 1-2.
  state.energy = state.energy > kTrainingEnergyCost
      ? static_cast<std::uint8_t>(state.energy - kTrainingEnergyCost) : 0;
  reset_training_play(state.play);
  state.training_finished = false;
  state.training_failed = false;
  state.training_ready = false;
  state.training_round = 0;
  state.training_score = 0;
  state.training_combo = 0;
  state.training_hold = 0;
  state.training_hit_ms = 0;
  state.training_feedback_ms = 0;
  state.training_jump_notice_ms = 0;
  state.training_holding = false;
  state.training_hold_start_ms = 0;
  training_start(state.training_session,
                 static_cast<OriginalTrainingMode>(state.training_mode));
  training_next_trial(state);
  if (state.training_mode == TrainingMode::Strength) {
    state.play.event_ms = training_event_ms(OriginalTrainingMode::Strength, 0);
  }
  state.screen = LocalScreen::TrainingGame;
}

void training_update(LocalState& state, std::uint32_t dt_ms) {
  if (state.screen != LocalScreen::TrainingGame) return;
  const bool final_strength_hit =
      state.training_mode == TrainingMode::Strength &&
      state.training_session.finished && state.training_hit_ms != 0 &&
      state.training_session.last_points >= 50;
  if (state.training_feedback_ms != 0) {
    state.training_feedback_ms += dt_ms;
    // Keep the per-trial Digimon + grade interstitial visible for about one second
    // before advancing to the aggregate result or next trial.
    const auto feedback_limit = state.training_mode == TrainingMode::Defense
        ? kDefenseImpactPauseMs : kTrainingResultIntroMs;
    if (state.training_feedback_ms > feedback_limit) state.training_feedback_ms = 0;
  }
  const auto final_strength_animation_ms =
      state.training_session.last_points == 100
          ? kStrengthStrikeAnimationMs : kStrengthGoodCrackMs;
  if (final_strength_hit &&
      state.training_feedback_ms >= final_strength_animation_ms) {
    state.training_finished = true;
  }
  if (state.training_jump_notice_ms != 0) {
    state.training_jump_notice_ms += dt_ms;
    if (state.training_jump_notice_ms > 360) state.training_jump_notice_ms = 0;
  }
  if (state.training_ready) return;
  if (state.training_mode == TrainingMode::Defense && state.play.resolved) {
    if (state.training_feedback_ms == 0) {
      if (state.training_session.finished) state.training_finished = true;
      else training_next_trial(state);
    }
    return;
  }
  if (state.training_finished &&
      !(state.training_mode == TrainingMode::Stamina && state.play.resolved &&
        state.play.object_x > -10)) return;
  auto& play = state.play;
  play.elapsed_ms += dt_ms;
  const auto mode = state.training_mode;

  if (mode == TrainingMode::Stamina || mode == TrainingMode::Defense) {
    // Incoming object travels to the player line at play.event_ms.
    const float progress = play.event_ms
        ? static_cast<float>(play.elapsed_ms) / static_cast<float>(play.event_ms) : 1.0f;
    const int x = mode == TrainingMode::Stamina
        ? 240 - static_cast<int>(progress * 200.0f)
        : 202 - static_cast<int>(progress * 124.0f);
    play.object_x = mode == TrainingMode::Stamina
        ? static_cast<std::int16_t>(x < -10 ? -10 : x)
        : static_cast<std::int16_t>(x < 78 ? 78 : x);
    if (mode == TrainingMode::Stamina) {
      play.jump_v = static_cast<std::int16_t>(play.jump_v + static_cast<int>(900 * dt_ms) / 1000);
      play.jump_y = static_cast<std::int16_t>(play.jump_y + play.jump_v * static_cast<int>(dt_ms) / 1000);
      if (play.jump_y > 0) { play.jump_y = 0; play.jump_v = 0; }
    }
    // Timing reference is first contact: obstacle x=72 meets the pet sprite's
    // right edge (x=40..71). Keep accepting the jump until it has passed the
    // pet's left edge (x=30), so the symmetric late GOOD/PERFECT window can
    // actually be reached instead of resolving on the first contact frame.
    const auto impact_ms = mode == TrainingMode::Stamina
        ? play.event_ms * 84u / 100u : play.event_ms;
    const auto pass_ms = mode == TrainingMode::Stamina
        ? play.event_ms * 105u / 100u : play.event_ms;
    if (play.elapsed_ms >= pass_ms && !play.resolved) {
      if (mode == TrainingMode::Stamina) {
        if (!play.jumped) {
          training_score(state, 0);
        } else {
          const auto late = impact_ms > play.jump_press_ms
              ? impact_ms - play.jump_press_ms : play.jump_press_ms - impact_ms;
          // Airborne when the obstacle's trailing edge clears the pet.
          const bool cleared = play.jump_y < 0;
          training_score(state, cleared ? training_timing_points(late) : 0);
        }
      } else {
        // Defense: one block per trial, scored by how close it was to arrival.
        training_score(state, play.block_used ? play.pending_points : 0);
      }
    }
    if (mode == TrainingMode::Stamina && play.resolved &&
        play.elapsed_ms >= play.event_ms * 125u / 100u) {
      if (state.training_session.finished) state.training_finished = true;
      else training_next_trial(state);
    }
  } else if (mode == TrainingMode::Strength) {
    // The recovered per-trial event time is the charge window: releasing inside
    // it scores, letting it run out or never pressing at all is a miss.
    if (play.event_ms && play.elapsed_ms >= play.event_ms && !play.resolved) {
      if (state.training_holding) {
        const auto held = play.elapsed_ms >= play.jump_press_ms
            ? play.elapsed_ms - play.jump_press_ms : 0u;
        state.training_hold = training_strength_gauge(
            held, state.training_session.completed_trials);
        state.training_holding = false;
        // Letting the charge window expire without a release is a miss: the
        // original scores a release event, and no release happened.
        training_score(state, 0);
      } else {
        training_score(state, 0);
      }
    } else if (state.training_holding) {
      const auto held = play.elapsed_ms >= play.jump_press_ms
          ? play.elapsed_ms - play.jump_press_ms : 0u;
      state.training_hold = training_strength_gauge(
          held, state.training_session.completed_trials);
    }
  } else if (mode == TrainingMode::Shooting) {
    // Discs move right from elapsed time; the aim point is stationary.
    for (std::uint8_t target = 0; target < kShootingTargets; ++target) {
      const auto bit = static_cast<std::uint8_t>(1u << target);
      if ((play.falling_target_mask & bit) &&
          play.elapsed_ms - play.target_fall_started_ms[target] >= kShootingTargetFallDurationMs) {
        play.falling_target_mask = static_cast<std::uint8_t>(play.falling_target_mask & ~bit);
      }
    }
    if (play.ammo == 0 || play.elapsed_ms >= kShootingDurationMs ||
        (play.target_mask == 0 && play.falling_target_mask == 0)) {
      training_score(state, training_shooting_points(
          play.hits, static_cast<std::uint8_t>(kShootingAmmo - play.ammo)));
    }
  } else if (mode == TrainingMode::Resist) {
    const float progress = play.event_ms
        ? static_cast<float>(play.elapsed_ms) / static_cast<float>(play.event_ms) : 1.0f;
    const int x = 240 - static_cast<int>(progress * 190.0f);
    play.projectile_x = static_cast<std::uint8_t>(x < 50 ? 50 : x);
    if (play.elapsed_ms >= play.event_ms && !play.resolved) {
      training_score(state, training_resist_points(play.catcher_lane, play.projectile_lane));
    }
  } else if (mode == TrainingMode::Agility) {
    // Original mode-5 loop: cap a frame delta at 80ms, then simulate exact
    // 10ms steps. The original state is in world coordinates with six moving
    // platform records, a camera, gravity and an automatic 255px/s bounce.
    play.agility_accumulator_ms += dt_ms > 80u ? 80u : dt_ms;
    while (play.agility_accumulator_ms >= 10u && !play.resolved) {
      play.agility_accumulator_ms -= 10u;
      const float old_x = play.player_x;
      const float old_y = play.player_y;
      const float dt = 0.01f;
      play.player_vx = static_cast<float>(play.agility_direction) * 165.0f;
      const float new_x = std::clamp(old_x + play.player_vx * dt, 12.0f, 228.0f);
      play.player_x = new_x;
      play.agility_x = static_cast<std::int16_t>(new_x);

      // Original's normal ballistic step is 600u/s^2. Its narrow 0<vy<6
      // apex branch is a separate two-part integration, preserved verbatim.
      if (play.player_vy <= 0.0f || play.player_vy >= 6.0f) {
        play.player_y = old_y + play.player_vy * dt - 300.0f * dt * dt;
        play.player_vy -= 600.0f * dt;
      } else {
        const float time_to_apex = play.player_vy / 600.0f;
        const float after_apex = dt - time_to_apex;
        play.player_y = old_y + play.player_vy * time_to_apex -
                        300.0f * time_to_apex * time_to_apex -
                        210.0f * after_apex * after_apex;
        play.player_vy = -420.0f * after_apex;
      }

      if (play.player_vy < 0.0f) {
        int landed = -1;
        float landing_y = -1.0e9f;
        for (int i = 0; i < 6; ++i) {
          const auto& p = play.agility_platforms[i];
          if (p.y <= old_y && play.player_y <= p.y && p.y > landing_y) {
            const float t = std::clamp((old_y - p.y) / (old_y - play.player_y), 0.0f, 1.0f);
            const float contact_x = old_x + (new_x - old_x) * t;
            if (contact_x >= p.x - p.width * 0.5f - 6.0f &&
                contact_x <= p.x + p.width * 0.5f + 6.0f) {
              landed = i;
              landing_y = p.y;
            }
          }
        }
        if (landed >= 0) {
          play.player_y = landing_y;
          play.player_vy = 255.0f;
          if (landing_y > play.agility_best_landing_y + 0.1f) {
            play.agility_best_landing_y = landing_y;
            ++play.chain;
            if (play.chain > play.max_chain) play.max_chain = play.chain;
          } else {
            play.chain = 0;
          }
        }
      }

      if (play.player_y > play.max_height_cm) play.max_height_cm = play.player_y;
      if (play.player_y - play.camera_y > 54.0f) play.camera_y = play.player_y - 54.0f;
      for (std::size_t i = 0; i < 6; ++i) {
        if (play.agility_platforms[i].y < play.camera_y - 8.0f) {
          agility_generate_platform(play, i);
        }
      }

      if (play.player_y < play.camera_y - 15.0f) {
        play.agility_failed = true;
        state.training_failed = true;
        training_score(state, training_agility_points(play.max_height_cm, play.max_chain));
      } else if (play.elapsed_ms >= 29999u || play.max_height_cm - 10.0f > 479.0f) {
        training_score(state, training_agility_points(play.max_height_cm, play.max_chain));
      }
    }
  }
}

void training_action(LocalState& state, std::uint32_t now_ms) {
  if (state.sleeping || state.screen != LocalScreen::TrainingGame || state.training_finished) return;
  if (state.training_ready) {
    state.training_ready = false;
    return;
  }
  auto& play = state.play;
  if (play.resolved) return;
  switch (state.training_mode) {
    case TrainingMode::Strength:
      if (!state.training_holding) {
        state.training_holding = true;
        state.training_hold_start_ms = now_ms;
        state.training_hold = 0;
        play.jump_press_ms = play.elapsed_ms;
      }
      break;
    case TrainingMode::Stamina:
      if (!play.jumped && play.jump_y == 0) {
        play.jumped = true;
        state.training_jump_notice_ms = 1;
        play.jump_press_ms = play.elapsed_ms;
        play.jump_v = -260;
      }
      break;
    case TrainingMode::Defense:
      if (!play.block_used) {
        play.block_used = true;
        const auto early = play.elapsed_ms > play.event_ms
            ? play.elapsed_ms - play.event_ms : play.event_ms - play.elapsed_ms;
        play.pending_points = training_defense_points(early);
      }
      break;
    case TrainingMode::Shooting:
      if (play.ammo > 0) {
        --play.ammo;
        // Test the moving discs at the same elapsed position used by the renderer.
        for (std::uint8_t target = 0; target < kShootingTargets; ++target) {
          const std::uint8_t bit = static_cast<std::uint8_t>(1u << target);
          if ((play.target_mask & bit) && training_shooting_hit_at(
                  play.elapsed_ms, target, kShootingShotX)) {
            play.target_mask = static_cast<std::uint8_t>(play.target_mask & ~bit);
            play.falling_target_mask = static_cast<std::uint8_t>(play.falling_target_mask | bit);
            play.target_fall_started_ms[target] = play.elapsed_ms;
            play.target_fall_x[target] = training_shooting_target_center_x(play.elapsed_ms, target);
            ++play.hits;
            break;
          }
        }
        if (play.ammo == 0) training_score(state, training_shooting_points(
            play.hits, static_cast<std::uint8_t>(kShootingAmmo - play.ammo)));
      }
      break;
    case TrainingMode::Resist:
      break;
    case TrainingMode::Agility:
      break;
  }
}

void training_release(LocalState& state, std::uint32_t now_ms) {
  if (state.sleeping || state.screen != LocalScreen::TrainingGame || state.training_finished) return;
  if (state.training_mode != TrainingMode::Strength || !state.training_holding) return;
  state.training_holding = false;
  const auto held = state.play.elapsed_ms >= state.play.jump_press_ms
      ? state.play.elapsed_ms - state.play.jump_press_ms : 0u;
  state.training_hold = training_strength_gauge(
      held, state.training_session.completed_trials);
  if (state.play.resolved) return;
  // Starts the door-break animation: the view reads this stamp and animates for ~400 ms.
  state.training_hit_ms = now_ms == 0 ? 1u : now_ms;
  training_score(state, training_strength_points(state.training_hold));
}

void training_move(LocalState& state, int delta) {
  if (state.sleeping || state.screen != LocalScreen::TrainingGame || state.training_finished) return;
  auto& play = state.play;
  if (state.training_mode == TrainingMode::Resist) {
    const int lane = static_cast<int>(play.catcher_lane) + delta;
    play.catcher_lane = static_cast<std::uint8_t>(lane < 0 ? 0 : (lane > 2 ? 2 : lane));
  } else if (state.training_mode == TrainingMode::Agility) {
    // This is a held control value, not a one-step nudge. The game loop applies
    // the original horizontal speed every 10ms and zero immediately stops it.
    play.agility_direction = static_cast<std::int8_t>(delta < 0 ? -1 : (delta > 0 ? 1 : 0));
  }
}

namespace {

}  // namespace

BattleCommand battle_enemy_command(LocalState& state) {
  // Melee is the common case; a quarter of the opponent's exchanges are guards and a
  // sixth are the ranged skill.
  const std::uint32_t roll = next_random(state) % 12u;
  if (roll < 3) return BattleCommand::Defend;
  if (roll < 5) return BattleCommand::Skill;
  return BattleCommand::Melee;
}

void battle_action(LocalState& state, BattleCommand command) {
  if (state.sleeping) return;
  const BattleConfig config;

  // A wounded Digimon must be treated before it can enter or continue a fight.
  if (state.injured) {
    state.screen = LocalScreen::BattleMenu;
    return;
  }

  // An egg or a pet at zero HP cannot fight; the battle menu stays open for other entries.
  if (state.stage == 0 || state.hp == 0) {
    state.screen = LocalScreen::BattleMenu;
    return;
  }

  if (!state.battle_active) {
    // Use the selected pet's actual species. Mapping by stage silently replaced
    // Virus/Data forms with the default Vaccine form for that stage.
    const BattleForm* player = battle_form_by_name(state.species);
    if (!player || state.energy < config.energy_cost) {
      state.screen = LocalScreen::BattleMenu;
      return;
    }
    // The opponent's stage comes from the weighted table (mostly the player's own
    // stage, with a slice one step up or down), then a form at that stage. A mirror
    // match is allowed: meeting the same species is normal, and the stats are
    // identical, so it comes down to the charge ranks.
    const BattleForm* enemy = state.battle_forced_enemy
                                  ? battle_form_by_name(state.battle_forced_enemy)
                                  : battle_opponent_for_stage(
                                        static_cast<std::uint8_t>(state.stage),
                                        next_random(state));
    // Baby I and Baby II never fight, and a forced opponent (the partner slot, or the
    // console's `battle <name>`) used to skip the stage table entirely, so a Baby
    // partner could be dragged into a match. Same rule as the weighted picker and the
    // link handshake.
    if (!enemy || enemy->stage < kFirstBattleStage) {
      state.screen = LocalScreen::BattleMenu;
      return;
    }
    state.battle_started_below_half_hp = state.hp < 50;
    Battle battle;
    battle_begin(battle, *player, *enemy);
    // The opponent fields its health once, here: a fight in progress keeps the value it
    // started with, so the share must not be re-applied on every exchange.
    battle.player_ev_reset = state.ev_reset_item_used;
    battle.enemy_hp = battle_opponent_max_hp(*enemy, *player, state.battle_stat[0],
                                             state.ev_reset_item_used);
    const auto player_max_hp = battle_max_hp(*player, state.battle_stat[0]);
    battle.player_hp = battle_hp_from_percent(state.hp, player_max_hp);
    state.energy = state.energy > config.energy_cost
      ? static_cast<std::uint8_t>(state.energy - config.energy_cost) : 0;
    state.battle_active = true;
    state.battle_is_link = state.battle_forced_enemy != nullptr;
    state.battle_player_name = player->name;
    state.battle_enemy_name = enemy->name;
    state.battle_player_hp = battle.player_hp;
    state.battle_enemy_hp = battle.enemy_hp;
    state.battle_enemy_power = enemy->power;
    state.battle_enemy_attr = enemy->attribute;
    state.battle_exchanges = 0;
    state.battle_intro = true;
    state.battle_result_pending = false;
    state.battle_last_result_won = false;
    state.battle_dp_gain = 0;
    state.battle_last_player_missed = false;
    state.battle_last_enemy_missed = false;
    state.battle_last_enemy_action_skipped = false;
    state.battle_last_player_damage = 0;
    state.battle_last_enemy_damage = 0;
    state.combo = 0;
    state.battle_damage = 0;
    state.hp = battle_hp_to_percent(battle.player_hp, player_max_hp);
    // The fighters' x positions were read by the battle screen but never set, so
    // both were drawn at x=0 (and the enemy at -16, clipped off the edge). They are
    // placed here, once per battle, with room for the 32-wide sprites in the frame.
    state.player_x = 36;
    state.enemy_x = 172;
    // One started fight is one attempt, however it was started.
    if (state.battles < 0xFFFF) ++state.battles;
    return;
  }

  // One key press is one exchange. The charge rank comes from how many times the
  // player has pressed, capped at critical — the same shape as the charge meter.
  const std::uint8_t rank = state.combo > 4 ? 4 : state.combo;
  const std::uint8_t enemy_rank = static_cast<std::uint8_t>(next_random(state) % 5u);
  const BattleCommand enemy_command = battle_enemy_command(state);
  // Both forms come from the generated table, so a missing form ends the fight
  // instead of dereferencing null.
  const BattleForm* player_form = battle_form_by_name(state.battle_player_name);
  const BattleForm* enemy_form = battle_form_by_name(state.battle_enemy_name);
  if (!player_form || !enemy_form) {
    state.battle_active = false;
    state.screen = LocalScreen::BattleMenu;
    return;
  }
  // Trait power contributes to the same published hit-rate formula as form power.
  BattleForm boosted = *player_form;
  boosted.power = static_cast<std::uint16_t>(boosted.power + state.trait_power);
  // Speed moves the chance to connect. The pet brings its trained value; the CPU has no
  // training of its own, so it receives the same share of the surplus that attack and
  // defence already hand over, and growing up raises this bar too.
  const int player_speed = state.battle_stat[5] ? state.battle_stat[5] : speed_for(boosted);
  const int seed_speed = speed_for(boosted);
  const int trained_speed = player_speed > seed_speed ? player_speed - seed_speed : 0;
  const TrainedShare share = trained_stat_share(state.ev_reset_item_used, player_form->stage);
  int enemy_speed = speed_for(*enemy_form);
  enemy_speed += trained_speed * share.num / share.den;
  const bool player_missed = command != BattleCommand::Defend &&
      (next_random(state) % 100u >=
       battle_hit_rate(boosted, *enemy_form, player_speed, enemy_speed));
  const bool enemy_missed = enemy_command != BattleCommand::Defend &&
      (next_random(state) % 100u >=
       battle_hit_rate(*enemy_form, boosted, enemy_speed, player_speed));

  // The two potions raise a STAT instead, which
  // is what their own description says ("permanent melee attack/defence +"): they are
  // added on top of the trained values below, so one bottle is worth exactly +1 in
  // the fight and on the status page. The defence potion used to be saved and never
  // read, so it did nothing at all.
  Battle battle;
  battle_begin(battle, boosted, *enemy_form);
  battle.player_ev_reset = state.ev_reset_item_used;
  // The pet's trained stats ride along: this is what makes training mean something in
  // a fight, and what gives the defence command a real value.
  for (std::size_t i = 0; i < 6; ++i) battle.player_stat[i] = state.battle_stat[i];
  // Permanent potion bonuses ride on the stats the player can also see.
  battle.player_stat[1] = static_cast<std::uint8_t>(
      battle.player_stat[1] + state.perm_attack > 255 ? 255
                                                     : battle.player_stat[1] + state.perm_attack);
  battle.player_stat[2] = static_cast<std::uint8_t>(
      battle.player_stat[2] + state.perm_defense > 255 ? 255
                                                      : battle.player_stat[2] + state.perm_defense);
  // Continue from the stored HP rather than restarting the fight.
  battle.player_hp = state.battle_player_hp;
  battle.enemy_hp = state.battle_enemy_hp;
  battle.exchanges = state.battle_exchanges;

  const std::uint16_t enemy_hp_before = battle.enemy_hp;
  const std::uint16_t player_hp_before = battle.player_hp;
  battle_exchange(battle, command, rank, enemy_command, enemy_rank, config,
                  player_missed, enemy_missed);
  if (command == BattleCommand::Skill && state.skill_charges > 0) --state.skill_charges;

  state.battle_player_hp = battle.player_hp;
  state.battle_enemy_hp = battle.enemy_hp;
  state.battle_exchanges = battle.exchanges;
  state.battle_last_player_command = command;
  state.battle_last_enemy_command = enemy_command;
  state.battle_last_player_missed = player_missed;
  state.battle_last_enemy_missed = enemy_missed;
  state.battle_last_enemy_action_skipped = battle.last_enemy_action_skipped;
  state.battle_last_player_damage = static_cast<std::uint16_t>(
      enemy_hp_before > battle.enemy_hp ? enemy_hp_before - battle.enemy_hp : 0);
  state.battle_last_enemy_damage = static_cast<std::uint16_t>(
      player_hp_before > battle.player_hp ? player_hp_before - battle.player_hp : 0);
  state.hp = battle_hp_to_percent(battle.player_hp,
                                  battle_max_hp(*player_form, state.battle_stat[0]));
  // Damage dealt to the opponent this exchange, accumulated for the counter.
  state.battle_damage = static_cast<std::uint16_t>(
      state.battle_damage + (enemy_hp_before > battle.enemy_hp ? enemy_hp_before - battle.enemy_hp : 0));
  // Only a melee swing builds the charge meter. Guarding used to advance it too, which
  // let a player charge a critical by blocking repeatedly.
  if (command == BattleCommand::Melee && state.combo < 99) ++state.combo;

  if (!battle.finished) return;

  // Resolve exactly once: history, per-stage count, window and injury.
  record_battle(state, battle.player_won);
  if (state.battle_is_link) {
    // The FAQ unlocks the slot on the battle itself, whatever the result.
    record_link_result(state, battle.player_won);
    state.battle_is_link = false;
    state.battle_forced_enemy = nullptr;
  }
  const std::uint8_t injury_pct =
      battle.player_won ? config.injury_chance_win : config.injury_chance_loss;
  // Odds and consequences live in apply_battle_injury so the local fight, the model
  // battle and the link fight cannot drift apart.
  apply_battle_injury(state, injury_pct);

  state.battle_active = false;
  state.battle_result_pending = true;
  state.battle_last_result_won = battle.player_won;
  state.battle_exchanges = battle.exchanges;
  // Leave the fight view active so the result card can be read before returning.
  state.screen = LocalScreen::BattleGame;
}

} // namespace digiadv
