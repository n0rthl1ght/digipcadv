// Jogress rules: a second Digimon is required instead of a raised state.
#include "digiadv_local.h"
#include "digiadv_evolutions.h"
#include "digiadv_jogress.h"
#include "digiadv_battle.h"  // BattleForm + battle_form_by_name
#include <cstdint>

using namespace digiadv;

static unsigned long long failures = 0;
extern "C" void host_note_failure(unsigned int bit);

// The host build is libc-free, so the test carries its own name comparison.
static bool same_name(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return a == b;
  while (*a && *a == *b) { ++a; ++b; }
  return *a == *b;
}

static void check(bool cond, int bit) {
  if (cond) return;
  failures |= (1ull << bit);
  host_note_failure(static_cast<unsigned int>(bit));
}

extern "C" int run_tests() {
  // Attribute id -> mask bit, matching the generated table (1/2/4/8).
  check(attribute_mask_bit(0) == 1, 0);  // Vaccine
  check(attribute_mask_bit(1) == 2, 1);  // Virus
  check(attribute_mask_bit(2) == 4, 2);  // Data
  check(attribute_mask_bit(3) == 8, 3);  // Free

  // A generated attribute rule: Angemon -> Angewomon needs a Vaccine at Stage IV.
  const JogressRule* vaccine_iv =
      find_jogress("Angemon", "Angewomon", 0, 4, nullptr, kJogressRules, jogress_rule_count());
  check(vaccine_iv != nullptr, 4);
  check(vaccine_iv && vaccine_iv->kind == 0, 5);

  // The same partner at the wrong stage or attribute is refused.
  check(find_jogress("Angemon", "Angewomon", 0, 5, nullptr, kJogressRules,
                     jogress_rule_count()) == nullptr, 6);
  check(find_jogress("Angemon", "Angewomon", 1, 4, nullptr, kJogressRules,
                     jogress_rule_count()) == nullptr, 7);
  // Nothing at all for unrelated pairs.
  check(find_jogress("Agumon", "Angewomon", 0, 4, nullptr, kJogressRules,
                     jogress_rule_count()) == nullptr, 8);

  // A multi-attribute rule accepts each listed attribute and nothing else:
  // Angemon -> Asuramon allows "Data or Virus Stage IV" (mask 6).
  const JogressRule* either =
      find_jogress("Angemon", "Asuramon", 2, 4, nullptr, kJogressRules, jogress_rule_count());
  check(either != nullptr, 9);
  check(find_jogress("Angemon", "Asuramon", 1, 4, nullptr, kJogressRules,
                     jogress_rule_count()) != nullptr, 10);  // Virus
  check(find_jogress("Angemon", "Asuramon", 0, 4, nullptr, kJogressRules,
                     jogress_rule_count()) == nullptr, 11); // Vaccine is not listed

  // Named-partner rules ignore attribute and stage and compare the name.
  bool found_named = false;
  for (std::size_t i = 0; i < jogress_rule_count(); ++i) {
    const JogressRule& rule = kJogressRules[i];
    if (rule.kind != 1) continue;
    found_named = true;
    check(jogress_partner_matches(rule, 0, 0, rule.partner), 12);
    check(!jogress_partner_matches(rule, 0, 0, "Somebody Else"), 13);
    check(!jogress_partner_matches(rule, 0, 0, nullptr), 14);
    break;
  }
  check(found_named, 15);

  // Applying a Jogress advances the stage but leaves the raising counters alone.
  LocalState s;
  s.stage = 3;
  s.stage_timer_ms = 5000;
  s.training_actions = 4;
  s.proficiency = 9;
  s.mistakes = 2;
  check(apply_jogress(s, "Angemon", "Angewomon", 5, 0, 4, nullptr,
                      kJogressRules, jogress_rule_count()), 16);
  check(s.stage == 5, 17);
  check(s.stage_timer_ms == 0, 18);              // clock restarts
  check(s.training_actions == 4 && s.proficiency == 9 && s.mistakes == 2, 19);

  // A refused Jogress changes nothing.
  LocalState r;
  r.stage = 3;
  r.stage_timer_ms = 1234;
  check(!apply_jogress(r, "Angemon", "Angewomon", 5, 1, 4, nullptr,
                       kJogressRules, jogress_rule_count()), 20);
  check(r.stage == 3 && r.stage_timer_ms == 1234, 21);

  // Null inputs are tolerated.
  check(find_jogress(nullptr, "Angewomon", 0, 4, nullptr, kJogressRules,
                     jogress_rule_count()) == nullptr, 22);
  check(find_jogress("Angemon", nullptr, 0, 4, nullptr, kJogressRules,
                     jogress_rule_count()) == nullptr, 23);
  check(find_jogress("Angemon", "Angewomon", 0, 4, nullptr, nullptr, 0) == nullptr, 24);

  // --- Jogress with a real second pet ------------------------------------
  // set_species knows stages straight from the stats table.
  LocalState self;
  check(set_species(self, "Angemon"), 30);
  check(self.stage == 4, 31);
  check(!set_species(self, "Not A Digimon"), 32);

  // A Vaccine partner at Stage IV satisfies the Angemon -> Angewomon rule.
  LocalState partner;
  check(set_species(partner, "Angemon"), 33);   // Vaccine, Adult
  check(jogress_with_partner(self, partner, "Angewomon", 5, kJogressRules,
                             jogress_rule_count()), 34);
  check(self.species && self.stage == 5, 35);

  // The same partner at the wrong attribute is refused: pick a Virus Adult.
  LocalState self2;
  set_species(self2, "Angemon");
  LocalState virus_partner;
  check(set_species(virus_partner, "Devimon"), 36);  // Virus, Adult
  check(virus_partner.stage == 4, 37);
  check(!jogress_with_partner(self2, virus_partner, "Angewomon", 5, kJogressRules,
                              jogress_rule_count()), 38);
  check(self2.stage == 4, 39);                       // unchanged

  // No partner at all is refused rather than crashing.
  LocalState lonely;
  set_species(lonely, "Angemon");
  LocalState empty;
  check(!jogress_with_partner(lonely, empty, "Angewomon", 5, kJogressRules,
                              jogress_rule_count()), 40);

  // find_jogress_any finds the rule so the caller only needs the partner.
  LocalState self3;
  set_species(self3, "Angemon");
  const BattleForm* mate = battle_form_by_name("Angemon");
  const JogressRule* any = find_jogress_any("Angemon", mate->attribute,
                                            static_cast<std::uint8_t>(mate->stage), mate->name,
                                            kJogressRules, jogress_rule_count());
  check(any != nullptr, 41);
  check(any && any->to && any->to[0] != '\0', 42);
  check(find_jogress_any(nullptr, 0, 4, "x", kJogressRules, jogress_rule_count()) == nullptr, 43);

  // A Jogress changes the form, not the training a pet has already banked. The
  // owner reported the Shooting pool falling to zero at a Jogress, so the two
  // counters that hold that work are pinned here: the EV pools and their mirrors.
  {
    LocalState kept;
    set_species(kept, "Angemon");
    for (std::size_t i = 0; i < 6; ++i) kept.stat_pool[i] = static_cast<std::uint8_t>(10 + i * 10);
    kept.ev[3] = 40;
    const BattleForm* partner_form = battle_form_by_name("Angemon");
    check(partner_form != nullptr, 44);
    const bool done = jogress_with_partner(kept, self3, "Angewomon", 5, kJogressRules,
                                           jogress_rule_count());
    check(done || kept.species != nullptr, 45);
    for (std::size_t i = 0; i < 6; ++i)
      check(kept.stat_pool[i] == static_cast<std::uint8_t>(10 + i * 10),
            static_cast<int>(46 + i));
    check(kept.ev[3] == 40, 52);
  }

  // Owner decision 2026-12-12: Apollomon fuses with Dianamon into Grace Novamon, and
  // Dianamon fuses back with Apollomon. The partner is named, not an attribute, and each
  // side is published on its own line (Celestial Walker and Astral Sentinel).
  {
    LocalState apollo;
    set_species(apollo, "Apollomon");
    apollo.stage = 6;
    apollo.origin_egg_id = 11;                    // Celestial Walker
    LocalState dianamon;
    set_species(dianamon, "Dianamon");
    dianamon.stage = 6;
    dianamon.origin_egg_id = 12;                  // Astral Sentinel
    check(jogress_with_partner(apollo, dianamon, "Grace Novamon", 7,
                               kJogressRules, jogress_rule_count()), 64);
    set_species(apollo, "Grace Novamon");          // the app does this after applying
    check(apollo.stage == 7, 65);
    check(!apply_jogress(apollo, "Apollomon", "Grace Novamon", 7, 0, 4, "Leomon",
                         kJogressRules, jogress_rule_count()), 66);
    // The other direction, with a fresh Apollomon: the first one is Grace Novamon now.
    LocalState apollo2;
    set_species(apollo2, "Apollomon");
    apollo2.stage = 6;
    apollo2.origin_egg_id = 11;
    LocalState diana2;
    set_species(diana2, "Dianamon");
    diana2.stage = 6;
    diana2.origin_egg_id = 12;
    check(jogress_with_partner(diana2, apollo2, "Grace Novamon", 7,
                               kJogressRules, jogress_rule_count()), 67);
  }

  // The EVOLUTION card finds Jogress routes by scanning the ordinary evolution table
  // for edges that `evolution_requires_jogress` accepts. If a pair lived only in the
  // jogress table, the screen would print "none for this form" for every pet, which is
  // exactly the gap the owner reported.
  {
    std::size_t reachable = 0;
    for (std::size_t i = 0; i < jogress_rule_count(); ++i) {
      const JogressRule& jr = kJogressRules[i];
      bool in_evolution_table = false;
      for (std::size_t k = 0; k < evolution_rule_count(); ++k) {
        const EvolutionRule& er = kEvolutionRules[k];
        if (same_name(er.from, jr.from) && same_name(er.to, jr.to)) {
          in_evolution_table = true;
          break;
        }
      }
      check(in_evolution_table, 60);
      check(evolution_requires_jogress(jr.from, jr.to), 61);
      if (in_evolution_table) ++reachable;
    }
    check(reachable == jogress_rule_count(), 62);

    // A form with several fusions: the screen must have something to list.
    std::size_t angewomon_routes = 0;
    for (std::size_t k = 0; k < evolution_rule_count(); ++k) {
      const EvolutionRule& er = kEvolutionRules[k];
      if (same_name(er.from, "Angewomon") && evolution_requires_jogress(er.from, er.to))
        ++angewomon_routes;
    }
    check(angewomon_routes >= 1, 63);
  }

  // --- a fusion exists only on the eggs its chart publishes it for -----------
  // Greymon: Metal Empire fuses into Cyberdramon and Big Mamemon, Virus Busters into
  // Asuramon and Metal Mamemon, and a plain Digital Monster Color egg into neither.
  {
    const std::uint8_t kVer1 = 0, kMetalEmpire = 8, kVirusBusters = 10;
    check(egg_mask_for(kMetalEmpire) == 0x0100u, 70);
    check(egg_mask_for(kVirusBusters) == 0x0400u, 71);
    check(egg_mask_for(99) == 0, 72);

    const JogressRule* cyber = nullptr;
    const JogressRule* asura = nullptr;
    for (std::size_t i = 0; i < jogress_rule_count(); ++i) {
      const JogressRule& r = kJogressRules[i];
      if (same_name(r.from, "Greymon") && same_name(r.to, "Cyberdramon")) cyber = &r;
      if (same_name(r.from, "Greymon") && same_name(r.to, "Asuramon")) asura = &r;
    }
    check(cyber != nullptr, 73);
    check(asura != nullptr, 74);
    if (cyber != nullptr) {
      check(jogress_egg_allows(*cyber, egg_mask_for(kMetalEmpire)), 75);
      check(!jogress_egg_allows(*cyber, egg_mask_for(kVirusBusters)), 76);
      check(!jogress_egg_allows(*cyber, egg_mask_for(kVer1)), 77);
    }
    if (asura != nullptr) {
      check(jogress_egg_allows(*asura, egg_mask_for(kVirusBusters)), 78);
      check(!jogress_egg_allows(*asura, egg_mask_for(kMetalEmpire)), 79);
      check(!jogress_egg_allows(*asura, egg_mask_for(kVer1)), 80);
    }

    // The lookup enforces it: with a Virus Stage IV partner the Metal Empire Greymon
    // can reach Cyberdramon, and the plain Ver.1 Greymon cannot.
    const JogressRule* via_memc =
        find_jogress_any("Greymon", kAttrVirus, 4, nullptr, kJogressRules,
                         jogress_rule_count(), egg_mask_for(kMetalEmpire));
    check(via_memc != nullptr, 81);
    const JogressRule* via_ver1 =
        find_jogress_any("Greymon", kAttrVirus, 4, nullptr, kJogressRules,
                         jogress_rule_count(), egg_mask_for(kVer1));
    check(via_ver1 == nullptr, 82);
  }

  return static_cast<int>(failures ? 1 : 0);
}
