#include "digiadv_link.h"

#include "digiadv_link_build.h"   // generated fingerprint

namespace digiadv {
namespace {

std::uint32_t link_hit_roll(std::uint32_t seed, std::uint8_t exchange,
                            std::uint8_t side) {
  // Each peer derives identical rolls from the shared seed and exchange number.
  std::uint32_t x = seed ^ (0x9E3779B9u * (static_cast<std::uint32_t>(exchange) + 1u)) ^
                    (0x85EBCA6Bu * (static_cast<std::uint32_t>(side) + 1u));
  x ^= x >> 16;
  x *= 0x7FEB352Du;
  x ^= x >> 15;
  x *= 0x846CA68Bu;
  x ^= x >> 16;
  return x % 100u;
}

std::size_t form_count() {
  return sizeof(kBattleForms) / sizeof(kBattleForms[0]);
}

void put16(std::uint8_t* out, std::uint16_t value) {
  out[0] = static_cast<std::uint8_t>(value & 0xFF);
  out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
}

std::uint16_t get16(const std::uint8_t* in) {
  return static_cast<std::uint16_t>(in[0] | (static_cast<std::uint16_t>(in[1]) << 8));
}

void put32(std::uint8_t* out, std::uint32_t value) {
  out[0] = static_cast<std::uint8_t>(value & 0xFF);
  out[1] = static_cast<std::uint8_t>((value >> 8) & 0xFF);
  out[2] = static_cast<std::uint8_t>((value >> 16) & 0xFF);
  out[3] = static_cast<std::uint8_t>((value >> 24) & 0xFF);
}

std::uint32_t get32(const std::uint8_t* in) {
  return static_cast<std::uint32_t>(in[0]) |
         (static_cast<std::uint32_t>(in[1]) << 8) |
         (static_cast<std::uint32_t>(in[2]) << 16) |
         (static_cast<std::uint32_t>(in[3]) << 24);
}

// Turns a species index from the wire into a full snapshot using our own table.
// This is the whole anti-cheat: the peer names a species, we supply the numbers.
bool same_text(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return a == b;
  while (*a != '\0' && *a == *b) { ++a; ++b; }
  return *a == *b;
}

bool derive_peer(LinkSession& session, std::uint16_t index, std::uint16_t hp,
                 std::uint8_t life, const std::uint8_t* stats = nullptr,
                 std::uint16_t power = 0) {
  if (index >= form_count()) return false;
  const BattleForm& form = kBattleForms[index];
  if (hp == 0 || hp > battle_max_hp(form, life) ||
      !link_snapshot_for(form, hp, &session.peer, life, stats,
                         static_cast<std::uint16_t>(power > form.power ? power - form.power : 0u)))
    return false;
  session.peer_form = &form;
  session.peer_known = true;
  return true;
}

// Rolling view of the battle each side can compare without sharing a replay.
std::uint16_t battle_checksum(const Battle& battle) {
  std::uint8_t buf[7];
  put16(buf + 0, battle.player_hp);
  put16(buf + 2, battle.enemy_hp);
  put16(buf + 4, battle.exchanges);
  buf[6] = static_cast<std::uint8_t>((battle.finished ? 1u : 0u) |
                                     (battle.player_won ? 2u : 0u));
  return link_crc16(buf, sizeof(buf));
}

void fail(LinkSession& session, std::uint8_t reason) {
  session.state = LinkState::Failed;
  session.result.fail_reason = reason;
  session.result.exchanges = session.battle.exchanges;
  session.result.my_hp_left = session.role == LinkRole::Host ? session.battle.player_hp
                                                             : session.battle.enemy_hp;
  session.result.peer_hp_left = session.role == LinkRole::Host ? session.battle.enemy_hp
                                                               : session.battle.player_hp;
}

// Both sides run the same canonical battle: the host pet is always the "player"
// side. Simulating twice, deterministically, is what keeps the wire small.
void begin_canonical_battle(LinkSession& session) {
  session.battle = Battle{};
  const bool host = session.role == LinkRole::Host;
  if (host) {
    battle_begin(session.battle, *session.my_form, *session.peer_form);
  } else {
    battle_begin(session.battle, *session.peer_form, *session.my_form);
  }
  // The host is always the "player" side. Each side's trained values come from the
  // snapshot it received, so damage and hit chance use the same numbers on both
  // machines instead of a power-derived guess.
  const LinkSnapshot& player_snap = host ? session.mine : session.peer;
  const LinkSnapshot& enemy_snap = host ? session.peer : session.mine;
  for (std::size_t i = 0; i < 6; ++i) {
    session.battle.player_stat[i] = player_snap.stats[i];
    session.battle.enemy_stat[i] = enemy_snap.stats[i];
  }
  if (session.role == LinkRole::Host) {
    session.battle.player_hp = session.mine.hp;
    session.battle.enemy_hp = session.peer.hp;
  } else {
    session.battle.player_hp = session.peer.hp;
    session.battle.enemy_hp = session.mine.hp;
  }
}

void finish_battle(LinkSession& session) {
  const bool host_won = session.battle.player_won;
  const bool i_am_player = session.role == LinkRole::Host;
  session.result.won = i_am_player ? host_won : !host_won;
  session.result.exchanges = static_cast<std::uint8_t>(session.battle.exchanges);
  session.result.my_hp_left = i_am_player ? session.battle.player_hp : session.battle.enemy_hp;
  session.result.peer_hp_left = i_am_player ? session.battle.enemy_hp : session.battle.player_hp;
  session.result.fail_reason = kLinkFailNone;
  session.state = LinkState::Done;
}

void resolve_exchange(LinkSession& session) {
  session.last_resolved_exchange = session.exchange_no;
  session.last_resolved_checksum = battle_checksum(session.battle);
  const BattleCommand host_action =
      session.role == LinkRole::Host ? session.my_action : session.peer_action;
  const BattleCommand guest_action =
      session.role == LinkRole::Host ? session.peer_action : session.my_action;
  const bool host_skipped = static_cast<std::uint8_t>(host_action) == kLinkActionSkipped;
  const bool guest_skipped = static_cast<std::uint8_t>(guest_action) == kLinkActionSkipped;
  const std::uint8_t host_rank = session.host_combo > 4 ? 4 : session.host_combo;
  const std::uint8_t guest_rank = session.guest_combo > 4 ? 4 : session.guest_combo;
  // Both pets' trained Speed travelled in the handshake, so a link battle now uses the
  // real numbers on both ends: an Agility-trained pet connects more often and is missed
  // more often, and both machines still resolve the exchange identically because each
  // reads the same pair from the snapshots.
  const int host_speed = session.battle.player_stat[5] ? session.battle.player_stat[5]
                                                       : speed_for(*session.battle.player);
  const int guest_speed = session.battle.enemy_stat[5] ? session.battle.enemy_stat[5]
                                                       : speed_for(*session.battle.enemy);
  const bool host_missed = host_action != BattleCommand::Defend &&
      link_hit_roll(session.seed, session.exchange_no, 0) >=
          battle_hit_rate(*session.battle.player, *session.battle.enemy,
                          host_speed, guest_speed);
  const bool guest_missed = guest_action != BattleCommand::Defend &&
      link_hit_roll(session.seed, session.exchange_no, 1) >=
          battle_hit_rate(*session.battle.enemy, *session.battle.player,
                          guest_speed, host_speed);
  battle_exchange(session.battle, host_action, host_rank,
                  guest_action, guest_rank, session.config.battle,
                  host_missed, guest_missed, host_skipped, guest_skipped);
  if (!host_skipped && host_action == BattleCommand::Melee && session.host_combo < 99)
    ++session.host_combo;
  if (!guest_skipped && guest_action == BattleCommand::Melee && session.guest_combo < 99)
    ++session.guest_combo;
  if (session.exchange_no < 0xFF) ++session.exchange_no;
  session.my_action_ready = false;
  session.peer_action_ready = false;
  session.last_action_sent = false;
  session.my_action_acked = false;
  session.last_action_sent_ms = 0;
  session.skip_request_pending = false;
  if (session.battle.finished) finish_battle(session);
}

void send_bye(LinkSession& session, LinkTransport& transport, std::uint32_t now_ms) {
  if (session.role != LinkRole::Host) return;
  std::uint8_t payload[5];
  payload[0] = session.battle.player_won ? 1 : 0;
  payload[1] = static_cast<std::uint8_t>(session.battle.exchanges);
  put16(payload + 2, battle_checksum(session.battle));
  payload[4] = kLinkFailNone;
  std::uint8_t frame[kLinkMaxFrame];
  const std::size_t len = link_encode(frame, sizeof(frame), kLinkBye, session.seq_out++, payload,
                                      sizeof(payload));
  if (len > 0 && transport.send(frame, len)) session.completion_last_send_ms = now_ms;
}

void send_bye_ack(LinkSession& session, LinkTransport& transport, std::uint32_t now_ms) {
  if (session.role != LinkRole::Guest) return;
  std::uint8_t payload[3];
  payload[0] = static_cast<std::uint8_t>(session.battle.exchanges);
  put16(payload + 1, battle_checksum(session.battle));
  std::uint8_t frame[kLinkMaxFrame];
  const std::size_t len = link_encode(frame, sizeof(frame), kLinkByeAck, session.seq_out++,
                                      payload, sizeof(payload));
  if (len > 0 && transport.send(frame, len)) session.completion_last_send_ms = now_ms;
}

void send_turn_ack(LinkSession& session, LinkTransport& transport, std::uint8_t exchange,
                   std::uint16_t checksum) {
  std::uint8_t payload[3];
  payload[0] = exchange;
  put16(payload + 1, checksum);
  std::uint8_t frame[kLinkMaxFrame];
  const std::size_t len = link_encode(frame, sizeof(frame), kLinkTurnAck, session.seq_out++,
                                      payload, sizeof(payload));
  if (len > 0) transport.send(frame, len);
}

void send_turn_frame(LinkSession& session, LinkTransport& transport, std::uint8_t exchange,
                     BattleCommand action, std::uint16_t before_checksum) {
  std::uint8_t payload[4];
  payload[0] = exchange;
  payload[1] = static_cast<std::uint8_t>(action);
  put16(payload + 2, before_checksum);
  std::uint8_t frame[kLinkMaxFrame];
  const std::size_t len = link_encode(frame, sizeof(frame), kLinkTurn, session.seq_out++,
                                      payload, sizeof(payload));
  if (len > 0) transport.send(frame, len);
}

void send_turn(LinkSession& session, LinkTransport& transport, std::uint16_t before_checksum,
               std::uint32_t now_ms) {
  send_turn_frame(session, transport, session.exchange_no, session.my_action, before_checksum);
  session.last_send_ms = now_ms;
}

void send_skip_request(LinkSession& session, LinkTransport& transport,
                       std::uint32_t now_ms) {
  std::uint8_t payload[4];
  payload[0] = session.exchange_no;
  payload[1] = static_cast<std::uint8_t>(session.my_action);
  put16(payload + 2, battle_checksum(session.battle));
  std::uint8_t frame[kLinkMaxFrame];
  const std::size_t len = link_encode(frame, sizeof(frame), kLinkSkipRequest,
                                      session.seq_out++, payload, sizeof(payload));
  if (len > 0) transport.send(frame, len);
  if (!session.skip_request_pending) session.skip_request_started_ms = now_ms;
  session.skip_request_pending = true;
  session.skip_request_last_send_ms = now_ms;
}

void send_heartbeat(LinkSession& session, LinkTransport& transport) {
  std::uint8_t payload[3];
  payload[0] = session.exchange_no;
  put16(payload + 1, battle_checksum(session.battle));
  std::uint8_t frame[kLinkMaxFrame];
  const std::size_t len = link_encode(frame, sizeof(frame), kLinkHeartbeat,
                                      session.seq_out++, payload, sizeof(payload));
  if (len > 0) transport.send(frame, len);
}

// Our action must reach the peer before the exchange resolves, whichever path
// resolves it first. Missing this made the host resolve on the guest's turn and
// never send its own, deadlocking the battle.
void flush_turn(LinkSession& session, LinkTransport& transport, std::uint32_t now_ms);

void handle_frame(LinkSession& session, LinkTransport& transport, LinkFrameKind kind,
                  const std::uint8_t* payload, std::size_t len, std::uint32_t now_ms) {
  session.last_peer_ms = now_ms;
  switch (kind) {
    case kLinkHello: {
      // Guest side: the host announced itself.
      if (session.role != LinkRole::Guest) return;
      if (len < 8 + kLinkSnapshotBytes) {
        fail(session, kLinkFailBadFrame);
        return;
      }
      session.seed = get32(payload);
      session.peer_build = get32(payload + 4);
      // A different stat table is a different game: refuse before a battle
      // starts rather than let it fail on the first exchange.
      if (session.peer_build != session.my_build) {
        fail(session, kLinkFailBuildMismatch);
        return;
      }
      LinkSnapshot announced;
      if (!link_snapshot_decode(payload + 8, len - 8, &announced) ||
          !derive_peer(session, announced.form_index, announced.hp, announced.life,
                       announced.stats, announced.power)) {
        fail(session, kLinkFailBadSnapshot);
        return;
      }
      // Answer once. A repeated hello is answered again, which is harmless and
      // covers a lost ack.
      std::uint8_t ack[4 + kLinkSnapshotBytes];
      put32(ack + 0, session.my_build);
      link_snapshot_encode(session.mine, ack + 4);
      std::uint8_t frame[kLinkMaxFrame];
      const std::size_t out = link_encode(frame, sizeof(frame), kLinkHelloAck,
                                          session.seq_out++, ack, sizeof(ack));
      if (out > 0) transport.send(frame, out);
      session.last_send_ms = now_ms;
      if (session.state == LinkState::Searching || session.state == LinkState::Handshake) {
        begin_canonical_battle(session);
        session.state = LinkState::Battle;
      }
      return;
    }
    case kLinkHelloAck: {
      // Host side: someone accepted.
      if (session.role != LinkRole::Host) return;
      if (len < 4 + kLinkSnapshotBytes) {
        fail(session, kLinkFailBadFrame);
        return;
      }
      session.peer_build = get32(payload);
      if (session.peer_build != session.my_build) {
        fail(session, kLinkFailBuildMismatch);
        return;
      }
      LinkSnapshot snapshot;
      if (!link_snapshot_decode(payload + 4, len - 4, &snapshot) ||
          !derive_peer(session, snapshot.form_index, snapshot.hp, snapshot.life,
                       snapshot.stats, snapshot.power)) {
        fail(session, kLinkFailBadSnapshot);
        return;
      }
      if (session.state == LinkState::Searching || session.state == LinkState::Handshake) {
        begin_canonical_battle(session);
        session.state = LinkState::Battle;
      }
      return;
    }
    case kLinkTurn: {
      // The guest starts choosing as soon as it has answered the hello, so its
      // first turn can overtake the handshake completion on this side. Both
      // snapshots are already known at that point, so the battle simply starts
      // here instead of dropping the turn -- dropping it deadlocked the match.
      if (session.state == LinkState::Handshake && session.peer_known) {
        begin_canonical_battle(session);
        session.state = LinkState::Battle;
      }
      if (session.state != LinkState::Battle) return;
      if (len < 4) return;
      const std::uint16_t checksum = get16(payload + 2);
      if (payload[0] != session.exchange_no) {
        // A duplicate turn means our acknowledgement was lost. Re-send it while
        // the sender is still waiting; ignore all other stale/future exchanges.
        if (payload[0] == session.last_resolved_exchange &&
            checksum == session.last_resolved_checksum)
          send_turn_ack(session, transport, payload[0], checksum);
        return;
      }
      session.peer_checksum = checksum;
      if (session.peer_checksum != battle_checksum(session.battle)) {
        fail(session, kLinkFailDesync);
        return;
      }
      if (payload[1] > static_cast<std::uint8_t>(BattleCommand::Skill) &&
          payload[1] != kLinkActionSkipped) return;
      // Once a skip request is pending, a normal action arriving late must not
      // revive the expired turn; the peer's explicit skip reply acknowledges it.
      if (session.skip_request_pending && payload[1] != kLinkActionSkipped) return;
      if (payload[1] == kLinkActionSkipped) session.skip_request_pending = false;
      session.peer_action = static_cast<BattleCommand>(payload[1]);
      session.peer_action_ready = true;
      send_turn_ack(session, transport, payload[0], checksum);
      // A duplicated turn for the same exchange must not overwrite a resolved
      // one; resolve_exchange clears both flags and bumps exchange_no, so a
      // repeat lands on exchange_no mismatch above.
      return;
    }
    case kLinkTurnAck: {
      if (session.state != LinkState::Battle || len < 3 ||
          payload[0] != session.exchange_no || !session.my_action_ready ||
          get16(payload + 1) != battle_checksum(session.battle)) return;
      session.my_action_acked = true;
      return;
    }
    case kLinkSkipRequest: {
      if (session.state != LinkState::Battle || len < 4) return;
      if (payload[1] > static_cast<std::uint8_t>(BattleCommand::Skill) &&
          payload[1] != kLinkActionSkipped) return;
      if (payload[0] != session.exchange_no) {
        if (session.skip_reply_cached && payload[0] == session.skip_reply_exchange &&
            get16(payload + 2) == session.skip_reply_checksum) {
          send_turn_frame(session, transport, session.skip_reply_exchange,
                          static_cast<BattleCommand>(kLinkActionSkipped),
                          session.skip_reply_checksum);
        }
        return;
      }
      session.peer_checksum = get16(payload + 2);
      if (session.peer_checksum != battle_checksum(session.battle)) {
        fail(session, kLinkFailDesync);
        return;
      }
      // The other fighter's 10-second action window expired. Preserve their
      // submitted command, skip ours, and return that skip in our normal turn frame.
      session.peer_action = static_cast<BattleCommand>(payload[1]);
      session.peer_action_ready = true;
      send_turn_ack(session, transport, payload[0], session.peer_checksum);
      session.skip_reply_cached = true;
      session.skip_reply_exchange = payload[0];
      session.skip_reply_checksum = session.peer_checksum;
      session.my_action = static_cast<BattleCommand>(kLinkActionSkipped);
      session.my_action_ready = true;
      session.last_action_sent = false;
      session.my_action_acked = false;
      session.skip_request_pending = false;
      return;
    }
    case kLinkRejected: {
      // The relay answered the auth frame with a refusal.
      fail(session, kLinkFailAuthRejected);
      return;
    }
    case kLinkByeAck: {
      if (session.role != LinkRole::Host || session.state != LinkState::Done || len < 3)
        return;
      if (payload[0] != static_cast<std::uint8_t>(session.battle.exchanges) ||
          get16(payload + 1) != battle_checksum(session.battle)) return;
      session.completion_acknowledged = true;
      return;
    }
    case kLinkHeartbeat:
      // Receipt itself refreshes last_peer_ms. Heartbeats do not mutate battle
      // state; stale ones are harmless during a turn boundary.
      return;
    case kLinkBye: {
      if (session.role != LinkRole::Guest || len < 5) return;
      if (session.state == LinkState::Done) {
        if (payload[4] == kLinkFailNone &&
            get16(payload + 2) == battle_checksum(session.battle))
          send_bye_ack(session, transport, now_ms);
        return;
      }
      // A bye that carries a reason is an abort, not a result: there is no
      // agreed battle state to compare, because the other side may not even have
      // started the fight yet. Checking the checksum first turned every abort
      // during the handshake into a false "battles diverged".
      if (payload[4] != kLinkFailNone) {
        fail(session, payload[4]);
        return;
      }
      const std::uint16_t final_checksum = get16(payload + 2);
      if (final_checksum != battle_checksum(session.battle)) {
        fail(session, kLinkFailDesync);
        return;
      }
      const bool host_won = payload[0] != 0;
      session.result.won = !host_won;
      session.result.exchanges = static_cast<std::uint8_t>(session.battle.exchanges);
      session.result.my_hp_left = session.battle.enemy_hp;
      session.result.peer_hp_left = session.battle.player_hp;
      session.result.fail_reason = kLinkFailNone;
      session.state = LinkState::Done;
      session.completion_started_ms = now_ms;
      send_bye_ack(session, transport, now_ms);
      return;
    }
    default:
      return;
  }
}

void flush_turn(LinkSession& session, LinkTransport& transport, std::uint32_t now_ms) {
  constexpr std::uint32_t kTurnRetryMs = 250;
  if (!session.my_action_ready || session.my_action_acked ||
      (session.last_action_sent && now_ms - session.last_action_sent_ms < kTurnRetryMs)) return;
  send_turn(session, transport, battle_checksum(session.battle), now_ms);
  session.last_action_sent = true;
  session.last_action_sent_ms = now_ms;
}

void drive_completion(LinkSession& session, LinkTransport& transport, std::uint32_t now_ms) {
  constexpr std::uint32_t kCompletionRetryMs = 250;
  constexpr std::uint32_t kCompletionWindowMs = 4000;
  if (session.completion_started_ms == 0) session.completion_started_ms = now_ms;

  std::uint8_t frame[kLinkMaxFrame];
  for (int guard = 0; guard < 8; ++guard) {
    const std::size_t got = transport.poll(frame, sizeof(frame));
    if (got == 0) break;
    LinkFrameKind kind{};
    std::uint16_t seq = 0;
    std::uint8_t payload[kLinkMaxPayload];
    const std::size_t payload_len = link_decode(frame, got, &kind, &seq, payload, sizeof(payload));
    if (payload_len == 0) continue;
    session.seq_in = seq;
    if ((session.role == LinkRole::Host && kind == kLinkByeAck) ||
        (session.role == LinkRole::Guest && kind == kLinkBye))
      handle_frame(session, transport, kind, payload, payload_len, now_ms);
  }

  if (now_ms - session.completion_started_ms >= kCompletionWindowMs ||
      now_ms - session.completion_last_send_ms < kCompletionRetryMs) return;
  if (session.role == LinkRole::Host) {
    if (!session.completion_acknowledged) send_bye(session, transport, now_ms);
  } else {
    // A guest that completed locally can acknowledge before the host's result
    // packet arrives; repeating the ack covers a lost radio response.
    send_bye_ack(session, transport, now_ms);
  }
}

}  // namespace

std::uint16_t link_crc16(const std::uint8_t* data, std::size_t len) {
  std::uint16_t crc = 0xFFFF;
  for (std::size_t i = 0; i < len; ++i) {
    crc ^= static_cast<std::uint16_t>(data[i]) << 8;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x8000) ? static_cast<std::uint16_t>((crc << 1) ^ 0x1021)
                           : static_cast<std::uint16_t>(crc << 1);
    }
  }
  return crc;
}

