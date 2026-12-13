#pragma once

#include <cstddef>
#include <cstdint>

#include "digiadv_battle.h"
#include "digiadv_battle_stats.h"

namespace digiadv {

// Link battles between two devices.
//
// The original talked to a matchmaking server (`/v1/matchmaking/...`,
// `/v1/battles/.../confirm-auto`). We deliberately do not: the owner asked for a
// direct ad hoc link for a quick fight with another person, and a
// router/internet path for play at a distance. Both use ONE protocol — this
// file — so the battle behaves identically whichever transport carries it.
//
// Transport-agnostic on purpose: ESP-NOW (short range, no router) and TCP over a
// relay (internet) both just move frames. Nothing here knows about radios.
//
// Why the battle is simulated rather than transmitted: `battle_exchange` is
// deterministic. Both devices run the same canonical battle — host's pet is
// always the "player" side — and only the chosen commands travel. Four bytes
// per exchange instead of a battle replay, and any divergence is caught
// immediately by the rolling state checksum.
//
// The handshake carries the form index, current HP and LIFE. LIFE lets both
// devices derive the same max HP (form base HP + 2 per LIFE point).
//
// The owner asked how to stop a modified build (9999 hp, 999 power) from playing
// online. The answer is structural rather than cryptographic: the handshake sends
// a species index, current HP, and a fingerprint of both the stat table and
// protocol. Both sides derive power, maximum HP, stage and attribute from their
// OWN copy of the generated table.
// Three things follow:
//
//   1. Power and form data remain local; HP is range-checked against the
//      locally derived maximum for the peer's reported LIFE value.
//   2. A peer that edits its stat table fights a different battle, so the rolling
//      checksum diverges on the first exchange and the match is voided. A cheat
//      cannot win; at best it breaks its own connection.
//   3. A build whose table or protocol differs is rejected at the handshake,
//      before any battle starts.
//
// What this does NOT do: stop a modified client from lying to its own screen. No
// protocol can -- the cheater owns that device. It does stop the cheat from
// reaching the other player, which is the part that matters online.

// --- wire format -----------------------------------------------------------
//
//   D L | version | kind | seq(2) | len | payload(len) | crc16(2)
//
// Nine bytes of overhead, so a payload must stay within 241 bytes to fit an
// ESP-NOW frame (250). Every multi-byte value is little endian.
constexpr std::uint8_t kLinkMagic0 = 'D';
constexpr std::uint8_t kLinkMagic1 = 'L';
constexpr std::uint8_t kLinkVersion = 1;
constexpr std::size_t kLinkHeaderBytes = 7;      // magic, version, kind, seq, len
constexpr std::size_t kLinkCrcBytes = 2;
constexpr std::size_t kLinkOverhead = kLinkHeaderBytes + kLinkCrcBytes;
constexpr std::size_t kLinkMaxPayload = 241;     // 250 - overhead
constexpr std::size_t kLinkMaxFrame = kLinkMaxPayload + kLinkOverhead;

enum LinkFrameKind : std::uint8_t {
  kLinkHello = 1,     // host -> broadcast, carries the host snapshot and seed
  kLinkHelloAck = 2,  // guest -> host, carries the guest snapshot
  kLinkTurn = 3,      // both ways, carries one command for an exchange
  kLinkBye = 4,       // host -> guest, final result
  // Relay-only frames. They never reach the other device: the relay consumes the
  // auth frame and answers with a rejection when the token is wrong.
  kLinkAuth = 5,      // client -> relay, proof that this player knows the token
  kLinkRejected = 6,  // relay -> client, the token was not accepted
  kLinkSkipRequest = 7, // timed-out fighter asks the peer to skip its action
  kLinkHeartbeat = 8,  // keep the peer/transport liveness visible while choosing
  kLinkTurnAck = 9,    // acknowledge a received turn so datagram loss is retried
  kLinkByeAck = 10,    // acknowledge the final result
};

constexpr std::uint8_t kLinkActionSkipped = 0xFF;

enum class LinkRole : std::uint8_t { Host = 0, Guest = 1 };

enum class LinkState : std::uint8_t {
  Idle = 0,
  Searching,   // host broadcasts, guest listens
  Handshake,   // snapshots exchanged, waiting for the first exchange
  Battle,
  Done,
  Failed,
};

enum LinkFailReason : std::uint8_t {
  kLinkFailNone = 0,
  kLinkFailTimeout,      // the peer stopped answering
  kLinkFailDesync,       // the two simulations diverged
  kLinkFailBadFrame,     // malformed or foreign frame
  kLinkFailBadSnapshot,  // species the peer named cannot fight
  kLinkFailAborted,      // the local player quit
  kLinkFailBuildMismatch,// the peer runs a different stat table (modified build)
  kLinkFailAuthRejected, // the relay refused the token
  kLinkFailDisconnected,  // transport or peer connection was lost
};

// What each side knows about the other. Form stats are derived from the shared
// generated table; current HP is sent so both sides simulate the same state.
struct LinkSnapshot {
  std::uint16_t form_index = 0;  // index into kBattleForms, identical on both
  std::uint16_t hp = 0;          // current health
  std::uint16_t max_hp = 0;
  std::uint16_t power = 0;       // form power plus the pet's trait, as it fights
  std::uint8_t stage = 0;
  std::uint8_t attribute = 0;
  std::uint8_t life = 0;
  // The peer's trained values, in the status-screen order (LIFE, MEL ATK, MEL DEF,
  // RNG ATK, RNG DEF, SPEED), already carrying the permanent potion bonuses. They
  // travel so both machines can resolve the same exchange: without them each side
  // guessed the other from its form's power, and a trained pet fought a shadow of
  // itself in a link battle.
  std::uint8_t stats[6] = {};
};

// Version 8 uses attributes for hit-rate modifiers instead of damage changes. Bump this whenever
// deterministic battle rules change, so mixed builds fail at handshake.
// 9 sends the trained stats, so both ends resolve damage and hit chance from the same
// numbers. An older build fails the handshake instead of silently fighting a different
// battle.
constexpr std::uint8_t kLinkProtocolVersion = 9;
// form index (2) + current HP (2) + effective power (2) + six trained stats.
constexpr std::size_t kLinkSnapshotBytes = 12;

struct LinkResult {
  bool won = false;
  std::uint8_t exchanges = 0;
  std::uint16_t my_hp_left = 0;
  std::uint16_t peer_hp_left = 0;
  std::uint8_t fail_reason = kLinkFailNone;
};

struct LinkConfig {
  std::uint32_t hello_interval_ms = 400;     // host retry while searching
  std::uint32_t handshake_timeout_ms = 20000;
  std::uint32_t turn_timeout_ms = 10000;     // maximum wait for the peer's action
  std::uint32_t heartbeat_interval_ms = 1000;
  std::uint32_t disconnect_timeout_ms = 5000;
  std::uint8_t max_exchanges = 40;           // canon, matches BattleConfig
  BattleConfig battle{};
};

// The transport only moves bytes. `poll` returns the length of one complete
// frame (or the bytes received so far) and zero when there is nothing to read.
class LinkTransport {
 public:
  virtual ~LinkTransport() = default;
  virtual bool send(const std::uint8_t* data, std::size_t len) = 0;
  virtual std::size_t poll(std::uint8_t* out, std::size_t cap) = 0;
  virtual bool connected() const { return true; }
};

// --- frame encoding (exposed for the transports and for tests) -------------

std::size_t link_encode(std::uint8_t* out, std::size_t cap, LinkFrameKind kind,
                        std::uint16_t seq, const std::uint8_t* payload,
                        std::size_t len);
// Returns the payload length, or 0 when the frame is not ours or is corrupt.
std::size_t link_decode(const std::uint8_t* frame, std::size_t len,
                        LinkFrameKind* kind, std::uint16_t* seq,
                        std::uint8_t* payload, std::size_t cap);

std::uint16_t link_crc16(const std::uint8_t* data, std::size_t len);

// Shared-secret gate for a relay that is reachable from the internet.
//
// A relay anyone can reach is a relay anyone can pair on, so it demands a token
// before it introduces two players. The device sends FNV-1a of the token; the
// relay compares it with its own --token and answers with kLinkRejected when they
// differ.
//
// Honest limitation: this is a password check, not authentication of the peer.
// The hash is constant, so someone who watches the traffic once can replay it.
// It keeps strangers out and costs nothing; it does not resist a determined
// attacker. Real signatures would need a key on the device, which is readable by
// anyone who has the device.
std::uint32_t link_token_hash(const char* token);

void link_snapshot_encode(const LinkSnapshot& snapshot, std::uint8_t* out);
bool link_snapshot_decode(const std::uint8_t* in, std::size_t len,
                          LinkSnapshot* snapshot);

// --- session ---------------------------------------------------------------

struct LinkSession {
  LinkState state = LinkState::Idle;
  LinkRole role = LinkRole::Host;
  LinkConfig config{};

