#pragma once

#include "digiadv_model.h"
#include <string>
#include <string_view>

namespace digiadv {

struct ApiRoutes {
  static constexpr std::string_view device_me = "/api/v1/devices/me";
  static constexpr std::string_view device_register = "/api/v1/devices/register";
  static constexpr std::string_view rooms = "/api/v1/rooms";
  static constexpr std::string_view room_join = "/api/v1/rooms/join";
  static constexpr std::string_view battle = "/api/v1/battles/%s";
  static constexpr std::string_view replay = "/v1/battles/%s/replay";
  static constexpr std::string_view snapshot = "/v1/battles/%s/snapshot";
  static constexpr std::string_view result = "/v1/battles/%s/result";
  static constexpr std::string_view events = "/v1/battles/%s/events?after=%u&limit=4";
  static constexpr std::string_view action_replay = "/v1/battles/%s/action-replay";
  static constexpr std::string_view auto_profile = "/v1/auto/v4/profiles";
  static constexpr std::string_view auto_bot = "/v1/auto/v4/bot";
  static constexpr std::string_view auto_lobby = "/v1/auto/v4/lobby";
};

enum class ArenaEvent : std::uint8_t {
  EnterLobby, SnapshotSubmitted, SnapshotsConfirmed, BattleStarted,
  BattleFinished, ReplayRequested, ReplayReady, RecoveryRequired,
  RecoveryInvalid, RewardRecoveryProtected,
};

bool apply_event(BattleState& state, ArenaEvent event);

struct ArenaOperation {
  std::string schema, contract, owner, rules, path, body;
  bool post = false;
};

bool validate_arena_operation(const ArenaOperation& op, std::string* reason = nullptr);

} // namespace digiadv