std::size_t link_encode(std::uint8_t* out, std::size_t cap, LinkFrameKind kind,
                        std::uint16_t seq, const std::uint8_t* payload, std::size_t len) {
  if (len > kLinkMaxPayload) return 0;
  const std::size_t total = kLinkOverhead + len;
  if (cap < total) return 0;
  out[0] = kLinkMagic0;
  out[1] = kLinkMagic1;
  out[2] = kLinkVersion;
  out[3] = static_cast<std::uint8_t>(kind);
  put16(out + 4, seq);
  out[6] = static_cast<std::uint8_t>(len);
  for (std::size_t i = 0; i < len; ++i) out[kLinkHeaderBytes + i] = payload[i];
  const std::uint16_t crc = link_crc16(out, kLinkHeaderBytes + len);
  put16(out + kLinkHeaderBytes + len, crc);
  return total;
}

std::size_t link_decode(const std::uint8_t* frame, std::size_t len, LinkFrameKind* kind,
                        std::uint16_t* seq, std::uint8_t* payload, std::size_t cap) {
  if (len < kLinkOverhead) return 0;
  if (frame[0] != kLinkMagic0 || frame[1] != kLinkMagic1) return 0;
  if (frame[2] != kLinkVersion) return 0;
  const std::size_t payload_len = frame[6];
  if (payload_len > kLinkMaxPayload) return 0;
  if (len != kLinkOverhead + payload_len) return 0;
  const std::uint16_t crc = link_crc16(frame, kLinkHeaderBytes + payload_len);
  if (crc != get16(frame + kLinkHeaderBytes + payload_len)) return 0;
  if (payload_len > cap) return 0;
  if (kind != nullptr) *kind = static_cast<LinkFrameKind>(frame[3]);
  if (seq != nullptr) *seq = get16(frame + 4);
  for (std::size_t i = 0; i < payload_len; ++i) payload[i] = frame[kLinkHeaderBytes + i];
  return payload_len;
}