  LinkSnapshot mine{};
  LinkSnapshot peer{};
  bool peer_known = false;

  std::uint32_t seed = 0;
  std::uint32_t my_build = 0;     // fingerprint of our own stat table
  std::uint32_t peer_build = 0;   // claimed by the peer; must match ours
  std::uint16_t seq_out = 0;
  std::uint16_t seq_in = 0;

  std::uint32_t last_send_ms = 0;
  std::uint32_t last_peer_ms = 0;
  std::uint32_t last_heartbeat_ms = 0;
  std::uint32_t started_ms = 0;

  Battle battle{};
  const BattleForm* my_form = nullptr;
  const BattleForm* peer_form = nullptr;

  std::uint8_t exchange_no = 0;      // next exchange to resolve
  BattleCommand my_action = BattleCommand::Melee;
  BattleCommand peer_action = BattleCommand::Melee;
  bool my_action_ready = false;
  bool peer_action_ready = false;
  bool skip_request_pending = false;
  std::uint32_t skip_request_started_ms = 0;
  std::uint32_t skip_request_last_send_ms = 0;
  bool skip_reply_cached = false;
  std::uint8_t skip_reply_exchange = 0;
  std::uint16_t skip_reply_checksum = 0;
  std::uint16_t peer_checksum = 0;

