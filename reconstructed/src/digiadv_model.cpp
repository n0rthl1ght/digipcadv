#include "digiadv_model.h"

#include <algorithm>
#include <utility>

namespace digiadv {

bool validate_growth(const GrowthState& s, std::string* reason) {
  auto fail = [&](const char* text) {
    if (reason) *reason = text;
    return false;
  };
  if (s.species_id == 0) return fail("species_id is zero");
  if (s.evolution_stage > 32) return fail("evolution_stage out of range");
  if (s.weight_percent > 100) return fail("weight_percent out of range");
  if (s.mood < -100 || s.mood > 100) return fail("mood out of range");
  if (s.energy < -100 || s.energy > 100) return fail("energy out of range");
  return true;
}

Snapshot make_snapshot(const GrowthState& state, const CombatStats& stats,
                       const CatalogManifest& catalog,
                       std::string firmware_version) {
  Snapshot result;
  result.species_id = state.species_id;
  result.stage = state.evolution_stage;
  result.stats = stats;
  result.skill_bindings = state.equipped_skill_ids;
  result.firmware_version = std::move(firmware_version);
  result.species_catalog_version = catalog.species_version;
  result.skill_catalog_version = catalog.skills_version;
  result.asset_manifest_hash = catalog.asset_hash;
  result.available_species_ids = catalog.species_ids;
  return result;
}

std::string runtime_archive_path(const std::string& battle_id) {
  return std::string(RuntimePaths::runtime_root) + "/" + battle_id + "_archive";
}

} // namespace digiadv
