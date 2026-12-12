// Every evolution edge, and every condition on it.
//
// The playthrough suites check the branches a pet actually walks. This one walks the
// TABLE: for each shipped rule it builds a pet that satisfies the edge and demands a
// match, then breaks one bound at a time and demands a refusal. A condition that is
// written but never evaluated passes every playthrough and fails here.
//
// Condition and Effort hearts are derived fields: the owner defined them as
// "condition = 4 - care mistakes" (clamped) and "effort = one heart per ten
// trainings or battles" (capped at four). Those rules are therefore exercised through
// the fields they derive from, not skipped.
#include <cstdint>
#include <cstdio>

#include "digiadv_evolutions.h"
#include "digiadv_local.h"
#include "digiadv_species_catalog.h"

using namespace digiadv;

static unsigned long long failures = 0;
extern "C" void host_note_failure(unsigned int bit);

static void check(bool cond, int bit) {
  if (!cond) {
    ++failures;
    host_note_failure(static_cast<unsigned int>(bit));
  }
}

// Flag bits exactly as the model defines them.
static constexpr std::uint16_t kCare = 1u << 0;
static constexpr std::uint16_t kTrain = 1u << 1;
static constexpr std::uint16_t kBattles = 1u << 2;
static constexpr std::uint16_t kDisturb = 1u << 3;
static constexpr std::uint16_t kCondition = 1u << 4;
static constexpr std::uint16_t kEffort = 1u << 5;
static constexpr std::uint16_t kWinRatio = 1u << 6;
static constexpr std::uint16_t kBlocked = 1u << 7;
static constexpr std::uint16_t kOverfeed = 1u << 8;
static constexpr std::uint16_t kLink = 1u << 9;

static int checked_rules = 0;
static int skipped_rules = 0;
static int blocked_rules = 0;

static bool same_name(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return a == b;
  while (*a != '\0' && *a == *b) { ++a; ++b; }
  return *a == *b;
}

static void set_stage(LocalState& s, const char* name) {
  for (std::size_t i = 0; i < sizeof(kSpeciesCatalog) / sizeof(kSpeciesCatalog[0]); ++i) {
    const char* a = kSpeciesCatalog[i].name;
    const char* b = name;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a == *b) {
      s.stage = kSpeciesCatalog[i].stage;
      return;
    }
  }
}

// A pet that satisfies the edge, or false when the bounds contradict each other
// (care and condition pull on the same field, for instance).
static bool satisfying(const EvolutionRule& r, LocalState& s) {
  set_species(s, r.from);
  set_stage(s, r.from);
  s.mistakes = static_cast<std::uint16_t>(r.care_min);
  s.training_actions = r.train_min;
  s.battles_for_evolution = r.battle_min;
  s.sleep_disturbances = r.disturb_min;
  s.overfeed = r.overfeed_min;
  s.link_battles_form = r.link_min;
  if (r.flags & kWinRatio) {
    // The threshold is a percentage and the meter is permille: 80% is 800 permille,
    // so 80 wins in 100 battles, not 9.
    s.battles = 100;
    s.wins = static_cast<std::uint16_t>(r.win_ratio_min);
  }

  // The version-slot gate: 1 means the slot must be unlocked, 0 that it is still
  // locked. It is a real field, so the state has to carry the matching bits.
  if (r.slot_index == 6 || r.slot_index == 7) {
    const std::uint8_t bit = static_cast<std::uint8_t>(1u << (r.slot_index - 6));
    s.slots_unlocked = r.slot_state != 0 ? bit : 0;
  }

  // condition hearts == care mistakes, capped at four (the owner's rule: one heart
  // per mistake). My first version had it inverted and three rules "failed".
  if (r.flags & kCondition) {
    if (r.condition_min > 4) return false;
    const std::uint16_t want = r.condition_min;
    if (r.flags & kCare) {
      if (want < r.care_min || want > r.care_max) return false;
    }
    s.mistakes = want;
  }

  // effort hearts = min(4, (trainings + battles_for_evolution) / 10)
  if (r.flags & kEffort) {
    if (r.effort_min > 4) return false;
    const std::uint16_t units = static_cast<std::uint16_t>(
        r.effort_min == 4 ? 40 : r.effort_min * 10);
    if (units > s.training_actions) {
      if ((r.flags & kTrain) && units > r.train_max) return false;
      s.training_actions = units;
    }
    if ((r.flags & kTrain) &&
        (s.training_actions < r.train_min || s.training_actions > r.train_max)) return false;
  }
  return true;
}