// Current HP is mutable battle state; all other stats remain locally derived.
void link_snapshot_encode(const LinkSnapshot& snapshot, std::uint8_t* out) {
  put16(out + 0, snapshot.form_index);
  put16(out + 2, snapshot.hp);
  put16(out + 4, snapshot.power);
  for (std::size_t i = 0; i < 6; ++i) out[6 + i] = snapshot.stats[i];
}

bool link_snapshot_decode(const std::uint8_t* in, std::size_t len, LinkSnapshot* snapshot) {
  if (len < kLinkSnapshotBytes || snapshot == nullptr) return false;
  snapshot->form_index = get16(in + 0);
  snapshot->hp = get16(in + 2);
  snapshot->power = get16(in + 4);
  for (std::size_t i = 0; i < 6; ++i) snapshot->stats[i] = in[6 + i];
  snapshot->life = snapshot->stats[0];
  return true;
}

std::uint32_t link_build_fingerprint() {
  // FNV-1a over the table exactly as the generator sees it. Kept hand-written so
  // the C++ and Python sides can be compared by a test rather than trusted.
  std::uint32_t hash = 2166136261u;
  const auto mix = [&hash](std::uint8_t byte) {
    hash ^= byte;
    hash *= 16777619u;
  };
  mix(kLinkProtocolVersion);
  for (std::size_t i = 0; i < form_count(); ++i) {
    const BattleForm& form = kBattleForms[i];
    for (const char* c = form.name; *c != '\0'; ++c) mix(static_cast<std::uint8_t>(*c));
    mix(0);
    mix(form.stage);
    mix(form.attribute);
    mix(static_cast<std::uint8_t>(form.power & 0xFF));
    mix(static_cast<std::uint8_t>((form.power >> 8) & 0xFF));
    mix(static_cast<std::uint8_t>(form.hp & 0xFF));
    mix(static_cast<std::uint8_t>((form.hp >> 8) & 0xFF));
  }
  return hash;
}

