// Link battle protocol: two sessions talking over a shared in-memory pipe.
//
// The point of these tests is the part that cannot be checked by eye on the
// device: that two independently simulated battles stay identical, that a
// divergence is caught instead of silently producing two different results, and
// that a dead peer ends the battle instead of hanging.

#include <cstddef>
#include <cstdint>

#include "digiadv_link.h"

using namespace digiadv;

static unsigned long long failures = 0;
extern "C" void host_note_failure(unsigned int bit);

static void check(bool cond, int bit) {
  if (cond) return;
  failures |= (1ull << bit);
  host_note_failure(static_cast<unsigned int>(bit));
}

namespace {

constexpr std::size_t kPipeFrames = 48;

// One frame queue per direction; each transport drops what it sends into the
// peer's queue, exactly like a radio would. Static, because this build has no
// libc heap.
struct Pipe {
  std::uint8_t frames[kPipeFrames][kLinkMaxFrame];
  std::size_t lens[kPipeFrames];
  std::size_t count = 0;
  int drop_kind = -1;
  unsigned drop_remaining = 0;
  unsigned dropped = 0;
  int drop_kind2 = -1;
  unsigned drop_remaining2 = 0;
  unsigned dropped2 = 0;

  void push(const std::uint8_t* data, std::size_t len) {
    if (len > 3 && drop_remaining != 0 && data[3] == drop_kind) {
      --drop_remaining;
      ++dropped;
      return;
    }
    if (len > 3 && drop_remaining2 != 0 && data[3] == drop_kind2) {
      --drop_remaining2;
      ++dropped2;
      return;
    }
    if (count >= kPipeFrames) return;
    for (std::size_t i = 0; i < len; ++i) frames[count][i] = data[i];
    lens[count] = len;
    ++count;
  }

  bool pop(std::uint8_t* out, std::size_t* len) {
    if (count == 0) return false;
    *len = lens[0];
    for (std::size_t i = 0; i < lens[0]; ++i) out[i] = frames[0][i];
    for (std::size_t i = 1; i < count; ++i) {
      for (std::size_t j = 0; j < lens[i]; ++j) frames[i - 1][j] = frames[i][j];
      lens[i - 1] = lens[i];
    }
    --count;
    return true;
  }
};

struct MemoryTransport : LinkTransport {
  Pipe* out = nullptr;
  Pipe* in = nullptr;
  bool blocked = false;
  bool connection_up = true;

  bool send(const std::uint8_t* data, std::size_t len) override {
    if (blocked) return false;
    out->push(data, len);
    return true;
  }

  std::size_t poll(std::uint8_t* o, std::size_t cap) override {
    std::size_t len = 0;
    if (!in->pop(o, &len)) return 0;
    if (len > cap) return 0;
    return len;
  }

  bool connected() const override { return connection_up; }
};

Pipe host_to_guest;
Pipe guest_to_host;
MemoryTransport host_tx;
MemoryTransport guest_tx;

void wire_together() {
  host_to_guest.count = 0;
  guest_to_host.count = 0;
  host_tx.out = &host_to_guest;
  host_tx.in = &guest_to_host;
  host_tx.blocked = false;
  host_tx.connection_up = true;
  guest_tx.out = &guest_to_host;
  guest_tx.in = &host_to_guest;
  guest_tx.blocked = false;
  guest_tx.connection_up = true;
  host_to_guest.drop_kind = -1;
  host_to_guest.drop_remaining = 0;
  host_to_guest.dropped = 0;
  host_to_guest.drop_kind2 = -1;
  host_to_guest.drop_remaining2 = 0;
  host_to_guest.dropped2 = 0;
  guest_to_host.drop_kind = -1;
  guest_to_host.drop_remaining = 0;
  guest_to_host.dropped = 0;
  guest_to_host.drop_kind2 = -1;
  guest_to_host.drop_remaining2 = 0;
  guest_to_host.dropped2 = 0;
}

// A fighter with a known name, so a failing bit points at something real.
const BattleForm* known(const char* name) {
  const BattleForm* f = battle_form_by_name(name);
  if (f == nullptr || f->power == 0 || f->stage < kFirstBattleStage) return nullptr;
  return f;
}

std::size_t form_count() { return sizeof(kBattleForms) / sizeof(kBattleForms[0]); }

bool same_form_name(const char* a, const char* b) {
  while (*a != '\0' && *a == *b) { ++a; ++b; }
  return *a == *b;
}

}  // namespace

