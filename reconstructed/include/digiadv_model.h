#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace digiadv {

// Reconstructed from the firmware's JSON format strings at 0x3c121c4c,
// 0x3c123cbc and 0x3c1297ae. Names are semantic replacements, not recovered
// original symbols.
struct GrowthState {
  std::uint32_t protocol_version = 2;
  std::uint32_t species_id = 0;
  std::uint32_t evolution_stage = 0;
  std::uint32_t individual_version = 0;
  std::array<std::int32_t, 6> individual_iv{};
  std::uint32_t nature_id = 0;
  std::array<std::uint32_t, 6> ev{};
  std::uint32_t bond = 0;
  std::int32_t mood = 0;
  std::int32_t energy = 0;
  bool sick = false;
  std::uint32_t injury = 0;
  std::uint32_t stress = 0;
  bool sleeping = false;
  std::uint32_t weight_percent = 0;
  std::array<std::uint32_t, 3> equipped_skill_ids{};
  std::uint64_t growth_revision = 0;
};

struct CombatStats {
  std::uint32_t max_hp = 0;
  std::uint32_t melee_attack = 0;
  std::uint32_t melee_defense = 0;
  std::uint32_t ranged_attack = 0;
  std::uint32_t ranged_defense = 0;
  std::uint32_t speed = 0;
};

struct Snapshot {
  std::uint32_t snapshot_version = 1;
  std::uint32_t species_id = 0;
  std::uint32_t stage = 0;
  std::uint32_t attribute = 0;
  CombatStats stats{};
  std::array<std::uint32_t, 3> skill_bindings{}; // MELEE, RANGED, SPECIAL
  std::string firmware_version;
  std::string species_catalog_version;
  std::string skill_catalog_version;
  std::string asset_manifest_hash;
  std::vector<std::uint32_t> available_species_ids;
};

enum class BattleState : std::uint8_t {
  Offline,
  Lobby,
  WaitingSnapshots,
  InBattle,
  BattleFinished,
  FetchingReplay,
  ReplayReady,
  Error,
};

struct RuntimePaths {
  static constexpr const char* database_index = "/DigiADV/database/index.bin";
  static constexpr const char* species_database = "/DigiADV/database/species.bin";
  static constexpr const char* evolution_database = "/DigiADV/database/evolution.bin";
  static constexpr const char* skills_catalog = "/DigiADV/skills/catalog.bin";
  static constexpr const char* roles_database = "/DigiADV/database/roles.bin";
  static constexpr const char* eggs_database = "/DigiADV/database/eggs.bin";
  static constexpr const char* battle_install = "/DigiADV/database/battle_install.bin";
  static constexpr const char* runtime_root = "/DigiADV/runtime";
  static constexpr const char* action_replay = "/DigiADV/runtime/battle_actions.replay";
  static constexpr const char* snapshot_request = "/DigiADV/runtime/snapshot_request.bin";
};

struct CatalogManifest {
  std::string species_version;
  std::string skills_version;
  std::string asset_hash;
  std::vector<std::uint32_t> species_ids;
};

// Reconstructed from the field inventories at 0x3c1230d7, 0x3c123185 and
// 0x3c124231. The wire serializer is intentionally not included yet.
struct ReplayAction {
  std::uint32_t action_seq = 0;
  std::uint32_t source_event_seq_start = 0;
  std::uint32_t source_event_seq_end = 0;
  std::uint32_t turn_index = 0;
  std::uint8_t actor_slot = 0;
  std::uint8_t target_slot = 0;
  std::uint32_t action_type = 0;
  std::uint32_t skill_id = 0;
  std::uint32_t damage = 0;
  std::uint32_t hp_a_after = 0;
  std::uint32_t hp_b_after = 0;
  bool is_critical = false;
  float attribute_multiplier = 1.0f;
  std::string animation_hint;
};

struct ReplayEnvelope {
  std::uint32_t format_version = 3;
  std::string battle_id;
  std::string rules_hash;
  std::string checksum;
  std::uint32_t total_actions = 0;
  std::uint32_t initial_hp_a = 0;
  std::uint32_t initial_hp_b = 0;
  std::uint32_t final_hp_a = 0;
  std::uint32_t final_hp_b = 0;
  std::vector<ReplayAction> actions;
};

// Pure reconstruction helpers. Serialization and SD/network adapters remain
// separate so the recovered model can be tested on a host before ESP32 build.
bool validate_growth(const GrowthState& state, std::string* reason = nullptr);
Snapshot make_snapshot(const GrowthState& state, const CombatStats& stats,
                       const CatalogManifest& catalog,
                       std::string firmware_version);
std::string runtime_archive_path(const std::string& battle_id);

} // namespace digiadv