bool link_build_is_canonical() { return link_build_fingerprint() == kExpectedBuildFingerprint; }

bool link_snapshot_for(const BattleForm& form, std::uint16_t hp, LinkSnapshot* snapshot,
                       std::uint8_t life, const std::uint8_t* stats, std::uint16_t trait_power) {
  if (snapshot == nullptr) return false;
  if (form.power == 0) return false;          // never fights
  if (form.stage < kFirstBattleStage) return false;  // Baby I/II are out
  if (!fighter_species(form.name)) return false;
  // Match by name, not by address. kBattleForms is a constexpr array in a
  // header, so every translation unit gets its own copy with internal linkage:
  // the pointer handed in by the caller (from digiadv_battle.cpp) can never equal
  // a pointer into this file's copy. Comparing addresses silently produced index 0
  // for every species, which meant every link battle was fought between the two
  // first entries of the table.
  std::uint16_t index = 0;
  for (std::size_t i = 0; i < form_count(); ++i) {
    if (same_text(kBattleForms[i].name, form.name)) {
      index = static_cast<std::uint16_t>(i);
      break;
    }
  }
  snapshot->form_index = index;
  const auto max_hp = battle_max_hp(form, life);
  snapshot->hp = hp > max_hp ? max_hp : hp;
  snapshot->max_hp = max_hp;
  snapshot->power = static_cast<std::uint16_t>(form.power + trait_power);
  snapshot->stage = form.stage;
  snapshot->attribute = form.attribute;
  snapshot->life = life;
  if (stats != nullptr) {
    for (std::size_t i = 0; i < 6; ++i) snapshot->stats[i] = stats[i];
  } else {
    // No LocalState behind this call: send what a fresh pet of the form is seeded with,
    // so the peer still gets a complete picture instead of zeros.
    snapshot->stats[0] = life;
    snapshot->stats[1] = static_cast<std::uint8_t>(form.power / 4);
    snapshot->stats[2] = static_cast<std::uint8_t>(form.power / 5);
    snapshot->stats[3] = static_cast<std::uint8_t>(form.power / 5);
    snapshot->stats[4] = static_cast<std::uint8_t>(form.power / 6);
    snapshot->stats[5] = speed_for(form);
  }
  return true;
}