extern "C" int run_tests() {
  check(link_build_is_canonical(), 63);
  // --- framing -------------------------------------------------------------
  {
    std::uint8_t payload[4] = {1, 2, 3, 4};
    std::uint8_t frame[kLinkMaxFrame];
    const std::size_t len = link_encode(frame, sizeof(frame), kLinkTurn, 7, payload, 4);
    check(len == kLinkOverhead + 4, 0);

    LinkFrameKind kind{};
    std::uint16_t seq = 0;
    std::uint8_t back[kLinkMaxPayload];
    const std::size_t got = link_decode(frame, len, &kind, &seq, back, sizeof(back));
    check(got == 4, 1);
    check(kind == kLinkTurn, 2);
    check(seq == 7, 3);
    check(back[0] == 1 && back[3] == 4, 4);

    // A flipped payload bit must not survive the CRC.
    frame[8] ^= 0x40;
    check(link_decode(frame, len, &kind, &seq, back, sizeof(back)) == 0, 5);
    frame[8] ^= 0x40;

    // Foreign and truncated frames are refused.
    check(link_decode(frame, len - 1, &kind, &seq, back, sizeof(back)) == 0, 6);
    std::uint8_t alien[16] = {'X', 'Y'};
    check(link_decode(alien, sizeof(alien), &kind, &seq, back, sizeof(back)) == 0, 7);

    // An oversize payload is refused at encode time, which is what keeps a frame
    // inside an ESP-NOW packet.
    static std::uint8_t big[kLinkMaxPayload + 1] = {};
    check(link_encode(frame, sizeof(frame), kLinkTurn, 1, big, sizeof(big)) == 0, 8);
    check(kLinkMaxFrame <= 250, 9);
  }

  // --- snapshots -----------------------------------------------------------
  {
    const BattleForm* agumon = known("Agumon");
    check(agumon != nullptr, 10);
    LinkSnapshot snap;
    check(link_snapshot_for(*agumon, 20, &snap), 11);
    check(snap.form_index < form_count(), 12);
    check(snap.hp == 20, 13);
    check(snap.max_hp == agumon->hp, 14);

    // Current health can never exceed the form's maximum.
    check(link_snapshot_for(*agumon, 999, &snap), 15);
    check(snap.hp == agumon->hp, 16);

    std::uint8_t bytes[kLinkSnapshotBytes];
    link_snapshot_encode(snap, bytes);
    check(kLinkSnapshotBytes == 12, 55);  // index, HP, effective power, six stats
    LinkSnapshot again;
    again.hp = 7;                          // overwritten by the transmitted HP
    check(link_snapshot_decode(bytes, sizeof(bytes), &again), 17);
    check(again.form_index == snap.form_index, 18);
    // The wire carries the form's effective power and the trained stats so both ends
    // fight the same battle; the maximum HP stays local, derived from the form.
    check(again.hp == snap.hp && again.power == snap.power && again.max_hp == 0, 19);
    bool stats_match = true;
    for (std::size_t i = 0; i < 6; ++i) {
      if (again.stats[i] != snap.stats[i]) stats_match = false;
    }
    check(stats_match, 20);
    check(!link_snapshot_decode(bytes, 1, &again), 21);

    // The frame carries an index, not a name: every index must lead back to its
    // own form, or two devices would disagree without any warning.
    bool all_round_trip = true;
    for (std::size_t i = 0; i < form_count(); ++i) {
      const BattleForm& entry = kBattleForms[i];
      if (entry.power == 0 || entry.stage < kFirstBattleStage) continue;
      LinkSnapshot probe;
      if (!link_snapshot_for(entry, entry.hp, &probe)) continue;
      if (probe.form_index != i || &kBattleForms[probe.form_index] != &entry) {
        all_round_trip = false;
      }
    }
    check(all_round_trip, 22);

    // The pointer handed in by another translation unit is not the array's address
    // here: kBattleForms is a constexpr array in a header, so each object file has
    // its own copy. Matching by address therefore returned index 0 for every
    // species, and every link battle was fought between the two first entries.
    // battle_form_by_name() lives in digiadv_battle.cpp, which is exactly that case.
    const BattleForm* from_other_unit = battle_form_by_name("Agumon");
    LinkSnapshot cross;
    check(from_other_unit != nullptr, 56);
    check(link_snapshot_for(*from_other_unit, from_other_unit->hp, &cross), 57);
    check(same_form_name(kBattleForms[cross.form_index].name, "Agumon"), 58);
  }

  // --- a complete battle between two independent simulations --------------
  {
    const BattleForm* a = known("Agumon");
    const BattleForm* b = known("Gabumon");
    check(a != nullptr && b != nullptr, 23);
    LinkSnapshot snap_a, snap_b;
    check(link_snapshot_for(*a, a->hp, &snap_a), 24);
    check(link_snapshot_for(*b, b->hp, &snap_b), 25);

    wire_together();
    LinkSession host, guest;
    link_start(host, LinkRole::Host, snap_a, 0x12345678u);
    link_start(guest, LinkRole::Guest, snap_b, 0);

    std::uint32_t now = 1;
    static constexpr std::uint32_t kStep = 20;
    static constexpr int kMaxSteps = 20000;
    int steps = 0;
    for (; steps < kMaxSteps; now += kStep, ++steps) {
      link_tick(host, host_tx, now);
      link_tick(guest, guest_tx, now);
      // Both players press the charge meter as soon as they are asked.
      if (host.state == LinkState::Battle && !host.my_action_ready) {
        link_set_action(host, static_cast<BattleCommand>(host.exchange_no % 3));
      }
      if (guest.state == LinkState::Battle && !guest.my_action_ready) {
        link_set_action(guest, static_cast<BattleCommand>((guest.exchange_no * 2) % 3));
      }
      if (host.state == LinkState::Done && guest.state == LinkState::Done) break;
      if (host.state == LinkState::Failed || guest.state == LinkState::Failed) break;
    }

    check(host.state == LinkState::Done, 26);
    check(guest.state == LinkState::Done, 27);
    check(steps < kMaxSteps, 28);

    // One battle seen from two sides: exactly one winner, same exchange count,
    // and each side's health mirrored by the other.
    check(host.result.won != guest.result.won, 29);
    check(host.result.exchanges == guest.result.exchanges, 30);
    check(host.result.my_hp_left == guest.result.peer_hp_left, 31);
    check(host.result.peer_hp_left == guest.result.my_hp_left, 32);
    check(host.battle.exchanges <= 40, 33);
    check(link_finished(host) && link_finished(guest), 34);
    check(host.result.my_hp_left <= snap_a.max_hp, 35);
    check(guest.result.my_hp_left <= snap_b.max_hp, 36);
    check(host.result.fail_reason == kLinkFailNone, 37);
    check(guest.result.fail_reason == kLinkFailNone, 38);
    // A battle that resolved in zero exchanges would satisfy the symmetry checks
    // above while proving nothing, so require real combat.
    check(host.result.exchanges > 0, 53);
    check(host.result.exchanges == host.battle.exchanges, 54);
  }

  // --- the trained stats travel, so both ends fight the same pet -----------
  // Owner decision 2026-12-13: a link battle must not fight a shadow of the other
  // pet. The snapshot carries the six trained values, and each side starts the canonical
  // battle from the pair it received. An asymmetric pair — one pet trained in Agility,
  // the other not — is the case that used to be impossible to represent.
  {
    const BattleForm* a = known("Agumon");
    const BattleForm* b = known("Gabumon");
    std::uint8_t strong[6] = {20, 20, 20, 20, 20, 30};
    std::uint8_t weak[6] = {20, 20, 20, 20, 20, 10};
    LinkSnapshot snap_a, snap_b;
    check(link_snapshot_for(*a, a->hp, &snap_a, strong[0], strong), 100);
    check(link_snapshot_for(*b, b->hp, &snap_b, weak[0], weak), 101);
    check(snap_a.stats[5] == 30 && snap_b.stats[5] == 10, 102);

    // The trained pet connects more often than a form-only reading would give it.
    const std::uint8_t trained_rate =
        battle_hit_rate(*a, *b, strong[5], weak[5]);
    const std::uint8_t seeded_rate = battle_hit_rate(*a, *b, speed_for(*a), speed_for(*b));
    check(trained_rate > seeded_rate, 103);

    wire_together();
    LinkSession host, guest;
    link_start(host, LinkRole::Host, snap_a, 0x5EED1234u);
    link_start(guest, LinkRole::Guest, snap_b, 0);
    std::uint32_t now = 1;
    for (int step = 0; step < 20000; ++step, now += 20) {
      link_tick(host, host_tx, now);
      link_tick(guest, guest_tx, now);
      if (host.state == LinkState::Battle && !host.my_action_ready)
        link_set_action(host, BattleCommand::Melee);
      if (guest.state == LinkState::Battle && !guest.my_action_ready)
        link_set_action(guest, BattleCommand::Melee);
      if ((host.state == LinkState::Done && guest.state == LinkState::Done) ||
          host.state == LinkState::Failed || guest.state == LinkState::Failed) break;
    }
    check(host.state == LinkState::Done && guest.state == LinkState::Done, 104);
    // Both machines loaded the exchanged numbers, not their own guesses.
    bool host_loaded = true;
    for (std::size_t i = 0; i < 6; ++i) {
      if (host.battle.player_stat[i] != strong[i] ||
          host.battle.enemy_stat[i] != weak[i]) host_loaded = false;
    }
    check(host_loaded, 105);
    // The host pet is always the canonical "player" side, on both machines, so the
    // guest holds the same orientation rather than a mirrored one.
    bool guest_loaded = true;
    for (std::size_t i = 0; i < 6; ++i) {
      if (guest.battle.player_stat[i] != strong[i] ||
          guest.battle.enemy_stat[i] != weak[i]) guest_loaded = false;
    }
    check(guest_loaded, 106);
    // Mirror images of one battle: same length, one winner, mirrored health.
    check(host.result.exchanges == guest.result.exchanges, 107);
    check(host.result.won != guest.result.won, 108);
    check(host.result.my_hp_left == guest.result.peer_hp_left, 109);
  }

  // --- a diverged simulation is caught, not silently accepted -------------
  {
    const BattleForm* a = known("Agumon");
    const BattleForm* b = known("Gabumon");
    LinkSnapshot snap_a, snap_b;
    link_snapshot_for(*a, a->hp, &snap_a);
    link_snapshot_for(*b, b->hp, &snap_b);

    wire_together();
    LinkSession host, guest;
    link_start(host, LinkRole::Host, snap_a, 99);
    link_start(guest, LinkRole::Guest, snap_b, 0);

    std::uint32_t now = 1;
    bool tampered = false;
    for (int step = 0; step < 6000; now += 20, ++step) {
      link_tick(host, host_tx, now);
      link_tick(guest, guest_tx, now);
      if (guest.state == LinkState::Battle && !guest.my_action_ready) {
        // The guest's model drifts: it believes it took less damage than the
        // host computed. That is the failure this check exists for.
        if (!tampered) {
          ++guest.battle.enemy_hp;
          tampered = true;
        }
        link_set_action(guest, BattleCommand::Skill);
      }
      if (host.state == LinkState::Battle && !host.my_action_ready)
        link_set_action(host, BattleCommand::Defend);
      if (host.state == LinkState::Failed || guest.state == LinkState::Failed) break;
      if (host.state == LinkState::Done && guest.state == LinkState::Done) break;
    }
    check(tampered, 39);
    check(host.state == LinkState::Failed, 40);
    check(host.result.fail_reason == kLinkFailDesync, 41);
  }

  // --- a silent peer ends the battle instead of hanging -------------------
  {
    const BattleForm* a = known("Agumon");
    const BattleForm* b = known("Gabumon");
    LinkSnapshot snap_a, snap_b;
    link_snapshot_for(*a, a->hp, &snap_a);
    link_snapshot_for(*b, b->hp, &snap_b);

    wire_together();
    LinkSession host, guest;
    link_start(host, LinkRole::Host, snap_a, 5);
    link_start(guest, LinkRole::Guest, snap_b, 0);

    std::uint32_t now = 1;
    for (int step = 0; step < 800 && host.state != LinkState::Battle; now += 20, ++step) {
      link_tick(host, host_tx, now);
      link_tick(guest, guest_tx, now);
    }
    check(host.state == LinkState::Battle, 42);

    // The guest goes dark: it keeps running locally but nothing reaches the host.
    guest_tx.blocked = true;
    guest_to_host.count = 0;

    for (int step = 0; step < 4000 && host.state == LinkState::Battle; now += 20, ++step) {
      link_tick(host, host_tx, now);
      if (host.state == LinkState::Battle && !host.my_action_ready)
        link_set_action(host, BattleCommand::Melee);
    }
    check(host.state == LinkState::Failed, 43);
    check(host.result.fail_reason == kLinkFailDisconnected, 44);
  }

  // --- dropped ESP-NOW turns retry and a brief link-status dip recovers -----
  {
    const BattleForm* a = known("Agumon");
    const BattleForm* b = known("Gabumon");
    LinkSnapshot snap_a, snap_b;
    link_snapshot_for(*a, a->hp, &snap_a);
    link_snapshot_for(*b, b->hp, &snap_b);

    wire_together();
    host_to_guest.drop_kind = kLinkTurn;
    host_to_guest.drop_remaining = 1;
    host_to_guest.drop_kind2 = kLinkBye;
    host_to_guest.drop_remaining2 = 1;
    guest_to_host.drop_kind = kLinkTurnAck;
    guest_to_host.drop_remaining = 1;
    guest_to_host.drop_kind2 = kLinkByeAck;
    guest_to_host.drop_remaining2 = 1;
    LinkSession host, guest;
    link_start(host, LinkRole::Host, snap_a, 0x7135u);
    link_start(guest, LinkRole::Guest, snap_b, 0);

    std::uint32_t now = 1;
    bool dipped = false;
    bool recovered = false;
    std::uint32_t dip_started_ms = 0;
    for (int step = 0; step < 20000; ++step, now += 20) {
      if (host.state == LinkState::Battle && !dipped) {
        // Exercise the battle's grace path while packets still flow through the
        // test pipe, modelling a transient Wi-Fi/link-status report.
        host_tx.connection_up = false;
        guest_tx.connection_up = false;
        dipped = true;
        dip_started_ms = now;
      }
      if (dipped && now - dip_started_ms >= 500) {
        host_tx.connection_up = true;
        guest_tx.connection_up = true;
        recovered = true;
      }
      link_tick(host, host_tx, now);
      link_tick(guest, guest_tx, now);
      if (recovered && host.state == LinkState::Battle && !host.my_action_ready)
        link_set_action(host, static_cast<BattleCommand>(host.exchange_no % 3));
      if (recovered && guest.state == LinkState::Battle && !guest.my_action_ready)
        link_set_action(guest, static_cast<BattleCommand>((guest.exchange_no * 2) % 3));
      if (host.state == LinkState::Done && guest.state == LinkState::Done &&
          host.completion_acknowledged) break;
      if (host.state == LinkState::Failed || guest.state == LinkState::Failed) break;
    }
    check(host_to_guest.dropped == 1, 55);
    check(recovered, 56);
    check(host.state == LinkState::Done && guest.state == LinkState::Done, 57);
    check(host.result.exchanges == guest.result.exchanges, 58);
    check(host.result.fail_reason == kLinkFailNone && guest.result.fail_reason == kLinkFailNone, 59);
    check(host_to_guest.dropped2 == 1, 60);
    check(guest_to_host.dropped == 1 && host.completion_acknowledged, 61);
    check(guest_to_host.dropped2 == 1, 62);
  }

  // --- giving up tells the other side why ---------------------------------
  {
    const BattleForm* a = known("Agumon");
    const BattleForm* b = known("Gabumon");
    LinkSnapshot snap_a, snap_b;
    link_snapshot_for(*a, a->hp, &snap_a);
    link_snapshot_for(*b, b->hp, &snap_b);

    wire_together();
    LinkSession host, guest;
    link_start(host, LinkRole::Host, snap_a, 7);
    link_start(guest, LinkRole::Guest, snap_b, 0);
    std::uint32_t now = 1;
    for (int step = 0; step < 800 && guest.state != LinkState::Battle; now += 20, ++step) {
      link_tick(host, host_tx, now);
      link_tick(guest, guest_tx, now);
    }
    check(guest.state == LinkState::Battle, 45);
    link_abort(host, host_tx);
    check(host.state == LinkState::Failed, 46);
    check(host.result.fail_reason == kLinkFailAborted, 47);
    link_tick(guest, guest_tx, now + 20);
    check(guest.state == LinkState::Failed, 48);
    check(guest.result.fail_reason == kLinkFailAborted, 49);
  }

  // --- a guest alone waits without failing, and a baby is refused ---------
  {
    wire_together();
    const BattleForm* a = known("Agumon");
    LinkSnapshot snap_a;
    link_snapshot_for(*a, a->hp, &snap_a);
    LinkSession guest;
    link_start(guest, LinkRole::Guest, snap_a, 0);
    std::uint32_t now = 1;
    for (int step = 0; step < 3000; now += 20, ++step) link_tick(guest, guest_tx, now);
    check(guest.state == LinkState::Searching, 50);  // nobody to meet yet

    const BattleForm* baby = nullptr;
    for (std::size_t i = 0; i < form_count(); ++i) {
      if (kBattleForms[i].stage < kFirstBattleStage) {
        baby = &kBattleForms[i];
        break;
      }
    }
    check(baby != nullptr, 51);
    LinkSnapshot snap;
    check(!link_snapshot_for(*baby, 20, &snap), 52);  // Baby I/II never fight
  }

  return failures ? 1 : 0;
}