  bool last_action_sent = false;
  bool my_action_acked = false;
  std::uint32_t last_action_sent_ms = 0;
  std::uint8_t last_resolved_exchange = 0xFF;
  std::uint16_t last_resolved_checksum = 0;
  std::uint32_t completion_started_ms = 0;
  std::uint32_t completion_last_send_ms = 0;
  bool completion_acknowledged = false;
  std::uint8_t host_combo = 0;
  std::uint8_t guest_combo = 0;
  LinkResult result{};
};

// Starts a session. `mine` describes the local pet; index/name consistency is
// the caller's job (use link_snapshot_for()).
void link_start(LinkSession& session, LinkRole role, const LinkSnapshot& mine,
                std::uint32_t seed, const LinkConfig& config = {});

// Fingerprint of the generated stat table: names, stages, attributes, power and
// health, in order. Two builds that differ in any of these produce different
// numbers here, which is what makes a modified build detectable in one compare.
std::uint32_t link_build_fingerprint();
// True when the local table matches the fingerprint the generator recorded.
bool link_build_is_canonical();

// Builds a snapshot from a battle form and the pet's current health, refusing
// forms that never fight (Baby I/II, eggs).
// `stats` may be null: the snapshot then carries the values a fresh pet of this form is
// seeded with, which is what a caller without a LocalState has. `trait_power` rides on
// top of the form's power, because the trait is part of what the pet fights with.
bool link_snapshot_for(const BattleForm& form, std::uint16_t hp,
                       LinkSnapshot* snapshot, std::uint8_t life = 0,
                       const std::uint8_t* stats = nullptr,
                       std::uint16_t trait_power = 0);

// Advances the protocol. Safe to call every frame; `now_ms` is monotonic.
void link_tick(LinkSession& session, LinkTransport& transport,
               std::uint32_t now_ms);

// Offers Attack, Defend, or Skill for the current exchange.
bool link_set_action(LinkSession& session, BattleCommand action);
// Commits this fighter's action as skipped after the local 10-second choice window.
bool link_skip_action(LinkSession& session);

// Leaves the battle. The peer learns about it through the next turn timeout, or
// immediately when the bye frame gets through.
void link_abort(LinkSession& session, LinkTransport& transport);

// Convenience for the UI.
const char* link_state_name(LinkState state);
const char* link_fail_reason_name(std::uint8_t reason);
// True once the result may be applied to the pet (Done, or Failed after the
// battle had started).
bool link_finished(const LinkSession& session);

}  // namespace digiadv