void link_start(LinkSession& session, LinkRole role, const LinkSnapshot& mine,
                std::uint32_t seed, const LinkConfig& config) {
  session = LinkSession{};
  session.role = role;
  session.mine = mine;
  session.seed = seed;
  session.config = config;
  session.state = LinkState::Searching;
  session.my_build = link_build_fingerprint();
  session.my_form = mine.form_index < form_count() ? &kBattleForms[mine.form_index] : nullptr;
  session.peer_form = nullptr;
}

void link_tick(LinkSession& session, LinkTransport& transport, std::uint32_t now_ms) {
  if (session.started_ms == 0) {
    session.started_ms = now_ms;
    session.last_peer_ms = now_ms;
  }
  if (session.state == LinkState::Done) {
    drive_completion(session, transport, now_ms);
    return;
  }
  if (session.state == LinkState::Idle || session.state == LinkState::Failed) {
    return;
  }

  // Drain everything the transport has for us before acting on timers.
  std::uint8_t frame[kLinkMaxFrame];
  for (int guard = 0; guard < 8; ++guard) {
    const std::size_t got = transport.poll(frame, sizeof(frame));
    if (got == 0) break;
    LinkFrameKind kind{};
    std::uint16_t seq = 0;
    std::uint8_t payload[kLinkMaxPayload];
    const std::size_t payload_len = link_decode(frame, got, &kind, &seq, payload, sizeof(payload));
    if (payload_len == 0) {
      // A corrupt frame is not worth ending a battle over: the peer will retry
      // or time out. Only a well-formed but impossible snapshot fails us.
      continue;
    }
    session.seq_in = seq;
    handle_frame(session, transport, kind, payload, payload_len, now_ms);
    if (session.state == LinkState::Failed) return;
    if (session.state == LinkState::Done) {
      drive_completion(session, transport, now_ms);
      return;
    }
    // An exchange resolves as soon as both actions are in. Draining the queue first
    // and resolving afterwards dropped the peer's next turn whenever the two
    // arrived together: it was addressed to an exchange number this side had not
    // advanced to yet, so it was treated as stale and lost for good.
    if (session.state == LinkState::Battle && session.my_action_ready &&
        session.my_action_acked && session.peer_action_ready) {
      flush_turn(session, transport, now_ms);
      resolve_exchange(session);
      if (session.state == LinkState::Done) {
        drive_completion(session, transport, now_ms);
        return;
      }
    }
  }

  // Once a battle has started, don't treat a momentary transport-status dip as
  // an immediate disconnect. Wi-Fi/AP status can briefly report down while the
  // TCP session is recovering; the heartbeat timeout below is the authoritative
  // liveness check and gives the peer a chance to resume before ending the match.
  if (!transport.connected() && session.state != LinkState::Battle) {
    fail(session, kLinkFailDisconnected);
    return;
  }

  if (session.state == LinkState::Searching) {
    if (session.role == LinkRole::Host) {
      if (session.last_send_ms == 0 ||
          now_ms - session.last_send_ms >= session.config.hello_interval_ms) {
        std::uint8_t payload[8 + kLinkSnapshotBytes];
        put32(payload + 0, session.seed);
        put32(payload + 4, session.my_build);
        link_snapshot_encode(session.mine, payload + 8);
        const std::size_t len = link_encode(frame, sizeof(frame), kLinkHello,
                                            session.seq_out++, payload, sizeof(payload));
        if (len > 0) transport.send(frame, len);
        session.last_send_ms = now_ms;
      }
      if (now_ms - session.started_ms > session.config.handshake_timeout_ms) {
        fail(session, kLinkFailTimeout);
      }
    }
    return;
  }

  if (session.state != LinkState::Battle) return;

  if (now_ms - session.last_peer_ms >= session.config.disconnect_timeout_ms) {
    fail(session, kLinkFailDisconnected);
    return;
  }
  if (session.config.heartbeat_interval_ms != 0 &&
      now_ms - session.last_heartbeat_ms >= session.config.heartbeat_interval_ms) {
    send_heartbeat(session, transport);
    session.last_heartbeat_ms = now_ms;
  }

  // Send the local action once per exchange.
  flush_turn(session, transport, now_ms);

  if (session.my_action_ready && session.my_action_acked && session.peer_action_ready) {
    resolve_exchange(session);
    if (session.state == LinkState::Done) drive_completion(session, transport, now_ms);
    return;
  }

  // A committed action waits up to the configured limit. Then request a
  // synchronized skip instead of ending the battle; repeat briefly so a lost
  // radio/relay frame does not leave the two copies of the battle divergent.
  constexpr std::uint32_t kSkipAckGraceMs = 2000;
  constexpr std::uint32_t kSkipRetryMs = 250;
  if (session.my_action_ready && !session.peer_action_ready) {
    if (session.skip_request_pending) {
      if (now_ms - session.skip_request_started_ms >= kSkipAckGraceMs) {
        fail(session, kLinkFailDisconnected);
      } else if (now_ms - session.skip_request_last_send_ms >= kSkipRetryMs) {
        send_skip_request(session, transport, now_ms);
      }
    } else if (now_ms - session.last_send_ms >= session.config.turn_timeout_ms) {
      send_skip_request(session, transport, now_ms);
    }
  }
}

