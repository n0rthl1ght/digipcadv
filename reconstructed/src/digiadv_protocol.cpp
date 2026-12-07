#include "digiadv_protocol.h"

namespace digiadv {

bool apply_event(BattleState& state, ArenaEvent event) {
  switch (event) {
    case ArenaEvent::EnterLobby: state = BattleState::Lobby; return true;
    case ArenaEvent::SnapshotSubmitted: state = BattleState::WaitingSnapshots; return true;
    case ArenaEvent::SnapshotsConfirmed:
    case ArenaEvent::BattleStarted: state = BattleState::InBattle; return true;
    case ArenaEvent::BattleFinished: state = BattleState::BattleFinished; return true;
    case ArenaEvent::ReplayRequested: state = BattleState::FetchingReplay; return true;
    case ArenaEvent::ReplayReady: state = BattleState::ReplayReady; return true;
    case ArenaEvent::RecoveryRequired: state = BattleState::Error; return true;
    case ArenaEvent::RecoveryInvalid:
    case ArenaEvent::RewardRecoveryProtected: state = BattleState::Error; return false;
  }
  return false;
}

bool validate_arena_operation(const ArenaOperation& op, std::string* reason) {
  auto fail = [&](const char* text) { if (reason) *reason = text; return false; };
  if (op.schema.empty()) return fail("missing schema");
  if (op.contract.empty()) return fail("missing contract");
  if (op.owner.empty()) return fail("missing owner");
  if (op.rules.empty()) return fail("missing rules");
  if (op.path.empty()) return fail("missing path");
  if (op.post && op.body.empty()) return fail("POST body is empty");
  return true;
}

} // namespace digiadv