// The same satisfying pet, placed on every Digitama in turn. A rule that is scoped to
// an egg family must apply exactly there: the owner hit the opposite twice — first a
// branch that vanished for a Pendulum pet, then a Coronamon hatched from the wrong egg
// because the scope was ignored.
static bool egg_scoped_as_stated(const EvolutionRule& r, const LocalState& base) {
  for (std::size_t egg = 0; egg < egg_count(); ++egg) {
    LocalState s = base;
    s.origin_egg_id = static_cast<std::uint8_t>(egg);
    const bool allowed = evolution_egg_allows(r.eggs, s.origin_egg_id);
    const bool matched = evolution_rule_matches(s, r);
    if (allowed != matched) return false;
  }
  return true;
}

extern "C" int run_tests() {
  const std::size_t total = evolution_rule_count();
  for (std::size_t i = 0; i < total; ++i) {
    const EvolutionRule& r = kEvolutionRules[i];
    const bool blocked = (r.flags & kBlocked) != 0;

    if (blocked) {
      ++blocked_rules;
      LocalState s;
      check(!evolution_rule_matches(s, r), 1);
      // The pair as a whole is blocked only when no row for it can be taken: a blocked
      // alternative next to an open one does not close the branch.
      bool open_row = false;
      for (std::size_t k = 0; k < total; ++k) {
        const EvolutionRule& er = kEvolutionRules[k];
        if (!same_name(er.from, r.from) || !same_name(er.to, r.to)) continue;
        if ((er.flags & 0x480u) == 0) open_row = true;
      }
      if (!open_row) check(evolution_rule_is_blocked(r.from, r.to), 2);
      continue;
    }


    // A row that only lists a fusion is executed from the Partner screen: it must never
    // read as available, and it is not a branch this sweep can satisfy. Judged per row,
    // because one pair can also be a plain evolution (Garurumon -> Metal Mamemon).
    if (evolution_is_jogress_row(r.flags)) {
      ++blocked_rules;
      LocalState s;
      check(!evolution_rule_matches(s, r), 1);
      bool plain_row = false;
      for (std::size_t k = 0; k < total; ++k) {
        const EvolutionRule& er = kEvolutionRules[k];
        if (!same_name(er.from, r.from) || !same_name(er.to, r.to)) continue;
        if ((er.flags & 0x480u) == 0) plain_row = true;
      }
      if (!plain_row) check(evolution_rule_is_blocked(r.from, r.to), 2);
      continue;
    }

    LocalState ok;
    if (!satisfying(r, ok)) {
      ++skipped_rules;     // contradictory bounds: no pet can satisfy the edge
      continue;
    }
    ++checked_rules;
    if (!evolution_rule_matches(ok, r.from, r.to)) {
      host_note_failure(200u + static_cast<unsigned>(i));   // which rule, by index
    }
    check(evolution_rule_matches(ok, r), 3);
    check(!evolution_rule_is_blocked(r.from, r.to), 4);

    // Break each bound on its own.
    if (r.flags & kCare) {
      LocalState s = ok;
      if (r.care_max < 4) {
        s.mistakes = static_cast<std::uint16_t>(r.care_max + 1);
        check(!evolution_rule_matches(s, r), 5);
      }
      if (r.care_min > 0) {
        LocalState t = ok;
        t.mistakes = static_cast<std::uint16_t>(r.care_min - 1);
        check(!evolution_rule_matches(t, r), 6);
      }
    }
    if (r.flags & kTrain) {
      LocalState s = ok;
      if (r.train_max < 60000) {
        s.training_actions = static_cast<std::uint16_t>(r.train_max + 1);
        check(!evolution_rule_matches(s, r), 7);
      }
      if (r.train_min > 0) {
        LocalState t = ok;
        t.training_actions = static_cast<std::uint16_t>(r.train_min - 1);
        check(!evolution_rule_matches(t, r), 8);
      }
    }
    if (r.flags & kBattles) {
      LocalState s = ok;
      s.battles_for_evolution = static_cast<std::uint16_t>(r.battle_max + 1);
      check(!evolution_rule_matches(s, r), 9);
    }
    if (r.flags & kDisturb) {
      LocalState s = ok;
      s.sleep_disturbances = static_cast<std::uint16_t>(r.disturb_max + 1);
      check(!evolution_rule_matches(s, r), 10);
    }
    if (r.flags & kOverfeed) {
      if (r.overfeed_max < 255) {          // the field itself is 8 bits
        LocalState s = ok;
        s.overfeed = static_cast<std::uint8_t>(r.overfeed_max + 1);
        check(!evolution_rule_matches(s, r), 11);
      }
    }
    if (r.flags & kLink) {
      LocalState s = ok;
      s.link_battles_form = static_cast<std::uint16_t>(r.link_max + 1);
      check(!evolution_rule_matches(s, r), 12);
    }
    if (r.flags & kWinRatio) {
      LocalState s = ok;
      s.battles = 100;
      s.wins = 0;                      // ratio 0: below any minimum
      check(!evolution_rule_matches(s, r), 13);
    }

    // --- the bounds are inclusive exactly where the card says they are ------
    // Only the exclusive side was covered above, so an off-by-one at the top of a
    // range ("care 0-3" refusing 3) passed every previous run.
    if ((r.flags & kCare) && r.care_max < 4) {
      LocalState s = ok;
      s.mistakes = static_cast<std::uint16_t>(r.care_max);
      check(evolution_rule_matches(s, r), 16);
    }
    if ((r.flags & kTrain) && r.train_max < 60000) {
      LocalState s = ok;
      s.training_actions = r.train_max;
      check(evolution_rule_matches(s, r), 17);
    }
    if ((r.flags & kDisturb) && r.disturb_max < 60000) {
      LocalState s = ok;
      s.sleep_disturbances = static_cast<std::uint16_t>(r.disturb_max);
      check(evolution_rule_matches(s, r), 18);
    }
    // Only when Effort is not also stated: battles feed Effort hearts, so pushing
    // battles to the battle ceiling can push Effort past its own bound.
    if ((r.flags & kBattles) && (r.flags & kEffort) == 0 && r.battle_max < 60000) {
      LocalState s = ok;
      s.battles_for_evolution = r.battle_max;
      check(evolution_rule_matches(s, r), 19);
    }
    if (r.flags & kWinRatio) {
      // The published threshold itself must pass: 60% wins is a 60% ratio, not 61.
      LocalState s = ok;
      s.battles = 100;
      s.wins = static_cast<std::uint16_t>(r.win_ratio_min == 100 ? 100 : r.win_ratio_min);
      check(evolution_rule_matches(s, r), 20);
    }
    // Upper ends of the two derived meters.
    if ((r.flags & kCondition) && r.condition_max < 4) {
      LocalState s = ok;
      const std::uint16_t want = static_cast<std::uint16_t>(r.condition_max + 1);
      s.mistakes = want > 4 ? 4 : want;
      if (want <= 4) s.condition_bonus = static_cast<std::uint8_t>(want - s.mistakes);
      check(!evolution_rule_matches(s, r), 21);
    }
    if ((r.flags & kEffort) && r.effort_max < 4) {
      LocalState s = ok;
      s.training_actions = static_cast<std::uint16_t>((r.effort_max + 1) * 10);
      s.battles_for_evolution = 0;
      check(!evolution_rule_matches(s, r), 22);
    }

    // --- the same pet on every Digitama --------------------------------------
    if (!egg_scoped_as_stated(r, ok)) host_note_failure(1000u + static_cast<unsigned>(i));
  }

  // --- the table itself carries sane bounds --------------------------------
  // A bound of min > max is a branch no pet can ever take, and hearts above four or a
  // ratio above 100% cannot exist in the model at all.
  for (std::size_t i = 0; i < total; ++i) {
    const EvolutionRule& r = kEvolutionRules[i];
    const struct { std::uint16_t bit, lo, hi; } ranges[] = {
        {kCare, r.care_min, r.care_max},
        {kTrain, r.train_min, r.train_max},
        {kBattles, r.battle_min, r.battle_max},
        {kDisturb, r.disturb_min, r.disturb_max},
        {kOverfeed, r.overfeed_min, r.overfeed_max},
        {kLink, r.link_min, r.link_max},
        {kCondition, r.condition_min, r.condition_max},
        {kEffort, r.effort_min, r.effort_max},
    };
    for (const auto& one : ranges) {
      if ((r.flags & one.bit) == 0) continue;
      if (one.lo > one.hi) host_note_failure(24);
    }
    // 999 is the open-ended "1+" bound, so only a concrete ceiling is judged here.
    if ((r.flags & kCondition) &&
        (r.condition_min > 4 || (r.condition_max > 4 && r.condition_max < 999)))
      host_note_failure(25);
    if ((r.flags & kEffort) &&
        (r.effort_min > 4 || (r.effort_max > 4 && r.effort_max < 999)))
      host_note_failure(26);
    if ((r.flags & kWinRatio) && r.win_ratio_min > 1000) host_note_failure(27);
  }

  // The sweep must stay worth running: if coverage collapses, say so.
  check(checked_rules > 450, 14);
  check(checked_rules + skipped_rules + blocked_rules == static_cast<int>(total), 15);

  return failures ? 1 : 0;
}