bool link_set_action(LinkSession& session, BattleCommand action) {
  if (session.state != LinkState::Battle) return false;
  if (session.my_action_ready || session.skip_request_pending) return false;
  if (action != BattleCommand::Melee && action != BattleCommand::Defend &&
      action != BattleCommand::Skill) return false;
  session.my_action = action;
  session.my_action_ready = true;
  session.last_action_sent = false;
  return true;
}

bool link_skip_action(LinkSession& session) {
  if (session.state != LinkState::Battle || session.my_action_ready ||
      session.skip_request_pending) return false;
  session.my_action = static_cast<BattleCommand>(kLinkActionSkipped);
  session.my_action_ready = true;
  session.last_action_sent = false;
  return true;
}

void link_abort(LinkSession& session, LinkTransport& transport) {
  if (session.state == LinkState::Done || session.state == LinkState::Failed) return;
  std::uint8_t payload[5];
  payload[0] = 0;
  payload[1] = session.exchange_no;
  put16(payload + 2, battle_checksum(session.battle));
  payload[4] = kLinkFailAborted;
  std::uint8_t frame[kLinkMaxFrame];
  const std::size_t len = link_encode(frame, sizeof(frame), kLinkBye, session.seq_out++,
                                      payload, sizeof(payload));
  if (len > 0) transport.send(frame, len);
  fail(session, kLinkFailAborted);
}

