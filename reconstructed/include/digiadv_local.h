#pragma once

#include <cstddef>
#include <cstdint>
#include "digiadv_training_session.h"
#include "digiadv_battle_command.h"

namespace digiadv {

// Defined in digiadv_evolutions.h, which is generated and must not be pulled in here.
struct EvolutionRule;

// Diagnostic sink for a finished training settlement: mode, EV award, resulting
// pool and the battle stat it feeds. The firmware points it at its own log so a
// device report can be settled from the log; tests leave it null.
// Optional diagnostic sink for a save whose stats cannot be explained by its pools.
extern void (*g_model_stat_note)(std::uint8_t stat, unsigned stat_value,
                                 unsigned form_base, unsigned pool);
extern void (*g_model_log_training)(std::uint8_t mode, std::uint8_t ev_gain,
                                    std::uint8_t pool, std::uint8_t stat);

constexpr std::uint8_t kTrainingEnergyCost = 3;

// Local-first application state. Network transport is intentionally absent.
enum class LocalScreen : std::uint8_t {
  Home,
  Care,
  StatusPage,
  TrainingMenu,
  TrainingGame,
  BattleMenu,
  BattleGame,
  Bag,
  Shop,
  Wifi,
  Settings,
  Registry,
  Catalog,
  Reference,   // full database sheet for one species, read from the SD card
  Help,        // what the original opens on Tab: controls, gates, commands
  Link,        // link battle: menu, search, fight, result
  EggSelect,   // choosing which Digitama to hatch
  Partner,     // second pet, jogress and mode change
  Library,     // small chooser behind the catalogue icon: catalog or partner
  Guide,       // in-device guide to game rules and mechanics
  Backdrops,   // backdrop chooser: one scene per row, applied with Enter
};

// Original internal order from the dispatch at 0x42001330: 0 Stamina (obstacle
// jump), 1 Strength (charge), 2 Defense (timed block), 3 Shooting, 4 Resist
// (catch), 5 Agility (platforms). This is also the training-menu order.
enum class TrainingMode : std::uint8_t { Stamina, Strength, Defense, Shooting, Resist, Agility };

struct ArenaDefinition {
  const char* id;
  const char* title;
  const char* background_path;
};

// Per-game runtime. The original stores its own fields at state+0x1a0..; this
// mirrors the behaviour rather than the exact layout.
struct TrainingPlay {
  std::uint32_t elapsed_ms = 0;   // time inside the current trial / run
  std::uint32_t event_ms = 0;     // scheduled arrival time for this trial
  std::uint8_t roll = 0;          // original xorshift roll, bounded 0..4
  bool resolved = false;          // trial already scored
  bool block_used = false;        // Defense allows one block per trial
  std::uint8_t pending_points = 0; // Defense: score held until the object lands
  std::int16_t object_x = 240;    // incoming object; signed so it can leave the screen
  std::int16_t jump_y = 0;        // vertical offset in px (negative is up)
  std::int16_t jump_v = 0;        // vertical speed, px per second
  std::uint32_t jump_press_ms = 0; // when Space was pressed in this trial
  bool jumped = false;
  std::uint8_t hits = 0;          // Shooting
  std::uint8_t ammo = 0;
  std::uint8_t target_mask = 0;
  std::uint8_t falling_target_mask = 0;
  std::uint32_t target_fall_started_ms[6] = {};
  std::int16_t target_fall_x[6] = {};
  std::uint8_t catcher_lane = 1;  // Resist, 0..2
  std::uint8_t projectile_lane = 1;
  std::uint8_t projectile_x = 240;
  // Agility uses world coordinates (positive Y is up), matching the original
  // mode-5 state. The six generated platform records are (center X, world Y,
  // width); only their presentation is transformed through camera_y.
  struct AgilityPlatform { float x = 0; float y = 0; float width = 0; };
  AgilityPlatform agility_platforms[6]{};
  float height_cm = 0;
  float max_height_cm = 10;
  float player_y = 10;
  float player_vy = 255;
  float player_vx = 0;
  float player_x = 120;
  float camera_y = 0;
  float agility_best_landing_y = 10;
  float last_platform_x = 120;
  float last_platform_y = 10;
  float last_platform_width = 48;
  std::uint32_t agility_accumulator_ms = 0;
  std::uint32_t agility_rng = 0x6d2b79f5u;
  std::uint32_t chain = 0;
  std::uint32_t max_chain = 0;
  std::int16_t agility_x = 120;   // original screen-space horizontal range 12..228
  std::int8_t agility_direction = 0;
  bool agility_failed = false;
};

struct LocalState {
  LocalScreen screen = LocalScreen::Home;
  std::size_t menu_index = 0;
  std::size_t home_icon = 0;
  std::size_t digimon_index = 0;
  std::size_t arena_index = 0;
  std::size_t cursor = 0;
  std::size_t care_item = 0;
  std::size_t bag_item = 0;
  std::size_t registry_cursor = 0;
  std::size_t catalog_cursor = 0;
  std::uint8_t status_page = 0;
  std::uint8_t training_page = 0;
  TrainingMode training_mode = TrainingMode::Stamina;
  std::uint8_t training_round = 0;
  std::uint8_t training_score = 0;
  std::uint8_t training_combo = 0;
  std::uint8_t training_hold = 0;
  std::uint32_t training_hold_start_ms = 0;
  std::uint32_t training_hit_ms = 0;      // when the strike landed (break animation)
  std::uint32_t training_feedback_ms = 0; // age of the last per-trial score display
  std::uint32_t training_jump_notice_ms = 0; // age of the brief JUMP! cue
  OriginalTrainingSession training_session{};
  TrainingPlay play{};
  bool training_holding = false;
  bool training_ready = false;             // brief retry interstitial before round 1
  bool training_finished = false;
  bool training_failed = false;
  // Training settlement awards EVs only after a successful save.
  bool training_blocked = false;
  bool training_settled = false;
  std::uint8_t last_ev_gain = 0;
  // Per-mode EV pool in original mode order, capped at 100 (the "n/100" the
  // result screen prints). Measured: a perfect run adds 5.
  std::uint8_t ev[6] = {};
  // Battle stats the trained mode feeds. Measured on the device (result
  // screens): Stamina -> Life (+Speed), Strength -> Melee ATK, Defense ->
  // Melee DEF, Shooting -> Ranged ATK, Resist -> Ranged DEF, Agility -> Speed.
  std::uint8_t last_stat_gain = 0;
  // Per-battle-stat growth pools, 0..100: the "n/100" the result screen prints
  // is one of these. Measured: +5 per EV-paying training. A stat gains +1 each
  // time its pool crosses a multiple of 30 (evidence: Agility 28->33 gained,
  // 33->38 did not; Defense/Shooting/Resist 15->20 and 0->5 did not; Stamina
  // 26->31 did). One observed Stamina run gained +2, which needs a second
  // crossing - still open.
  std::uint8_t stat_pool[6] = {};
  // Battle stats raised by training. Empirical capture on the original device
  // (2026-11-17) shows Stamina reporting "Life +1" and Strength "Melee Attack
  // +1" alongside EV +5, so training feeds the six battle stats below rather
  // than the six training names. Order follows the embedded label set at
  // 0x3c135eb8: Life, Melee ATK, Melee DEF, Ranged ATK, Ranged DEF, Speed.
  std::uint8_t battle_stat[6] = {};
  std::uint8_t battle_page = 0;
  std::uint8_t combo = 0;
  std::uint8_t enemy_x = 190;
  std::uint8_t player_x = 28;
  std::uint8_t item_count = 1;
  // Inventory, one counter per entry of the generated item catalogue.
  std::uint8_t items[8] = {10, 0, 5, 0, 0, 5, 0, 0};
  bool ev_reset_item_bought = false;
  bool ev_reset_item_used = false;
  // Permanent potion bonuses: attack adds to battle power, defence reduces
  // incoming damage (see the battle code for the mapping).
  std::uint16_t perm_attack = 0;
  std::uint16_t perm_defense = 0;
  std::uint16_t dp = 45;
  // Serialized bytes 75..76 remain reserved to preserve the legacy save layout.
  std::uint16_t dp_spent = 0;
  std::uint16_t battles = 0;
  std::uint16_t wins = 0;
  std::uint16_t care_actions = 0;
  std::uint16_t training_actions = 0;         // since the last evolution
  std::uint16_t lifetime_training_actions = 0;  // never reset: what the stats banked
  // EV already awarded to this form, 0..100. The EV pools are the visible meter and the
  // EV Reset item zeroes them; this counter is the training budget that item must not
  // refund, otherwise a reset simply doubles what one form can bank and a trained pet
  // wins every fight. Cleared when the form changes.
  std::uint8_t ev_earned_form = 0;
  std::uint16_t battle_damage = 0;
  // Transient battle presentation data (not persisted): one command exchange's
  // resolved actions, used by the handheld renderer for animation and feedback.
  bool battle_intro = false;
  bool battle_result_pending = false;
  bool battle_last_result_won = false;
  bool battle_last_player_missed = false;
  bool battle_last_enemy_missed = false;
  bool battle_last_enemy_action_skipped = false;
  std::uint16_t battle_dp_gain = 0;  // actual DP credited for the last battle win
  BattleCommand battle_last_player_command = BattleCommand::Melee;
  BattleCommand battle_last_enemy_command = BattleCommand::Melee;
  std::uint16_t battle_last_player_damage = 0;
  std::uint16_t battle_last_enemy_damage = 0;
  std::uint32_t stage = 0; // starts at Digitama (egg)
  // Current species name. The device line derives it from the stage, but a
  // second pet (partner slot) and Jogress need an explicit species, so it is
  // stored rather than guessed.
  const char* species = nullptr;
  // Evolution bookkeeping, all measured from the device's own terminal help
  // ("阶段分钟 / 训练 / 熟练 / 失误上限") and from the 育成状态 page:
  //   stage timer accumulates while the pet is awake and uninjured;
  //   proficiency (熟练) grows ~2-3 per training;
  //   mistakes (失误) and stress (压力) gate the transition.
  std::uint32_t stage_timer_ms = 0;
  std::uint32_t proficiency = 0;
  std::uint32_t mistakes = 0;
  // Per-form bonus Condition hearts from low-HP battle losses and untreated injuries.
  // Kept separate from care mistakes so it cannot trigger neglect-death rules.
  std::uint8_t condition_bonus = 0;
  std::uint32_t stress = 0;
  // Carry for the stress recovery clock. It used to be a function-static inside
  // tick_evolution, which made it SHARED between the two pets: ticking them in turn
  // drained whichever one came second, faster than its own clock allowed.
  std::uint16_t stress_acc_ms = 0;
  // Persisted carry for the per-minute sleep recovery pulse (energy and HP).
  std::uint16_t sleep_recovery_acc_ms = 0;
  // True while sleep must be held outside the scheduled window: player lights-out
  // or energy-exhaustion rest. Without it the first daytime tick wakes the pet.
  bool manual_sleep = false;
  // Clock reading at the moment the egg hatched, so the record screen can say how old
  // the pet really is instead of printing a placeholder.
  std::uint32_t hatched_clock_seconds = 0;
  // Skill uses left before the pet has to rest. The owner's rule: 5 at Child, then
  // 10, 15, 20 by stage, refilled by sleeping.
  std::uint8_t skill_charges = 0;
  // Battle bookkeeping. The franchise keeps the win ratio for the pet's whole
  // life and resets only "your number of Battles for Evolution", so the
  // lifetime totals in `battles`/`wins` and the per-stage count below are
  // deliberately separate fields.
  std::uint32_t battles_for_evolution = 0;
  // Rolling window of the last 15 battle results, newest in bit 0, plus how
  // many entries are valid. An independent faithful DM20 implementation
  // (Digiflip) gates its Stage V on exactly this window rather than on a
  // lifetime ratio, and 12 of 15 is the same 80% the Digivice guide quotes.
  std::uint16_t battle_history = 0;
  std::uint8_t battle_history_count = 0;
  std::uint32_t rng_state = 0x2545F491u;
  // A win-ratio gate rolls its chance once per stage, not once per tick;
  // otherwise a 40% chance would become a certainty within milliseconds.
  bool evolution_rolled = false;
  bool injured = false;
  bool injury_condition_awarded = false;
  std::uint32_t hp = 100;
  std::uint32_t energy = 100;
  // Hunger is 0..100 fullness; Strength remains a four-heart meter.
  // Food restores its item-table fullness points. Legacy name retained for now.
  std::uint8_t hunger_hearts = 100;
  std::uint8_t strength_hearts = 4;
  bool hunger_call = false;     // call light lit for hunger
  bool strength_call = false;   // call light lit for strength
  std::uint32_t hunger_timer_ms = 0;
  std::uint32_t hunger_full_pause_ms = 0;
  // Time spent as an egg; the hatch clock runs only while the pet is an egg.
  std::uint32_t egg_timer_ms = 0;
  // Wall clock in seconds since midnight, advanced by the same tick as everything
  // else. There is no RTC/NTP on this build yet, so it starts at 08:00 on a fresh
  // save and is persisted afterwards.
  std::uint32_t clock_seconds = 8u * 3600u;   // boots at 08:00
  // Fraction of a second carried between ticks. Without it `dt_ms / 1000` was zero
  // for every frame-sized tick, so the wall clock never advanced on the device and
  // the whole day/night cycle stood still.
  std::uint16_t clock_remainder_ms = 0;
  // Deprecated legacy fields retained in the save layout; sleep has no schedule.
  bool bedtime_called = false;
  std::uint32_t bedtime_wait_ms = 0;
  std::uint32_t bedtime_day = 0xFFFFFFFFu;  // "never"; day 0 is a real day
  std::uint16_t sleep_disturbances = 0;
  // Feeds given to a pet that was not hungry. Digital Monster Color is the only
  // product that gates branches on it, and it is a per-form counter like the
  // others: it resets on evolution.
  std::uint8_t overfeed = 0;
  // Ticker for the floating "Z" while asleep: the pet itself does not move.
  std::uint32_t sleep_z_ms = 0;
  // Death tracking: consecutive injury time and per-form empty-hunger events.
  // starving_ms is retained for save compatibility/diagnostics; Pendulum Color
  // starvation death is based on 20 empty-meter events, not elapsed hours.
  std::uint32_t starving_ms = 0;
  std::uint32_t injured_ms = 0;
  std::uint8_t hunger_empty_count = 0;
  std::uint32_t strength_timer_ms = 0;
  std::uint32_t hunger_call_ms = 0;
  std::uint32_t strength_call_ms = 0;
  // Mood (the save's `bond`). It gates evolution: the pet must be at or above
  // kMoodEvolveMin to change form, and the counter resets with the new form, so it has
  // to be earned again instead of paid once. Feeding and training raise it; waking hours
  // and care mistakes lower it (owner decision 2026-12-03).
  std::uint32_t bond = 0;
  std::uint32_t bond_decay_ms = 0;   // awake-time accumulator for the decay
  std::uint32_t bond_mistake_seen = 0;  // mistakes already charged against Mood
  bool paused = false;
  bool sleeping = false;
  std::uint32_t home_ticks = 0;
  // Awake-time remainder toward the next passive energy loss; persisted so a
  // power cycle or switching screens does not reset the one-minute interval.
  std::uint32_t energy_decay_ms = 0;
  // Awake-time grace before passive energy loss after full recovery.
  // Battle and training costs are charged independently.
  std::uint32_t energy_full_pause_ms = 0;
  std::uint8_t home_frame = 0;
  // Home walk: horizontal position in thousandths of a device pixel so the
  // idle walk can move slower than one pixel per tick. `pet_dir` is +1 right,
  // -1 left; the original keeps the sprite unflipped, which makes it look like
  // it walks backwards, so the reconstruction mirrors it on leftward travel.
  std::int32_t pet_left_milli = 80 * 1000;
  std::int8_t pet_dir = 1;
  // Name of the current Mode form after a Mode Change, or null for the base form.
  const char* mode_form = nullptr;
  // Version slots opened by battling another device version (bit 0 = slot 6).
  std::uint8_t slots_unlocked = 0;
  // A traited egg belongs to the Digitama it was granted for, not to the pet: the
  // canon says the bonus raises "the Digimon that hatches from it", so the trait is
  // stored as an egg id plus its value and is spent when that egg is chosen.
  bool traited_egg_pending = false;
  std::uint8_t traited_egg_id = 0xFF;
  std::uint16_t traited_egg_bonus = 0;
  // Injuries taken in the current form; the death rule counts these.
  std::uint16_t injuries = 0;
  // Power the pet keeps from a traited egg for its whole life.
  std::uint16_t trait_power = 0;
  // Digitama selected at the start of this lineage, or 0xFF when unknown.
  std::uint8_t origin_egg_id = 0xFF;
  // Live battle session. Kept as plain numbers so LocalState stays copyable and
  // the generated stats table is only consulted when a battle starts.
  bool battle_active = false;
  // Captured at battle start; current HP is overwritten during the fight.
  bool battle_started_below_half_hp = false;
  std::uint16_t battle_player_hp = 0;
  std::uint16_t battle_enemy_hp = 0;
  std::uint16_t battle_enemy_power = 0;
  std::uint8_t battle_enemy_attr = 3;   // Free
  // Set by the online path before a fight and cleared once it starts: the
  // opponent is then a real second pet instead of a random same-stage CPU.
  const char* battle_forced_enemy = nullptr;
  // True while the current fight counts as a link battle (another device/pet).
  bool battle_is_link = false;
  std::uint16_t link_battles = 0;
  // Lifetime online outcomes. The older link_battles counter predates W/L
  // tracking and remains the authoritative lifetime match count.
  std::uint16_t link_wins = 0;
  std::uint16_t link_losses = 0;
  // Battles against a real person in the CURRENT FORM. The lifetime count above
  // opens the version slots permanently; the evolution rule that replaced quest
  // mode ("20+ battles with a human") is per-form, so it needs its own counter that
  // resets with mistakes and trainings.
  std::uint16_t link_battles_form = 0;
  std::uint16_t battle_exchanges = 0;
  const char* battle_enemy_name = nullptr;
  const char* battle_player_name = nullptr;
  // Cosmetic walk RNG is independent of rng_state: stopping must not alter
  // battle/evolution rolls. The device seeds this from hardware on boot.
  std::uint32_t pet_walk_rng = 0x8D1B92A5u;
  // [OUR IMPROVEMENT] Random long rests along the walk, short pauses at each
  // edge, plus a one-pixel step bob and idle breathing.
  std::uint32_t pet_pause_ms = 0;
  std::uint32_t pet_anim_ms = 0;
  std::int8_t pet_hop = 0;
  // [OUR IMPROVEMENT] Blink timing. The original never blinks.
  bool pet_blinking = false;
  std::uint32_t pet_blink_wait_ms = 2400;
  std::uint32_t pet_blink_ms = 0;
};

constexpr const char* kMenuItems[] = {
    "Care", "Status", "Training", "Battle", "Bag", "Shop", "Registry", "Settings", "Wi-Fi",
};

// Recovered from the original app: the Home strip has seven caption entries,
// read from the pointer table at image 0x3c135ccc. Their slots are the icon
// frames 0,1,2,3,5,6,7, i.e. the eighth embedded frame is not on Home.
constexpr const char* kHomeLabels[] = {
    "STATUS", "FOOD / MED", "TRAIN", "BATTLE", "SLEEP", "DATABASE", "SYSTEM",
};
constexpr std::size_t home_label_count() { return sizeof(kHomeLabels) / sizeof(kHomeLabels[0]); }

constexpr ArenaDefinition kLocalArenas[] = {
    {"forest", "Digital Forest", "/DigiADV/battlefields/000_forest.dhb"},
    {"arena", "Digital Arena", "/DigiADV/battlefields/001_arena.dhb"},
    {"grid", "Digital Grid", "/DigiADV/battlefields/002_digital_grid.dhb"},
    {"forest-night", "Night Forest", "/DigiADV/battlefields/003_digital_forest.dhb"},
};

constexpr std::size_t menu_count() { return sizeof(kMenuItems) / sizeof(kMenuItems[0]); }
constexpr std::size_t arena_count() { return sizeof(kLocalArenas) / sizeof(kLocalArenas[0]); }

// Win-ratio gating, canonical to the franchise but never present in the device
// table, which has no battle column at all. Both reference models are kept
// because their tiers genuinely differ; the faithful profile uses None.
enum class WinRatioModel {
  None,                // device table: no battle requirement
  Digivice,            // 80% -> 100%, 70% -> 70%, 40% -> 40%, below 40% never
  DigitalMonsterColor, // 80% -> 100%, 60% -> 50%, 40% -> 25%, below 40% never
  Dm20Window,          // last-15 window: >=12 wins certain, 6..11 ramps 10%..60%
};

// Count of wins inside the last-15 window.
std::uint8_t recent_victories(const LocalState& state);
// DM20 ramp in permille: fewer than 6 wins cannot evolve, 12 or more always can,
// and each win from 6 to 11 adds 10 percentage points.
std::uint32_t dm20_stage_v_chance_permille(std::uint8_t victories);

std::uint32_t win_ratio_permille(const LocalState& state);
std::uint32_t evolution_chance_permille(std::uint32_t ratio, WinRatioModel model);
// The Digivice guide states "Stage V requires battling to reach", so only the
// 4 -> 5 gate carries a battle requirement. The guide gives no count, so the
// DMC rule of battling "at least 15 times in its current form" is adopted as
// the baseline by owner decision (2026-11-17). "In its current form" maps
// exactly onto battles_for_evolution, which is per-stage and resets on
// evolution. Further conditions may be added later, so battle requirements stay
// behind a single policy function rather than being inlined at the call site.
constexpr std::uint16_t kPerfectStageBattles = 15;
std::uint16_t evolution_min_battles(std::uint32_t stage, WinRatioModel model);
void record_battle(LocalState& state, bool won);
std::uint32_t next_random(LocalState& state);

// Mode Change: a device action, not a raised-state gate. The canon lists it with
// no counters, no time and no battles, and the target is a Super Ultimate form.
// The rule table is generated from the database (digiadv_mode_changes.h) and
// passed in, so the model never hardcodes species names.
struct ModeChangeRule {
  const char* from;
  const char* to;
  std::uint8_t from_stage;
  std::uint8_t to_stage;
};

// Applies a Mode Change for `species` if the table has a rule for it.
// Returns false and changes nothing when the species has no such form.
// Gate counters are deliberately untouched: a mode change is instant and must
// not reset the stage clock, trainings, proficiency or mistakes.
// Gate table accessors, so the help screen can print the device's own numbers
// instead of a hand-copied list.
struct GateInfo {
  std::uint32_t seconds;
  std::uint16_t trainings;
  std::uint16_t proficiency;
  std::uint16_t mistake_cap;   // 65535 = no limit
};
GateInfo gate_info(std::uint32_t stage);
// True when this form has no recorded evolution into the next stage, so it has no
// timed gate at all: no stage clock, no requirements, and no neglect death built on
// that clock. A Jogress does not count as an evolution here — it is a device action
// that needs a partner, not a dwell time.
bool form_is_final(const LocalState& state);
// Stress value at which the stage clock stops ("压力<%u" in the original help).
std::uint32_t stress_gate_limit();

// True when this species has a Mode form, so the UI can offer the action.
bool has_mode_change(const char* species);

bool apply_mode_change(LocalState& state, const char* species,
                       const ModeChangeRule* rules, std::size_t count);

// ---------------------------------------------------------------------------
// Eggs, trait and version slots (rules recovered from the humulos FAQ)
// ---------------------------------------------------------------------------
enum class EggProduct {
  DigitalMonsterColor,  // death at Stage V+ -> 30% chance, hatch power bonus
  PendulumColor,        // death with three conditions, no random roll
};

struct EggConfig {
  std::uint8_t min_stage = 4;              // owner-adjusted Pendulum eligibility: Stage IV+
  std::uint32_t pendulum_min_win_permille = 600;  // "Win Ratio is 60% or higher"
  std::uint32_t trait_hours = 48;          // "at least 48 hours in its current form"
};

// What the pet looked like when it died.
struct EggContext {
  std::uint8_t stage = 0;
  bool stage_four_failed_to_evolve = false;
  bool stage_five_failed_to_evolve = false;
  std::uint32_t hours_in_current_form = 0;
  std::uint32_t win_ratio_permille = 0;
};

// Power bonus a traited egg grants. Digital Monster Color publishes the table, and
// the value keys off the DYING pet's stage: "5, 8, 15 and 25 for Stages III, IV, V and
// VI respectively". It is a fixed value per egg, never an addition to an older trait.
std::uint16_t traited_power_bonus(std::uint8_t dying_stage);

// Decides whether the death produced a traited egg.
// DMC rolls its 30%; Pendulum is deterministic and needs all three conditions.
bool traited_egg_awarded(LocalState& state, const EggContext& context,
                         EggProduct product, const EggConfig& config = EggConfig{});

// Version slots: 6 and 7 are opened by battling a DIFFERENT device version.
// Bit 0 covers slot 6, bit 1 covers slot 7.
bool slot_unlocked(const LocalState& state, std::uint8_t slot);
void unlock_slot(LocalState& state, std::uint8_t slot);
// Single place that answers "may this requirement be used with the current slots".
bool slot_requirement_satisfied(const LocalState& state, bool needs_slot,
                                std::uint8_t slot);

// A link battle opens the version slots. The FAQ unlocks the slot by "battling
// with any version of the Pendulum Color other than your own", and the win/loss
// does not matter. Owner decision (2026-11-18): the trigger is simply an online
// battle. Because our build is not tied to one cartridge version, both slots open
// on the first link battle.
void record_link_battle(LocalState& state);
void record_link_result(LocalState& state, bool won);

// Rolls the injury for a finished fight and applies every consequence in one
// place: the injured flag, the exposure clock, and the per-form injury count that
// the death rule reads. `canon_chance_pct` is the published percentage (25 after a
// win, 50 after a loss); the owner's halved rate is applied inside, so every path
// that ends a fight has to go through here instead of rolling its own dice. Returns
// true when the pet was injured.
bool apply_battle_injury(LocalState& state, std::uint8_t canon_chance_pct);

// ---------------------------------------------------------------------------
// Jogress: a second Digimon is required, not a raised state
// ---------------------------------------------------------------------------
// Attributes use the same ids as the battle forms: 0 Vaccine, 1 Virus, 2 Data,
// 3 Free. The rule table is generated (digiadv_jogress.h) and passed in, so the
// model never hardcodes species names.
struct JogressRule {
  const char* from;
  const char* to;
  std::uint8_t kind;        // 0 attribute requirement, 1 named partner
  std::uint8_t attributes;  // mask: 1 Vaccine, 2 Virus, 4 Data, 8 Free
  std::uint8_t stage;       // required partner stage (kind 0)
  const char* partner;      // required partner name (kind 1)
  // Which eggs this fusion exists on, one bit per egg id from egg_name_at()
  // (Ver.1..Toho Braves). 0 means the route is not egg-bound. The published charts
  // differ per version — Greymon fuses into Cyberdramon and Big Mamemon on the Metal
  // Empire egg and into Asuramon and Metal Mamemon on Virus Busters — so a fusion is
  // only offered to a pet that hatched from an egg the route exists on.
  std::uint16_t eggs;
};

// Bit for one egg id, or 0 for an id outside the table.
std::uint16_t egg_mask_for(std::uint8_t egg_id);

// True when the rule may be used by a pet from an egg in `egg_mask`.
bool jogress_egg_allows(const JogressRule& rule, std::uint16_t egg_mask);

// Attribute id (0..3) to the mask bit used by the rules.
std::uint8_t attribute_mask_bit(std::uint8_t attribute);

// True when a partner with this attribute/stage/name satisfies the rule.
bool jogress_partner_matches(const JogressRule& rule, std::uint8_t partner_attribute,
                             std::uint8_t partner_stage, const char* partner_name);

// Finds the rule that takes `self` to `to` with this partner, or null.
const JogressRule* find_jogress(const char* self, const char* to,
                                std::uint8_t partner_attribute,
                                std::uint8_t partner_stage, const char* partner_name,
                                const JogressRule* rules, std::size_t count,
                                std::uint16_t egg_mask = 0xFFFFu);

// Finds any Jogress rule starting at `self` that the partner satisfies. The
// caller reads rule->to and looks up its stage. Null when nothing matches.
const JogressRule* find_jogress_any(const char* self, std::uint8_t partner_attribute,
                                    std::uint8_t partner_stage, const char* partner_name,
                                    const JogressRule* rules, std::size_t count,
                                    std::uint16_t egg_mask = 0xFFFFu);

// Sets the species and, when the stats table knows it, the stage it belongs to.
// Returns false for an unknown name.
bool set_species(LocalState& state, const char* name);

// Jogress against a real second pet, which is how the products do it: the partner
// is a Digimon in its own slot with its own stage and attribute, not a fixed name.
bool jogress_with_partner(LocalState& self, const LocalState& partner, const char* to,
                          std::uint8_t target_stage, const JogressRule* rules,
                          std::size_t count, std::uint16_t egg_mask = 0xFFFFu);

// Applies a Jogress: advances the species and stage like an evolution, and keeps
// the gate counters untouched because a Jogress is not a raised stage.
bool apply_jogress(LocalState& state, const char* self, const char* to,
                   std::uint8_t target_stage, std::uint8_t partner_attribute,
                   std::uint8_t partner_stage, const char* partner_name,
                   const JogressRule* rules, std::size_t count,
                   std::uint16_t egg_mask = 0xFFFFu);

// ---------------------------------------------------------------------------
// Needs: hunger/strength decay and the call light
// ---------------------------------------------------------------------------
// A zero hunger interval resolves from the species' DMC card, then falls back
// to the median published for that species' stage (generated table).
// The 10-minute grace period is the documented time before a call becomes a mistake.
struct NeedsConfig {
  std::uint32_t hunger_interval_ms = 0;
  std::uint32_t call_grace_ms = 10u * 60u * 1000u;
  std::uint8_t hearts = 4;
};

// Decays hunger and strength, raises call lights, and books care mistakes. All
// need decay and call timers pause during player-controlled sleep.
void tick_needs(LocalState& state, std::uint32_t dt_ms,
                const NeedsConfig& config = NeedsConfig{});

// True when either call light is lit (what the UI should show).
bool needs_calling(const LocalState& state);

// ---------------------------------------------------------------------------
// Shop and items
// ---------------------------------------------------------------------------
// The catalogue includes five original shop records and the owner-priced medicine.
// prices, stack limits and effects. Buying spends DP; using applies the effect.
bool shop_buy(LocalState& state, std::size_t index, std::uint8_t quantity = 1);
bool use_item(LocalState& state, std::size_t index);
// Convert an item's 0..100 fullness value to the number of whole hearts restored
// on the four-heart food meter (minimum one for any nonzero fullness).
std::uint8_t fullness_to_hearts(std::uint8_t fullness);

// --- death, egg, hatch ------------------------------------------------------
// "Getting injured N times in one form" is the death cause we can already track:
// 12 injuries through Stage III; from Stage IV onward, 20 for either device.
std::uint8_t injury_death_limit(EggProduct product, std::uint8_t stage);

// Death rules from the Pendulum Color guide. Sickness is not modelled yet, so
// sickness-based causes are deliberately absent rather than approximated.
struct DeathConfig {
  std::uint32_t starve_ms = 12u * 3600u * 1000u;   // legacy; not a death threshold
  std::uint32_t injured_ms = 6u * 3600u * 1000u;   // "injured for 6 consecutive hours"
  // The canon describes prolonged injury but does not specify when condition worsens.
  // Use one hour, before the six-hour untreated-injury death limit.
  // How long a pet must stay injured before the injury itself costs a Condition
  // heart. The mechanic is intentional; the tick it is measured with is clamped so a
  // stalled frame cannot complete it instantly.
  std::uint32_t injury_condition_ms = 1u * 3600u * 1000u;
  std::uint32_t neglect_hours_ms = 0;              // 0 = no opinion
  std::uint8_t neglect_mistakes = 5;               // "5 or more Care Mistakes"
};

// Which rule fired, for the UI and the tests.
enum class DeathCause { None, Injuries, StarvationCount, InjuredTooLong, Neglect };

// Advances the death clocks that need time (starvation, injury). Call it from the
// same tick as the needs; `check_death` alone cannot know durations.
void tick_death_clock(LocalState& state, std::uint32_t dt_ms,
                      const DeathConfig& config = DeathConfig{});

DeathCause death_cause(const LocalState& state, EggProduct product,
                       const DeathConfig& config = DeathConfig{},
                       WinRatioModel model = WinRatioModel::Digivice);

// True when the pet should die right now.
bool check_death(const LocalState& state, EggProduct product,
                 const DeathConfig& config = DeathConfig{});

// Kills the pet: rolls the traited egg, resets it to an egg and keeps the bonus.
// The bonus is decided here because the FAQ ties the amount to the DYING
// Digimon's stage (5/8/15/25 for III/IV/V/VI) — a freshly hatched one is only
// Stage I/II and has no entry in that table.
void dye_and_reset(LocalState& state, EggProduct product, const EggConfig& config = EggConfig{});

// Hatches the egg into `to_stage`, applying the pending trait bonus once.
void hatch_egg(LocalState& state, std::uint8_t to_stage);

// Total power bonus the pet carries from its egg (added to battle power).
std::uint16_t bonus_power(const LocalState& state);

// Owner-selected pacing: hatch after 10 minutes. This is not a measured device value.
struct HatchConfig {
  std::uint32_t hatch_ms = 10u * 60u * 1000u;
};

// Accumulates time while the pet is an egg and hatches it into `hatch_species`.
// Returns true on the transition.
// Skill charges a form can spend before it must rest. 5 from Child upward, then
// +5 per stage; forms below Child cannot fight and get none.
std::uint8_t skill_charges_max(std::uint8_t stage);

// The six battle stats, in the display order recovered from the device:
// 0 LIFE, 1 MELEE ATK, 2 MELEE DEF, 3 RANGED ATK, 4 RANGED DEF, 5 SPEED.
// A form's stats are seeded from its power when the species changes, and training
// raises them from there.
void seed_battle_stats(LocalState& state);

// What a training pool is worth in stat points. The settlement pays one pool point per
// session at most five and banks at most three stat points for it, so the honest
// conversion is 3/5 of the pool. Used by the repair tool and by the accounting check,
// never to silently rewrite a pet's stats: the EV reset item exists exactly to zero the
// pools while keeping what was already earned.
std::uint8_t stat_gain_for_pool(std::uint8_t pool);

bool tick_hatch(LocalState& state, std::uint32_t dt_ms, const char* hatch_species,
                const HatchConfig& config = HatchConfig{});

// --- player-controlled sleep ------------------------------------------------
// Advances the age clock and recovers a sleeping pet. Sleep is freely started by
// the player and ends when energy and HP are full; `grace_ms` is a legacy argument.
void tick_sleep(LocalState& state, std::uint32_t dt_ms,
                std::uint32_t grace_ms = 60u * 60u * 1000u);
// Waking before full recovery counts as a sleep disturbance, never a care mistake.
bool disturb_sleep(LocalState& state);

// --- save/load --------------------------------------------------------------
// Fixed little-endian layout so a save can be tested on the host and stored in
// NVS without depending on the struct in memory. Pointers are not stored: the
// species name travels as a fixed 24-byte field.
constexpr std::size_t kSaveSize = 217;
constexpr std::uint16_t kSaveVersion = 27;

std::size_t serialize_state(const LocalState& state, std::uint8_t* buffer,
                            std::size_t size);
bool deserialize_state(LocalState& state, const std::uint8_t* buffer, std::size_t size);

const char* screen_title(LocalScreen screen);
const char* stage_name(std::uint32_t stage);
void move_menu(LocalState& state, int delta);
void select_menu(LocalState& state);
void move_home_icon(LocalState& state, int delta);
void select_home_icon(LocalState& state);
// Lights toggle from the home strip. Sleeps the pet, or wakes it without counting
// a disturbance — that counter is for waking it by feeding, training or battling.
void toggle_sleep(LocalState& state);
// The form this pet evolves into when its gate is satisfied, or nullptr when no
// branch's conditions hold. Branches are the recovered evolution edges; the most
// specific matching branch wins and an unconditional edge is the fallback.
// --- eggs -----------------------------------------------------------------
//
// Sixteen Digitama live in the database, each leading to its own Baby I. The
// player chooses one instead of being handed a fixed starter.
// Condition and Effort hearts, as the owner defined them:
//   Condition = one heart per care mistake, plus one after a loss entered below
//               50% HP, in the current form; capped at 4;
//   Effort    = one heart per ten trainings or battles in the current form, capped
//               at 4.
// Condition is derived from its persisted per-form counters; Effort is derived from
// the form's persisted training/battle counters.
// Mood required for any evolution (owner decision 2026-12-03). It is a gate on the
// transition, not on a single branch, so it applies to every form alike.
constexpr std::uint8_t kMoodEvolveMin = 91;
// The gate applies from this stage on. The first gates are 30 and 60 minutes long, and
// no amount of normal feeding fills 91 points inside an hour; the twelve-hour gate and
// the two-day ones are where a keeper actually has time to build the bond.
constexpr std::uint8_t kMoodGateFromStage = 3;
// Mood decays one point per this many awake hours. Tuned against a normal played pet:
// feeding only when the meter is low cannot outrun a faster drip, and the gate would
// never open for a player who actually looks after the pet.
constexpr std::uint32_t kMoodDecayPeriodMs = 1u * 3600u * 1000u;
constexpr std::uint8_t kMoodDecayPerPeriod = 1;
// What the things that cost the pet something are worth in Mood. Both are deliberate
// play, and both are capped by energy, so they cannot be repeated for free.
constexpr std::uint8_t kMoodPerTrainingRun = 2;
constexpr std::uint8_t kMoodPerWonBattle = 2;
// A new care mistake costs this much Mood: neglecting the pet is what erodes it.
constexpr std::uint8_t kMoodMistakePenalty = 5;
// Mood carried into the next form. The counter resets so it must be earned again, but a
// pet that was well cared for does not start from nothing every evolution.
constexpr std::uint8_t kMoodCarryAfterEvolution = 50;

// True while a sleep could restore something. The sleep action refuses otherwise,
// because such a pet would wake on the very next tick.
bool can_sleep(const LocalState& state);

std::uint8_t condition_hearts(const LocalState& state);
std::uint8_t effort_hearts(const LocalState& state);

std::size_t egg_count();
const char* egg_name_at(std::size_t index);
// The Digitama a species descends from, found by walking the evolution table forward
// from each egg. Returns 0xFF when the species is not on any egg's line. Used when a
// save has no recorded lineage (origin_egg_id == 0xFF) so the death screen, the trait
// and the picker still name the right egg instead of the generic one.
std::uint8_t egg_id_for_species(const char* species);
// The Baby I that hatches out of this Digitama, from the evolution graph.
const char* egg_hatch_target(const char* egg_name);
bool is_egg_species(const char* name);
// Places the chosen Digitama in the state; the hatch clock restarts.
bool choose_egg(LocalState& state, const char* egg_name);

// The branch this form takes. `roll` decides between equally good routes: 0 keeps the
// first (what the card previews), and the evolution tick passes a real roll so two
// condition-less branches of the same source both happen instead of the first forever.
const char* next_species_for(const LocalState& state, std::uint32_t roll = 0);

// Fallback line used when a form has no scraped branch into the next stage. Without it a
// pet that hatched into an unlisted form satisfies its gate and waits forever, which reads
// as "does not evolve". The app installs its own canonical seven-form line here.
void set_evolution_fallback(const char* const* names, std::size_t count);

// Edge-level check, exported so the conditions of EVERY branch can be exercised
// directly instead of only through whichever branch happens to win. Returns false
// for an edge that does not exist, and always false for a rule the model marks as
// blocked (a requirement it cannot evaluate).
bool evolution_rule_matches(const LocalState& state, const char* from, const char* to);
// Same check for one concrete row: a branch published as alternatives has several
// rows for the same pair, and only the caller knows which one it means.
bool evolution_rule_matches(const LocalState& state, const EvolutionRule& rule);
bool evolution_rule_is_blocked(const char* from, const char* to);
bool evolution_requires_jogress(const char* from, const char* to);
// True for a table row that only lists a Jogress route. Those rows live in the same
// table so the EVOLUTION card can print the fusion, but the stage clock must never take
// them: the requirement is a partner. Judged per row, because Garurumon -> Metal Mamemon
// is a plain evolution on Ver.2 and a fusion on Virus Busters.
bool evolution_is_jogress_row(std::uint16_t flags);
// Which Digitama a branch belongs to, as a mask of egg ids: 0 unbound, 0x001F the
// Ver.1-5 family, 0x7FE0 the whole Pendulum family, or any set of single versions.
// Exported so the card can name the Digitama and say whether the pet has it.
bool evolution_egg_allows(std::uint16_t eggs, std::uint8_t origin_egg_id);
// True for a row that belongs to another device line (a humulos Vital Bracelet card),
// encoded as egg bit 15 with no Digitama bit. Such a row is published so the record
// exists, but no pet can take it and the card must not offer it as a branch.
bool evolution_egg_is_other_device(std::uint16_t eggs);
// Human label for that scope: a family name, or the name of the one exact egg.
const char* evolution_egg_label(std::uint16_t eggs);

void tick_home(LocalState& state, std::uint32_t dt_ms,
               std::int32_t walk_min_milli = 8 * 1000,
               std::int32_t walk_max_milli = 184 * 1000);
void tick_evolution(LocalState& state, std::uint32_t dt_ms,
                    WinRatioModel model = WinRatioModel::None,
                    std::uint16_t min_battles = 0);
void go_back(LocalState& state);
void move_digimon(LocalState& state, int delta, std::size_t count);
void move_arena(LocalState& state, int delta);
void advance_local_battle(LocalState& state);
void feed(LocalState& state);
// One care action on the Care screen: food cells 0..2, medicine cells 3..5.
// Extracted so the same action can be applied to a second pet in one go.
void care_action(LocalState& state);
void train(LocalState& state);
void move_cursor(LocalState& state, int delta, std::size_t count);
void move_care_item(LocalState& state, int delta);
void move_bag_item(LocalState& state, int delta);
// Same, but bounded by an explicit count (the catalogue size).
void move_bag_item_count(LocalState& state, int delta, std::size_t count);
void move_registry(LocalState& state, int delta, std::size_t count);
void open_catalog(LocalState& state);
void move_catalog(LocalState& state, int delta);
void page_catalog(LocalState& state, int delta);
void select_current(LocalState& state);
void page_status(LocalState& state, int delta);
void page_training(LocalState& state, int delta);
void page_battle(LocalState& state, int delta);
void training_begin(LocalState& state);
void training_action(LocalState& state, std::uint32_t now_ms);
void training_release(LocalState& state, std::uint32_t now_ms);
void training_update(LocalState& state, std::uint32_t dt_ms);
void training_move(LocalState& state, int delta);
void battle_action(LocalState& state, BattleCommand command = BattleCommand::Melee);

// Chooses the opponent's command for one exchange (weighted: melee most often).
BattleCommand battle_enemy_command(LocalState& state);

} // namespace digiadv