std::uint32_t link_token_hash(const char* token) {
  std::uint32_t hash = 2166136261u;
  if (token != nullptr) {
    for (const char* c = token; *c != '\0'; ++c) {
      hash ^= static_cast<std::uint8_t>(*c);
      hash *= 16777619u;
    }
  }
  return hash;
}

const char* link_state_name(LinkState state) {
  switch (state) {
    case LinkState::Idle: return "idle";
    case LinkState::Searching: return "searching";
    case LinkState::Handshake: return "handshake";
    case LinkState::Battle: return "battle";
    case LinkState::Done: return "done";
    case LinkState::Failed: return "failed";
  }
  return "idle";
}

const char* link_fail_reason_name(std::uint8_t reason) {
  switch (reason) {
    case kLinkFailNone: return "";
    case kLinkFailTimeout: return "peer timed out";
    case kLinkFailDisconnected: return "connection lost";
    case kLinkFailDesync: return "battles diverged";
    case kLinkFailBadFrame: return "bad frame";
    case kLinkFailBadSnapshot: return "peer pet cannot fight";
    case kLinkFailAborted: return "link closed";
    case kLinkFailBuildMismatch: return "different game data";
    case kLinkFailAuthRejected: return "relay rejected the token";
  }
  return "";
}

bool link_finished(const LinkSession& session) {
  return session.state == LinkState::Done || session.state == LinkState::Failed;
}

}  // namespace digiadv
