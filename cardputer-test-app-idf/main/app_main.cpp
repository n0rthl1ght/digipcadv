#include <Arduino.h>
#include <M5Cardputer.h>
#include <M5GFX.h>
#include <SD.h>
#include <SPI.h>
#include <cstdarg>

#include "digiadv_local.h"
#include "digiadv_evolutions.h"
#include "sd_sprites.h"
#include "digiadv_backdrops.h"
#include "digiadv_jogress.h"
#include "digiadv_mode_changes.h"
#include "training_cjk_glyphs.h"
#include "digiadv_items.h"
#include "digiadv_link_build.h"   // build fingerprint, logged at boot
#include "digiadv_battle.h"  // BattleForm + battle_form_by_name
#include <Preferences.h>
#include "digiadv_original_home_icons.h"
#include "digiadv_original_line.h"
#include "digiadv_species_catalog.h"
#include "digiadv_link.h"
#include "link_net.h"
#include <cstring>

#include <esp_log.h>
#include <esp_system.h>
#include "test_app_logic.h"

namespace {
using digiadv::LocalScreen;
using digiadv::LocalState;
using digiadv::TrainingMode;
LocalState state;
extern std::uint8_t g_dirt[2];
std::uint8_t dirt_total();
cardputer_test::AppState sprite;
M5Canvas ui(&M5Cardputer.Display);
uint32_t last_frame_ms = 0;
uint32_t last_evo_ms = 0;
uint32_t last_battle_ms = 0;
bool enter_down = false;
bool space_down = false;
constexpr uint32_t kFramePeriodMs = 280;
constexpr uint32_t kHomePeriodMs = 80;
constexpr uint32_t kDirtAnimationFrameMs = 33;
constexpr uint32_t kTrainingPeriodMs = 40;
uint32_t last_home_ms = 0;
uint32_t last_training_ms = 0;
uint32_t g_last_key_activity_ms = 0;
constexpr uint32_t kDisplayIdleMs = 60u * 1000u;
bool g_keys_locked = false;
bool g_display_off = false;
uint8_t g_display_brightness = 255;
bool g_led_enabled = true;
bool g_condition_led_acknowledged = false;
uint32_t g_unlock_notice_until = 0;
float g_agility_tilt_zero = 0.0f;
bool g_agility_tilt_calibrated = false;
uint32_t g_agility_last_tilt_step_ms = 0;
uint32_t g_agility_last_keyboard_step_ms = 0;
int g_agility_keyboard_direction = 0;

enum class LedEvent : uint8_t { None, Need, Tired, Evolution, Death };
LedEvent g_led_event = LedEvent::None;
uint32_t g_led_event_start_ms = 0;
int32_t g_led_last_color = -1;
// Last energy reading, so running out is announced whichever spend did it.
uint32_t g_led_last_write_ms = 0;
bool g_led_was_indicating = false;
extern bool g_sound;
void beep_tone();
bool g_alert_beeps_active = false;
uint8_t g_alert_beeps_round = 0;
uint8_t g_alert_beeps_in_round = 0;
uint32_t g_alert_beeps_next_ms = 0;
void log_event(const char* fmt, ...);   // defined below; the evolution queue logs
void set_display_off(bool off);
void wake_display_for_led_indication();

// Stamina is exhausted exactly while there is no energy at all. Owner's rule: the alert
// stays until the first point comes back, then it goes out. It is checked as a state
// rather than a transition so a pet that reached zero while the player was away still
// shows the light when they look, instead of having fired once and been cleared.
bool stamina_exhausted() {
  return state.energy == 0;
}

bool adv_indication_active() {
  const bool condition_alert = state.injured || dirt_total() > 0;
  return M5.getBoard() == m5::board_t::board_M5CardputerADV && g_led_enabled &&
         (g_led_event != LedEvent::None ||
          (condition_alert && !g_condition_led_acknowledged));
}

void apply_display_brightness() {
  static int16_t last_applied = -1;
  // On ADV the LED is not reliably powered below full backlight. While an
  // alert is latched, keep the shared rail at full strength instead of turning
  // the panel off, because that would also cut the LED. With the LED toggle
  // off, true backlight-off remains available.
  const bool adv_alert = adv_indication_active();
  const uint8_t wanted = adv_alert ? 255 : (g_display_off ? 0 : g_display_brightness);
  if (last_applied != wanted) {
    M5Cardputer.Display.setBrightness(wanted);
    last_applied = wanted;
  }
}

void start_alert_beeps() {
  if (!g_sound) return;
  g_alert_beeps_active = true;
  g_alert_beeps_round = 0;
  g_alert_beeps_in_round = 0;
  g_alert_beeps_next_ms = millis();
}

void tick_alert_beeps() {
  if (!g_alert_beeps_active) return;
  if (!g_sound) {
    g_alert_beeps_active = false;
    return;
  }
  const uint32_t now = millis();
  if (static_cast<int32_t>(now - g_alert_beeps_next_ms) < 0) return;
  beep_tone();
  if (++g_alert_beeps_in_round < 3) {
    g_alert_beeps_next_ms = now + 140u;
    return;
  }
  g_alert_beeps_in_round = 0;
  if (++g_alert_beeps_round >= 3) {
    g_alert_beeps_active = false;
    return;
  }
  g_alert_beeps_next_ms = now + 1000u;
}

void led_event(LedEvent event) {
  // Sound remains governed by the sound setting, independently of the LED
  // toggle. The LED toggle controls only the visual alert and shared rail.
  start_alert_beeps();
  if (!g_led_enabled) return;
  if (!M5.Led.isEnabled()) {
    ESP_LOGW("digiadv", "LED event %u ignored: no RGB LED instance",
             static_cast<unsigned>(event));
    return;
  }
  // Higher-severity notifications may replace an event already in progress.
  if (event == LedEvent::Death || g_led_event == LedEvent::None ||
      event == LedEvent::Evolution || event == LedEvent::Tired ||
      g_led_event == LedEvent::Need) {
    g_led_event = event;
    g_led_event_start_ms = millis();
    g_led_last_color = -1;
    wake_display_for_led_indication();
    ESP_LOGI("digiadv", "LED event %u started", static_cast<unsigned>(event));
  }
}

void acknowledge_event_led() {
  if (M5.getBoard() == m5::board_t::board_M5CardputerADV &&
      (state.injured || dirt_total() > 0)) {
    g_condition_led_acknowledged = true;
  }
  // The stamina light is not acknowledged by a key: it stays for as long as the pet is
  // out of energy or sleeping off the exhaustion, which is exactly when the player is
  // pressing keys. It goes out by itself when the pet is up again.
  if (g_led_event == LedEvent::Tired && stamina_exhausted()) return;
  g_led_event = LedEvent::None;
  g_led_last_color = -1;
  g_led_last_write_ms = 0;
  if (M5.Led.isEnabled()) M5.Led.setAllColor(0, 0, 0);
  apply_display_brightness();
}

void tick_event_led() {
  const bool condition_alert = state.injured || dirt_total() > 0;
  if (!condition_alert) g_condition_led_acknowledged = false;
  // More mess is a new condition: an acknowledgement given for an earlier pile must not
  // keep the violet light off, or the second pet's dropping would go unnoticed.
  static std::uint8_t last_dirt_total = 0;
  const std::uint8_t dirt_now = dirt_total();
  if (dirt_now > last_dirt_total) g_condition_led_acknowledged = false;
  last_dirt_total = dirt_now;
  const bool condition_indicating = condition_alert &&
      (M5.getBoard() != m5::board_t::board_M5CardputerADV ||
       !g_condition_led_acknowledged);
  const bool indicating = g_led_event != LedEvent::None || condition_indicating;
  // A new alert must wake the panel even when the RGB indicator is switched
  // off or no LED instance exists; otherwise the owner would never see it.
  if (indicating && !g_led_was_indicating) {
    if (g_led_event == LedEvent::None) start_alert_beeps();
    wake_display_for_led_indication();
  }
  g_led_was_indicating = indicating;
  if (!M5.Led.isEnabled()) {
    apply_display_brightness();
    return;
  }
  if (!g_led_enabled) {
    if (g_led_last_color != 0) {
      M5.Led.setAllColor(0, 0, 0);
      g_led_last_color = 0;
    }
    apply_display_brightness();
    return;
  }
  const uint32_t elapsed = millis() - g_led_event_start_ms;
  uint8_t r = 0, g = 0, b = 0;
  switch (g_led_event) {
    case LedEvent::Need:
      if ((elapsed % 600) < 250) { r = 255; g = 90; }
      break;
    case LedEvent::Tired:
      // Blue for "out of stamina, the pet is sleeping now": a different colour from
      // the amber hunger call and the red death blink, so the three cannot be confused.
      if ((elapsed % 700) < 350) { b = 255; }
      break;
    case LedEvent::Evolution:
      // Keep evolution unmistakably green and continuously visible until a key
      // acknowledges it. A red component made this look amber on the tiny pixel.
      g = 255;
      break;
    case LedEvent::Death:
      if ((elapsed % 650) < 400) { r = 255; }
      break;
    case LedEvent::None:
      // Condition alerts are not acknowledged by a key: they remain until the
      // matching care action clears the condition. If both are active, alternate
      // so neither the injury nor the unclean floor is hidden indefinitely.
      if (condition_indicating && state.injured && dirt_total() > 0) {
        if ((millis() / 1200u) % 2u == 0u) { r = 255; g = 255; b = 255; }
        else { r = 220; b = 255; }
      } else if (condition_indicating && state.injured) {
        r = 255; g = 255; b = 255;
      } else if (condition_indicating && dirt_total() > 0) {
        r = 220; b = 255;
      }
      break;
  }
  const int32_t color = (static_cast<int32_t>(r) << 16) |
                        (static_cast<int32_t>(g) << 8) | b;
  apply_display_brightness();
  // Reassert the output periodically as well as on transitions. The first
  // Cardputer has been observed to stop reflecting later dirt-state changes
  // even though the application state advances; this also recovers if the
  // LED peripheral/controller silently drops a write.
  const uint32_t now = millis();
  if (color != g_led_last_color || now - g_led_last_write_ms >= 500u) {
    M5.Led.setAllColor(r, g, b);
    g_led_last_color = color;
    g_led_last_write_ms = now;
  }
}

// Fallbacks only: the live values come from M5Unified's per-board pin table, so
// the same image runs on the Cardputer and the Cardputer ADV. They happen to
// share the SD pins today; the fallback is what happens when detection fails.
constexpr int kSdSck = 40, kSdMiso = 39, kSdMosi = 14, kSdCs = 12;
constexpr uint16_t GREEN = 0x87E0, PALE = 0xDFFF, CYAN = 0x07FF, DIM = 0x7BEF, YELLOW = 0xFFE0;
constexpr uint8_t kHidLeft = 0x50, kHidRight = 0x4f, kHidDown = 0x51, kHidUp = 0x52;
// Declared up here because the debug dump, which is defined early, reports it.
const char* board_name();
constexpr uint8_t kHidEscape = 0x29;

// Evolution is a full-screen sequence on the original: a blue field with thin
// scan lines and drifting dashes, a black title bar with yellow text, the pet in
// the middle and a progress bar with a percentage at the bottom. The bar runs to
// 100%, the title switches to the completion text, and Home returns with a
// "database updated" line. Timings are from the owner's capture: roughly 3.5 s of
// progress and about a second of the completed state.
struct EvoFx {
  bool active = false;
  bool started = false;
  bool death = false;
  // The second pet can evolve while the player is looking at the first one; the screen
  // then has to say whose evolution it is showing.
  bool from_partner = false;
  // Freeze the chosen lineage for the death animation before the live state is reset.
  std::uint8_t death_egg_id = 0xFF;
  std::uint32_t start_ms = 0;
  char from[28] = {0};
  char to[28] = {0};
  std::uint8_t to_stage = 0;
} g_evo;

// Two evolutions can land at once: both pets aged into a new form on the same
// tick, or a hatch and an evolution in the same second. One animation slot is not
// enough, and overwriting it silently dropped the second change. Requests are
// queued instead and played one after another: closing a window starts the next.
struct EvoRequest {
  char from[28] = {0};
  char to[28] = {0};
  std::uint8_t to_stage = 0;
  bool death = false;
  std::uint8_t death_egg_id = 0xFF;
  bool from_partner = false;
};
constexpr int kEvoQueueLen = 4;
EvoRequest g_evo_queue[kEvoQueueLen];
int g_evo_queue_head = 0;
int g_evo_queue_count = 0;

void evo_start_request(const EvoRequest& request) {
  g_evo.from_partner = request.from_partner;
  g_evo.death = request.death;
  g_evo.death_egg_id = request.death_egg_id;
  snprintf(g_evo.from, sizeof(g_evo.from), "%s", request.from);
  snprintf(g_evo.to, sizeof(g_evo.to), "%s", request.to);
  g_evo.to_stage = request.to_stage;
  g_evo.start_ms = millis();
  g_evo.active = true;
  g_evo.started = false;   // the main loop starts it once the home screen is up
}

// Adds a request and, when nothing is playing, starts it immediately.
void evo_enqueue(const char* from, const char* to, std::uint8_t to_stage,
                 bool death = false, std::uint8_t death_egg_id = 0xFF,
                 bool from_partner = false) {
  EvoRequest request;
  snprintf(request.from, sizeof(request.from), "%s", from != nullptr ? from : "");
  snprintf(request.to, sizeof(request.to), "%s", to != nullptr ? to : "");
  request.to_stage = to_stage;
  request.death = death;
  request.death_egg_id = death_egg_id;
  request.from_partner = from_partner;
  if (!g_evo.active && g_evo_queue_count == 0) {
    evo_start_request(request);
    return;
  }
  // Full queue: drop the oldest waiting entry rather than lose the newest change.
  if (g_evo_queue_count == kEvoQueueLen) {
    g_evo_queue_head = (g_evo_queue_head + 1) % kEvoQueueLen;
    --g_evo_queue_count;
  }
  const int slot = (g_evo_queue_head + g_evo_queue_count) % kEvoQueueLen;
  g_evo_queue[slot] = request;
  ++g_evo_queue_count;
  log_event("evolution queued (%s -> %s), %d waiting", request.from,
            request.to[0] ? request.to : "death", g_evo_queue_count);
}

// Called when a window is closed: plays whatever was waiting behind it.
bool evo_play_next_queued() {
  if (g_evo_queue_count == 0) return false;
  const EvoRequest request = g_evo_queue[g_evo_queue_head];
  g_evo_queue_head = (g_evo_queue_head + 1) % kEvoQueueLen;
  --g_evo_queue_count;
  evo_start_request(request);
  log_event("evolution dequeued (%s -> %s), %d left", request.from,
            request.to[0] ? request.to : "death", g_evo_queue_count);
  return true;
}
// Measured from the capture: 42 % -> 97 % took 4.0 s (frames sampled at 4 fps),
// which is 13.75 %/s and therefore about 7 s for the full 0 -> 100. The bar starts
// empty and climbs continuously; the recorded video only begins at 42 % because
// the recording started mid-sequence.
// Owner, 2026-11-18: "время слишком мало даётся". The sequence was seven seconds,
// which reads as a flicker; it is now fourteen with a three second hold on the new
// form. The phase split is proportional (35 / 55 / 100), so the shape of the
// animation is unchanged — only its pace.
// Recovered from the original: the animation is 1600 ms of "signal analysis", then a
// brief hold showing the new form. It was 14 s + 3 s, which is four times too slow
// and a completely different design.
// The device's readout is 1600 ms. The owner asked for more time to see it, so the
// field runs 4000 ms; the shape and colours stay the device's, only the pacing is ours.
constexpr std::uint32_t kEvoRunMs = 4000;
extern std::uint16_t g_sd_sprite[digiadv_sd::kSpriteSize * digiadv_sd::kSpriteSize];
bool load_species_frame(const char* name, int frame);
void egg_unlock_screen();

// Species names are matched exactly, without libc: the model compares with the same
// rule, and a near-miss here would list another form's branches.
bool same_species_name(const char* a, const char* b) {
  if (a == nullptr || b == nullptr) return false;
  while (*a != '\0' && *a == *b) { ++a; ++b; }
  return *a == *b;
}

// The Jogress entry behind an evolution edge, or null when the edge is an ordinary
// evolution. The egg binding lives on the Jogress rule, not on the edge.
const digiadv::JogressRule* jogress_rule_for(const char* from, const char* to) {
  for (std::size_t i = 0; i < digiadv::jogress_rule_count(); ++i) {
    const digiadv::JogressRule& r = digiadv::kJogressRules[i];
    if (same_species_name(r.from, from) && same_species_name(r.to, to)) return &r;
  }
  return nullptr;
}

int line_stage_for_species(const char* species) {
  if (species == nullptr || digiadv::is_egg_species(species)) return 0;
  for (std::size_t i = 0; i < digiadv::species_count(); ++i) {
    if (strcmp(species, digiadv::kSpeciesCatalog[i].name) == 0) {
      return digiadv::kSpeciesCatalog[i].stage < 7
          ? static_cast<int>(digiadv::kSpeciesCatalog[i].stage) : 0;
    }
  }
  return 0;
}

bool format_link_evolution_requirement(char* out, std::size_t out_size,
                                       const digiadv::EvolutionRule& rule) {
  if (rule.link_min == 0 && rule.link_max == 0) return false;
  if (rule.link_max >= 999) {
    snprintf(out, out_size, " online/form %u+", static_cast<unsigned>(rule.link_min));
  } else {
    snprintf(out, out_size, " online/form %u-%u", static_cast<unsigned>(rule.link_min),
             static_cast<unsigned>(rule.link_max));
  }
  return true;
}

bool format_slot_evolution_requirement(char* out, std::size_t out_size,
                                       const digiadv::EvolutionRule& rule) {
  if (rule.slot_index == 0) return false;
  const unsigned battles_required = rule.slot_index == 6 ? 1u : 5u;
  if (rule.slot_state != 0) {
    snprintf(out, out_size, " online total %u+", battles_required);
  } else {
    snprintf(out, out_size, " online total <%u", battles_required);
  }
  return true;
}

bool format_jogress_evolution_requirement(char* out, std::size_t out_size,
                                         const digiadv::EvolutionRule& rule) {
  for (std::size_t i = 0; i < digiadv::jogress_rule_count(); ++i) {
    const digiadv::JogressRule& jogress = digiadv::kJogressRules[i];
    if (strcmp(jogress.from, rule.from) != 0 || strcmp(jogress.to, rule.to) != 0) continue;
    if (jogress.kind == 1) {
      snprintf(out, out_size, " Jogress %.24s", jogress.partner);
    } else {
      char attrs[17] = "";
      if ((jogress.attributes & 1u) != 0) strlcat(attrs, "Vaccine", sizeof(attrs));
      if ((jogress.attributes & 2u) != 0) strlcat(attrs, attrs[0] ? "/Virus" : "Virus", sizeof(attrs));
      if ((jogress.attributes & 4u) != 0) strlcat(attrs, attrs[0] ? "/Data" : "Data", sizeof(attrs));
      if ((jogress.attributes & 8u) != 0) strlcat(attrs, attrs[0] ? "/Free" : "Free", sizeof(attrs));
      const char* stage = jogress.stage == 4 ? "IV" :
                          jogress.stage == 5 ? "V" :
                          jogress.stage == 6 ? "VI" : nullptr;
      if (stage != nullptr) {
        snprintf(out, out_size, " Jogress %s Stage %s", attrs, stage);
      } else {
        snprintf(out, out_size, " Jogress %s Stage %u", attrs,
                 static_cast<unsigned>(jogress.stage));
      }
    }
    return true;
  }
  return false;
}

std::uint16_t evo_lighten(std::uint16_t colour, unsigned amount) {
  const unsigned r = (colour >> 11) & 0x1Fu;
  const unsigned g = (colour >> 5) & 0x3Fu;
  const unsigned b = colour & 0x1Fu;
  const unsigned nr = r + (31u - r) * amount / 100u;
  const unsigned ng = g + (63u - g) * amount / 100u;
  const unsigned nb = b + (31u - b) * amount / 100u;
  return static_cast<std::uint16_t>((nr << 11) | (ng << 5) | nb);
}

void draw_evo_source(const char* species, unsigned dissolve, unsigned glow, int frame) {
  const bool from_egg = digiadv::is_egg_species(species);
  // Egg variants have their own SD art too. Prefer the selected egg's species
  // sprite; the embedded generic Digitama is only a fallback if that art is absent.
  const bool external = load_species_frame(species, frame);
  const int line_stage = from_egg ? 0 : line_stage_for_species(species);
  const char* fallback = digiadv::kOriginalLineSprites[line_stage];
  constexpr int kSpriteSize = 32;
  // Remove pixels in a spatially distributed order. A shrinking circular clip
  // makes the whole silhouette look like it is being scaled down, even though
  // the sprite pixels themselves stay 1:1. Keep the sprite's footprint fixed
  // and dissolve individual pixels instead.
  const unsigned threshold = dissolve * 1024u / 100u;
  for (int y = 0; y < kSpriteSize; ++y) {
    for (int x = 0; x < kSpriteSize; ++x) {
      const unsigned rank = (static_cast<unsigned>(x) * 73u +
                             static_cast<unsigned>(y) * 151u +
                             static_cast<unsigned>(x * y) * 29u) & 1023u;
      if (rank < threshold) continue;
      const std::uint16_t source = external
          ? g_sd_sprite[y * kSpriteSize + x]
          : digiadv::original_line_color(fallback[y * kSpriteSize + x]);
      if (external && source == digiadv_sd::kTransparentKey) continue;
      if (!external && source == 0) continue;
      const bool edge = rank < threshold + 72u;
      const std::uint16_t colour = edge ? evo_lighten(source, glow / 2u + 45u)
                                        : evo_lighten(source, glow);
      ui.fillRect(88 + x * 2, 44 + y * 2, 2, 2, colour);
    }
  }
}

const char* g_message = nullptr;
std::uint32_t g_message_until = 0;

void set_message(const char* text, std::uint32_t ms) {
  g_message = text;
  g_message_until = millis() + ms;
}
void set_display_off(bool off) {
  // Cardputer ADV shares DISP_BL with the RGB LED power rail. Keep the full
  // display/backlight awake while an alert is latched; turning it off would
  // cut power to the LED as well.
  if (off && adv_indication_active()) return;
  if (g_display_off == off) return;
  g_display_off = off;
  apply_display_brightness();
}
void wake_display_for_led_indication() {
  g_last_key_activity_ms = millis();
  if (g_display_off) set_display_off(false);
  else apply_display_brightness();
}
void update_display_idle() {
  if (adv_indication_active()) {
    if (g_display_off) set_display_off(false);
    return;
  }
  if (!g_display_off && millis() - g_last_key_activity_ms >= kDisplayIdleMs) {
    set_display_off(true);
  }
}
constexpr uint8_t kHidBackspace = 0x2a;

void text(int x, int y, const char* v, uint16_t c = PALE) { ui.setTextColor(c, TFT_BLACK); ui.setCursor(x, y); ui.print(v); }
void training_cjk_text(int x, int y, const char* s, uint16_t colour) {
  ui.setTextSize(1);
  ui.setTextColor(colour, TFT_BLACK);
  while (*s) {
    const auto b0 = static_cast<std::uint8_t>(s[0]);
    if (b0 < 0x80) {
      ui.setCursor(x, y + 2);
      ui.write(b0);
      x += b0 == ' ' ? 6 : 6;
      ++s;
      continue;
    }
    if ((b0 & 0xF0u) == 0xE0u && s[1] && s[2]) {
      const std::uint32_t code = ((b0 & 0x0Fu) << 12) |
          ((static_cast<std::uint8_t>(s[1]) & 0x3Fu) << 6) |
          (static_cast<std::uint8_t>(s[2]) & 0x3Fu);
      const training_cjk::Glyph* glyph = nullptr;
      for (const auto& candidate : training_cjk::kGlyphs) {
        if (candidate.code == code) { glyph = &candidate; break; }
      }
      if (glyph) {
        for (int row = 0; row < 12; ++row) {
          for (int col = 0; col < 12; ++col) {
            if ((glyph->rows[row] & (1u << (11 - col))) != 0) {
              ui.drawPixel(x + col, y + row, colour);
            }
          }
        }
      }
      x += 12;
      s += 3;
    } else {
      ++s;
    }
  }
}
// Measured alignment. The datum API only applies to drawString, so a cursor-based
// print ignored it and every "right aligned" string started at the right edge.
void text_right(int right_x, int y, const char* v, uint16_t c = PALE) {
  text(right_x - ui.textWidth(v), y, v, c);
}
void text_center(int center_x, int y, const char* v, uint16_t c = PALE) {
  text(center_x - ui.textWidth(v) / 2, y, v, c);
}
// Draws one string inside a fixed box. A name wider than its half used to run into the
// neighbouring name, which in a link fight means two long species names printed over
// each other. Here the text is clipped to the box and, when it does not fit, sweeps
// from the start of the box to its end: hold, travel, hold, start over.
void text_marquee(int x, int y, int width, const char* v, uint16_t c, bool right_aligned) {
  const int total = ui.textWidth(v);
  if (total <= width) {
    if (right_aligned) text_right(x + width, y, v, c);
    else text(x, y, v, c);
    return;
  }
  constexpr std::uint32_t kHoldMs = 700u;
  constexpr int kSpeedPxPerSec = 32;
  const int travel = total - width + 16;   // a small gap before it loops back
  const std::uint32_t travel_ms =
      static_cast<std::uint32_t>(travel) * 1000u / static_cast<std::uint32_t>(kSpeedPxPerSec);
  const std::uint32_t cycle = 2u * kHoldMs + travel_ms;
  const std::uint32_t phase = millis() % cycle;
  int offset = 0;
  if (phase >= kHoldMs) {
    const std::uint32_t moving = phase - kHoldMs;
    offset = moving >= travel_ms ? travel
                                 : static_cast<int>(moving * kSpeedPxPerSec / 1000u);
  }
  int pen = 0;
  for (const char* ch = v; *ch; ++ch) {
    const char glyph[2] = {*ch, '\0'};
    const int w = ui.textWidth(glyph);
    const int draw_x = x + pen - offset;
    if (draw_x + w > x && draw_x < x + width) text(draw_x, y, glyph, c);
    pen += w;
  }
}
void text_big(int x, int y, const char* v, uint16_t c) {
  ui.setTextSize(2);
  ui.setTextColor(c, TFT_BLACK);
  ui.setCursor(x, y);
  ui.print(v);
  ui.setTextSize(1);
}
void draw_question_mark(int x, int y, int size) {
  ui.fillRoundRect(x, y, size, size, 5, 0x2104);
  ui.drawRoundRect(x, y, size, size, 5, DIM);
  constexpr int kQuestionScale = 4;
  constexpr int kBaseFontHeight = 8;
  ui.setTextSize(kQuestionScale);
  ui.setTextColor(YELLOW, 0x2104);
  const int width = ui.textWidth("?");
  const int height = kBaseFontHeight * kQuestionScale;
  ui.setCursor(x + (size - width) / 2, y + (size - height) / 2);
  ui.print("?");
  ui.setTextSize(1);
}

void textf(int x, int y, uint16_t c, const char* fmt, ...) { char b[96]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a); text(x, y, b, c); }
// Fixed-width font marquee: a window of characters that slides one character at
// a time when the label is wider than its slot, instead of wrapping onto the row
// below. Long species names ("Metal Greymon (Virus)") otherwise ran over the
// opponent's attribute line in the battle intro.
void text_marquee(int x, int y, int width, const char* v, uint16_t c) {
  if (v == nullptr || width <= 0) return;
  constexpr int kCharWidth = 6;
  const int fits = width / kCharWidth;
  const int len = static_cast<int>(strlen(v));
  if (len <= fits || fits <= 0) {
    // A label that fits is centred in its slot; only the sliding window starts at
    // the left edge, because it fills the whole width anyway.
    text_center(x + width / 2, y, v, c);
    return;
  }
  const int last = len - fits;
  constexpr int kHoldSteps = 3;      // pause on both ends so the name reads whole
  const int cycle = last + 2 * kHoldSteps;
  const int step = static_cast<int>((millis() / 350u) % static_cast<std::uint32_t>(cycle));
  const int start = step < kHoldSteps ? 0
      : (step - kHoldSteps > last ? last : step - kHoldSteps);
  char window[40];
  const int count = fits < 39 ? fits : 39;
  int i = 0;
  for (; i < count && start + i < len; ++i) window[i] = v[start + i];
  window[i] = '\0';
  text(x, y, window, c);
}

// Same sliding window, but anchored left: for a value that follows a label, centring
// it inside the leftover space reads as a mistake.
void text_marquee_left(int x, int y, int width, const char* v, uint16_t c) {
  if (v == nullptr || width <= 0) return;
  constexpr int kCharWidth = 6;
  if (static_cast<int>(strlen(v)) <= width / kCharWidth) {
    text(x, y, v, c);
    return;
  }
  text_marquee(x, y, width, v, c);
}

void textf_right(int right_x, int y, uint16_t c, const char* fmt, ...) { char b[96]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a); text_right(right_x, y, b, c); }
// HH:MM:SS. Nothing in this game lives past 99 hours, so the hours field is
// capped there deliberately instead of overflowing into a wider format.
void format_clock_label(char* out, std::size_t out_size, std::uint32_t seconds) {
  std::uint32_t hours = seconds / 3600u;
  if (hours > 99u) hours = 99u;
  snprintf(out, out_size, "%02u:%02u:%02u", static_cast<unsigned>(hours),
           static_cast<unsigned>((seconds / 60u) % 60u), static_cast<unsigned>(seconds % 60u));
}
void format_duration_label(char* out, std::size_t out_size, std::uint32_t seconds) {
  if (seconds >= 3600u) {
    const std::uint32_t hours = seconds / 3600u;
    const std::uint32_t minutes = (seconds % 3600u) / 60u;
    if (minutes != 0) snprintf(out, out_size, "%luh%02lum",
                               static_cast<unsigned long>(hours),
                               static_cast<unsigned long>(minutes));
    else snprintf(out, out_size, "%luh", static_cast<unsigned long>(hours));
  } else if (seconds >= 60u) {
    const std::uint32_t minutes = seconds / 60u;
    const std::uint32_t remainder = seconds % 60u;
    if (remainder != 0) snprintf(out, out_size, "%lum%02lus",
                                 static_cast<unsigned long>(minutes),
                                 static_cast<unsigned long>(remainder));
    else snprintf(out, out_size, "%lum", static_cast<unsigned long>(minutes));
  } else {
    snprintf(out, out_size, "%lus", static_cast<unsigned long>(seconds));
  }
}
void top(const char* l, const char* r = "", int rule_y = 16) {
  ui.fillScreen(TFT_BLACK);
  // The training screen's own renderer puts its rule at y=17 spanning x=4..236; other screens
  // keep the older full-width rule so they do not shift.
  if (rule_y == 17) {
    ui.drawFastHLine(4, 17, 232, DIM);
  } else {
    ui.drawFastHLine(0, rule_y, 240, DIM);
  }
  text(4, 3, l, CYAN);
  if (r[0] != '\0') text_right(236, 3, r, PALE);
}
void top_with_slot(const char* l, const char* r, unsigned slot,
                   int rule_y = 16) {
  ui.fillScreen(TFT_BLACK);
  if (rule_y == 17) ui.drawFastHLine(4, 17, 232, DIM);
  else ui.drawFastHLine(0, rule_y, 240, DIM);
  text(4, 3, slot == 0 ? "DIGI://01" : "DIGI://02", CYAN);
  text(62, 3, l, CYAN);
  if (r[0] != '\0') text_right(236, 3, r, PALE);
}
void wifi_icon(int x, int y, uint16_t colour) {
  static constexpr uint16_t kRows[6] = {
      0b001111000, 0b010000100, 0b100000010,
      0b001001000, 0b000110000, 0b000110000};
  for (int row = 0; row < 6; ++row) {
    for (int col = 0; col < 9; ++col) {
      if (kRows[row] & (1u << (8 - col))) ui.drawPixel(x + col, y + row, colour);
    }
  }
}
void wifi_badge(int x, int y) {
  const bool connected = cardputer_test::wifi_joined();
  wifi_icon(x, y, connected ? GREEN : DIM);
  text(x + 10, y, connected ? "ON" : "OFF", connected ? CYAN : RED);
}
void footer(const char* v) { ui.drawFastHLine(0, 119, 240, DIM); text(4, 123, v, PALE); }
void frame(int x, int y, int w, int h, uint16_t c = GREEN) { ui.drawRect(x, y, w, h, c); }
void bar(int x, int y, int w, int value, uint16_t c = GREEN) { ui.drawRect(x, y, w, 6, DIM); const int f = (w - 2) * value / 100; if (f > 0) ui.fillRect(x + 1, y + 1, f, 4, c); }
void draw_pixel_icon(const std::uint8_t rows[8], int x, int y, uint16_t c) {
  for (int row = 0; row < 8; ++row) {
    for (int col = 0; col < 8; ++col) {
      if (rows[row] & (0x80u >> col)) ui.fillRect(x + col, y + row, 1, 1, c);
    }
  }
}
void training_icon(unsigned mode, int x, int y, uint16_t c) {
  // 8x8 pixel glyphs transcribed from the owner's original-screen captures.
  static constexpr std::uint8_t kGlyphs[6][8] = {
      {0x18,0x5A,0x3C,0x7E,0x3C,0x5A,0x18,0x00},
      {0x00,0x66,0x66,0x7E,0x7E,0x66,0x66,0x00},
      {0x7E,0x42,0x42,0x42,0x24,0x24,0x18,0x00},
      {0x18,0x3C,0x5A,0xFF,0x18,0x18,0x18,0x00},
      {0x3C,0x42,0x5A,0x5A,0x42,0x42,0x3C,0x00},
      {0x18,0x18,0x1C,0x1E,0x3F,0x7F,0x3E,0x00},
  };
  draw_pixel_icon(kGlyphs[mode % 6u], x, y, c);
}
void item_icon(const digiadv::ItemDef& item, int x, int y, uint16_t c) {
  // Shapes are 1-bit, 8x8 transcriptions of the owner's original menu icons:
  // food, a medicine case, and two distinct potion bottles.
  static constexpr std::uint8_t kMeat[8] =
      {0x00,0x18,0x3C,0x7E,0xFF,0x7E,0x3C,0x18};
  static constexpr std::uint8_t kLargeMeat[8] =
      {0x18,0x3C,0x7E,0xFF,0xFF,0x7E,0x3C,0x66};
  static constexpr std::uint8_t kMeal[8] =
      {0x00,0x18,0x00,0x7E,0x7E,0x3C,0x18,0x00};
  static constexpr std::uint8_t kMedicine[8] =
      {0x00,0x18,0x3C,0x7E,0xFF,0x7E,0x66,0x00};
  static constexpr std::uint8_t kPotion[8] =
      {0x18,0x18,0x3C,0x7E,0x7E,0x7E,0x3C,0x18};
  static constexpr std::uint8_t kHpPotion[8] =
      {0x18,0x18,0x3C,0x7E,0x7E,0x7E,0x3C,0x18};
  const std::uint8_t* glyph = nullptr;
  uint16_t icon_colour = c;
  const bool selected = c == TFT_BLACK;
  if (item.potion == 0) {
    if (item.fullness >= 60) glyph = kLargeMeat;
    else if (item.fullness >= 40) glyph = kMeal;
    else glyph = kMeat;
    if (!selected) icon_colour = item.fullness >= 40 ? 0x9FBF : 0xF6C5;
  } else if (item.hp_restore != 0) {
    glyph = kHpPotion;
  } else if (item.potion == 4) {
    glyph = kMedicine;
    if (!selected) icon_colour = 0xFFE0;
  } else if (item.potion == 2) {
    glyph = kMedicine;
    if (!selected) icon_colour = 0x9FBF;
  } else {
    glyph = kPotion;
  }
  draw_pixel_icon(glyph, x, y, icon_colour);
  // The source medicine glyph is a first-aid case, not a standalone plus.
  if (glyph == kMedicine) {
    const uint16_t cross = selected ? TFT_BLACK : 0xF7DE;
    ui.fillRect(x + 3, y + 2, 2, 4, cross);
    ui.fillRect(x + 2, y + 3, 4, 2, cross);
  } else if (glyph == kHpPotion) {
    const uint16_t cross = selected ? TFT_BLACK : 0xF7DE;
    ui.fillRect(x + 3, y + 4, 2, 3, cross);
    ui.fillRect(x + 2, y + 5, 4, 1, cross);
  }
}
int line_stage_for(const digiadv::LocalState& pet) {
  return pet.stage < 7 ? static_cast<int>(pet.stage) : 0;
}
int line_stage() { return line_stage_for(state); }
void original_line_sprite_at_stage(int stage, int x, int y, int scale = 1,
                                   bool mirror_x = false) {
  if (stage < 0 || stage >= 7) stage = 0;
  const char* pixels = digiadv::kOriginalLineSprites[stage];
  for (int row = 0; row < 32; ++row) for (int col = 0; col < 32; ++col) {
    const int source_col = mirror_x ? 31 - col : col;
    const uint16_t color = digiadv::original_line_color(pixels[row * 32 + source_col]);
    if (color) ui.fillRect(x + col * scale, y + row * scale, scale, scale, color);
  }
}
void original_line_sprite(int x, int y, int scale = 1) {
  original_line_sprite_at_stage(line_stage(), x, y, scale);
}
// SD sprite path: the firmware derives the file name from the species name the
// same way tools/build_sd_sprites.py does, so no 390-entry table is embedded.
std::uint16_t g_sd_sprite[digiadv_sd::kSpriteSize * digiadv_sd::kSpriteSize];
namespace {
constexpr std::size_t kBattleSpriteCacheEntries = 4;
struct SdSpriteCacheEntry {
  bool valid = false;
  int frame = -1;
  char species[64] = {};
  std::uint16_t pixels[digiadv_sd::kSpriteSize * digiadv_sd::kSpriteSize] = {};
};
SdSpriteCacheEntry g_sd_sprite_cache[kBattleSpriteCacheEntries];
std::uint16_t g_sd_sprite_mirrored[digiadv_sd::kSpriteSize * digiadv_sd::kSpriteSize];
std::size_t g_sd_sprite_cache_next = 0;

const std::uint16_t* cached_sd_sprite(const char* species, int frame) {
  if (!species) return nullptr;
  for (auto& entry : g_sd_sprite_cache) {
    if (entry.valid && entry.frame == frame && std::strcmp(entry.species, species) == 0)
      return entry.pixels;
  }
  auto& entry = g_sd_sprite_cache[g_sd_sprite_cache_next++ % kBattleSpriteCacheEntries];
  if (!digiadv_sd::load_frame(species, frame, entry.pixels)) return nullptr;
  std::snprintf(entry.species, sizeof(entry.species), "%s", species);
  entry.frame = frame;
  entry.valid = true;
  return entry.pixels;
}
}  // namespace

bool draw_sd_sprite(const char* species, int x, int y, int frame, bool mirror_x = false) {
  if (!species || !sprite.sd_available) return false;
  const std::uint16_t* pixels = cached_sd_sprite(species, frame);
  if (!pixels && frame == 1) pixels = cached_sd_sprite(species, 0);
  if (!pixels) return false;
  constexpr int size = static_cast<int>(digiadv_sd::kSpriteSize);
  if (mirror_x) {
    for (int row = 0; row < size; ++row) {
      for (int col = 0; col < size; ++col) {
        g_sd_sprite_mirrored[row * size + col] = pixels[row * size + size - 1 - col];
      }
    }
    pixels = g_sd_sprite_mirrored;
  }
  // Sprite files are RGB565 little-endian, just like the background pack. Bulk
  // TFT blits need byte swapping on this panel; otherwise red/blue channels trade
  // places and the fighters' palette looks wrong compared with per-pixel UI art.
  ui.setSwapBytes(true);
  ui.pushImage(x, y, size, size, pixels, digiadv_sd::kTransparentKey);
  ui.setSwapBytes(false);
  return true;
}
int sprite_frame() { return static_cast<int>((millis() / 600u) & 1u); }

// Second pet slot. Digiflip keeps two full pets (pets[2]) with slot helpers and a
// "mate" accessor; we do the same with one extra state and the species name each
// pet already carries, because Jogress needs a real partner beside ours.
digiadv::LocalState partner;
bool partner_active = false;
int g_sleep_pet_x[2] = {-1, -1};                  // x frozen per slot while a pet sleeps

// Sets the partner slot from a species name; false when the name is unknown.
bool set_partner(const char* name) {
  if (!digiadv::is_egg_species(name)) return false;   // partners start as Digitama
  digiadv::LocalState fresh;
  // Keep the selected egg's identity just like the primary slot. set_species()
  // alone leaves origin_egg_id unset, so a partner that later died always fell
  // back to the generic embedded Digitama instead of its own egg art.
  if (!digiadv::choose_egg(fresh, name)) return false;
  partner = fresh;
  partner.pet_walk_rng = esp_random();
  partner_active = true;
  return true;
}

// Owner decision: the player picks which pet is active, because both must be
// developable. `state` is always the ACTIVE pet and `partner` the other one, so
// every screen and action keeps working unchanged; switching swaps the two.
std::uint8_t active_slot = 0;

void switch_pet() {
  if (!partner_active) return;
  // UI fields live inside LocalState, so they must survive the swap.
  const LocalScreen screen = state.screen;
  const std::size_t cursor = state.cursor;
  const std::uint8_t status_page = state.status_page;
  const std::size_t catalog_cursor = state.catalog_cursor;
  const std::size_t care_item = state.care_item;
  const std::size_t bag_item = state.bag_item;
  const bool paused = state.paused;

  digiadv::LocalState tmp = state;
  state = partner;
  partner = tmp;

  state.screen = screen;
  state.cursor = cursor;
  state.status_page = status_page;
  state.catalog_cursor = catalog_cursor;
  state.care_item = care_item;
  state.bag_item = bag_item;
  state.paused = paused;
  partner.screen = LocalScreen::Home;
  active_slot = static_cast<std::uint8_t>(active_slot ^ 1u);
  // Neither pet's position travels with the swap: lanes belong to the slots, so the
  // pet you switch away from stays exactly where it stood, and switching back finds it
  // there again. The old code swapped pet_left_milli between lanes and each lane clamps
  // to its own range, which is what scattered them.
  g_sleep_pet_x[0] = -1;
  g_sleep_pet_x[1] = -1;
}

// --- sound -------------------------------------------------------------------
// The original only exposes "sound on/off" (its strings say exactly that), and the
// owner remembers a single sound, so there is one beep rather than a tone bank.
// Frequency: the only tone literal found anywhere in the app image is a single
// 1000.0 float, so 1000 Hz is used as a candidate rather than an invented number.
// Duration remains our choice; no source publishes it.
bool g_sound = true;
bool g_debug = false;   // deliberately not persisted: the original keeps it per session

// --- logging ----------------------------------------------------------------
// The original exposes "log" / "log 1~4" and a "saveinfo" diagnostic. Every
// notable event is mirrored to the SD card so a session can be inspected after the
// fact, and kept in a small ring buffer for the on-device report.
constexpr int kLogRing = 32;
constexpr int kLogLen = 78;
char g_log_ring[kLogRing][kLogLen];
int g_log_count = 0;
int g_log_next = 0;

void log_event(const char* fmt, ...) {
  char body[64];
  va_list a;
  va_start(a, fmt);
  vsnprintf(body, sizeof(body), fmt, a);
  va_end(a);

  snprintf(g_log_ring[g_log_next], kLogLen, "%lu %s", static_cast<unsigned long>(millis()), body);
  g_log_next = (g_log_next + 1) % kLogRing;
  if (g_log_count < kLogRing) ++g_log_count;

  if (!sprite.sd_available) return;
  if (!SD.exists("/DigiADV/logs")) SD.mkdir("/DigiADV/logs");
  File file = SD.open("/DigiADV/logs/session.log", FILE_APPEND);
  if (!file) return;
  file.printf("%lu %s\n", static_cast<unsigned long>(millis()), body);
  file.close();
}

// The model has no console of its own: a settled training run hands its numbers
// here and the firmware owns the formatting.
void log_training_award(std::uint8_t mode, std::uint8_t ev_gain, std::uint8_t pool,
                        std::uint8_t stat) {
  log_event("train mode %u ev +%u pool %u stat %u", static_cast<unsigned>(mode),
            static_cast<unsigned>(ev_gain), static_cast<unsigned>(pool),
            static_cast<unsigned>(stat));
}

// saveinfo: write the save record and the log tail next to the logs.
void save_info() {
  log_event("saveinfo requested");
  if (!sprite.sd_available) {
    log_event("saveinfo: no SD card");
    return;
  }
  if (!SD.exists("/DigiADV/logs")) SD.mkdir("/DigiADV/logs");
  File file = SD.open("/DigiADV/logs/saveinfo.txt", FILE_WRITE);
  if (!file) {
    log_event("saveinfo: open failed");
    return;
  }
  std::uint8_t buffer[digiadv::kSaveSize];
  const std::size_t written = digiadv::serialize_state(state, buffer, sizeof(buffer));
  file.printf("DigiADV saveinfo\n");
  file.printf("record bytes=%u version=%u\n", static_cast<unsigned>(written),
              static_cast<unsigned>(digiadv::kSaveVersion));
  for (std::size_t i = 0; i < written; ++i) {
    file.printf("%02x", buffer[i]);
    if ((i % 16) == 15) file.printf("\n");
  }
  file.printf("\n");
  file.printf("stage=%u species=%s hp=%u en=%u hearts=%u/%u\n",
              static_cast<unsigned>(state.stage), state.species ? state.species : "-",
              static_cast<unsigned>(state.hp), static_cast<unsigned>(state.energy),
              state.hunger_hearts, state.strength_hearts);
  file.printf("mistakes=%u stress=%u prof=%u trainings=%u injuries=%u\n",
              static_cast<unsigned>(state.mistakes), static_cast<unsigned>(state.stress),
              static_cast<unsigned>(state.proficiency), state.training_actions,
              static_cast<unsigned>(state.injuries));
  file.printf("wins=%u battles=%u link=%u slots=%u trait=%u gate=%lus\n",
              static_cast<unsigned>(state.wins), static_cast<unsigned>(state.battles),
              static_cast<unsigned>(state.link_battles),
              static_cast<unsigned>(state.slots_unlocked),
              static_cast<unsigned>(state.trait_power),
              static_cast<unsigned long>(digiadv::gate_info(state.stage).seconds));
  const std::uint64_t total = SD.totalBytes();
  const std::uint64_t used = SD.usedBytes();
  file.printf("sd total=%llu used=%llu partner=%u debug=%u\n",
              static_cast<unsigned long long>(total), static_cast<unsigned long long>(used),
              partner_active ? 1u : 0u, g_debug ? 1u : 0u);
  file.printf("\n-- log tail --\n");
  const int count = g_log_count < kLogRing ? g_log_count : kLogRing;
  for (int i = 0; i < count; ++i) {
    const int index = (g_log_next - count + i + kLogRing) % kLogRing;
    file.printf("%s\n", g_log_ring[index]);
  }
  file.close();
  log_event("saveinfo written");
}

void debug_dump() {
  if (!g_debug) return;
  printf("[%lu] PET stage=%u species=%s hp=%u en=%u hearts=%u/%u mistakes=%u stress=%u "
         "prof=%u train=%u inj=%u gate=%lus roll=%u win=%u/%u link=%u slots=%u trait=%u\n",
         static_cast<unsigned long>(millis()), static_cast<unsigned>(state.stage),
         state.species ? state.species : "-", static_cast<unsigned>(state.hp),
         static_cast<unsigned>(state.energy), state.hunger_hearts, state.strength_hearts,
         static_cast<unsigned>(state.mistakes), static_cast<unsigned>(state.stress),
         static_cast<unsigned>(state.proficiency), state.training_actions,
         static_cast<unsigned>(state.injuries),
         static_cast<unsigned long>(digiadv::gate_info(state.stage).seconds),
         state.evolution_rolled ? 1u : 0u, static_cast<unsigned>(state.wins),
         static_cast<unsigned>(state.battles), static_cast<unsigned>(state.link_battles),
         static_cast<unsigned>(state.slots_unlocked), static_cast<unsigned>(state.trait_power));
  printf("[%lu] HW board=%s flash=%uMB psram=%uMB heap=%u sd=%s\n",
         static_cast<unsigned long>(millis()), board_name(),
         static_cast<unsigned>(ESP.getFlashChipSize() / (1024 * 1024)),
         static_cast<unsigned>(ESP.getPsramSize() / (1024 * 1024)),
         static_cast<unsigned>(ESP.getFreeHeap()), sprite.sd_available ? "ok" : "absent");
  fflush(stdout);
}

void beep_tone() { M5.Speaker.tone(1000.0f, 40); }
void beep() {
  if (!g_sound) return;
  beep_tone();
}
void beep_twice() {
  if (!g_sound) return;
  beep_tone();
  delay(100);
  beep_tone();
}
// Wikimon on the Pendulum: "If the Digimon dies, the Pendulum will beep regardless
// of whether or not the sound has been turned off." Same here.
void beep_forced() { beep_tone(); }
void beep_forced_twice() {
  beep_tone();
  delay(100);
  beep_tone();
}

// --- persistence -----------------------------------------------------------
// Two fixed-size records in NVS. The layout lives in the model so it can be
// tested on the host; NVS only stores the bytes.
Preferences g_prefs;
// Profile-wide egg unlocks survive pet death and swapping slots. Pending notices
// are persisted too, so a power-off cannot silently consume an unlock screen.
std::uint16_t g_egg_unlock_mask = 0x0003u;  // Ver.1 and Ver.2 start available.
// Egg conditions are achievements, not readings of the current pet. The pet's own
// `wins`/`battles` counters restart when it dies, so an egg that asked for "5 wins"
// could re-lock itself in the player's mind: the number was met, then the pet died
// and the count was back to zero. These lifetime totals, and the highest stage and
// attribute ever raised, only ever grow.
std::uint16_t g_life_wins = 0;
std::uint16_t g_life_battles = 0;
std::uint8_t g_life_max_stage = 0;
std::uint8_t g_life_attributes = 0;   // bit per attribute reached at stage IV or V
std::uint16_t g_egg_notice_mask = 0;
constexpr std::uint16_t kAllEggsMask = (1u << 15) - 1u;
bool g_test_all_eggs = false;
bool g_test_all_species = false;
constexpr std::size_t kSpeciesCount = sizeof(digiadv::kSpeciesCatalog) /
                                      sizeof(digiadv::kSpeciesCatalog[0]);
constexpr std::size_t kSeenSpeciesBytes = (kSpeciesCount + 7u) / 8u;
std::uint8_t g_seen_species[kSeenSpeciesBytes] = {};
// Met in battle but never raised: listed in the catalogue with its evolution data
// still locked. Separate from the seen bitmap so "raised" keeps its meaning.
std::uint8_t g_met_species[kSeenSpeciesBytes] = {};
std::uint32_t g_seen_species_generation = 0;

int species_catalog_index(const char* species) {
  if (species == nullptr) return -1;
  for (std::size_t i = 0; i < kSpeciesCount; ++i)
    if (std::strcmp(digiadv::kSpeciesCatalog[i].name, species) == 0)
      return static_cast<int>(i);
  return -1;
}

bool species_is_discovered(const char* species) {
  if (g_test_all_species) return species_catalog_index(species) >= 0;
  const int index = species_catalog_index(species);
  if (index < 0) return false;
  if (digiadv::kSpeciesCatalog[index].stage == 0) {
    for (std::size_t egg = 0; egg < digiadv::egg_count(); ++egg)
      if (std::strcmp(digiadv::egg_name_at(egg), species) == 0)
        return (g_egg_unlock_mask & (1u << egg)) != 0;
    return false;
  }
  return (g_seen_species[static_cast<std::size_t>(index) / 8u] &
          (1u << (static_cast<unsigned>(index) % 8u))) != 0;
}

bool egg_is_available(std::size_t index) {
  return index < digiadv::egg_count() &&
      (g_test_all_eggs || (g_egg_unlock_mask & (1u << index)) != 0);
}

bool species_is_met(const char* species) {
  const int index = species_catalog_index(species);
  if (index < 0) return false;
  return (g_met_species[static_cast<std::size_t>(index) / 8u] &
          (1u << (static_cast<unsigned>(index) % 8u))) != 0;
}

bool mark_species_met(const char* species) {
  const int index = species_catalog_index(species);
  if (index < 0 || digiadv::kSpeciesCatalog[index].stage == 0) return false;
  const auto byte = static_cast<std::size_t>(index) / 8u;
  const auto bit = static_cast<std::uint8_t>(1u << (static_cast<unsigned>(index) % 8u));
  if (g_met_species[byte] & bit) return false;
  g_met_species[byte] |= bit;
  return true;
}

bool mark_species_discovered(const char* species) {
  const int index = species_catalog_index(species);
  if (index < 0 || digiadv::kSpeciesCatalog[index].stage == 0) return false;
  const auto byte = static_cast<std::size_t>(index) / 8u;
  const auto bit = static_cast<std::uint8_t>(1u << (static_cast<unsigned>(index) % 8u));
  if (g_seen_species[byte] & bit) return false;
  g_seen_species[byte] |= bit;
  ++g_seen_species_generation;
  return true;
}

bool update_species_discoveries() {
  bool changed = state.stage > 0 && mark_species_discovered(state.species);
  if (partner_active && partner.stage > 0)
    changed = mark_species_discovered(partner.species) || changed;
  return changed;
}

const char* egg_unlock_hint(std::size_t index) {
  static const char* const kHints[] = {
      "Available from the start", "Available from the start",
      "Reach Stage IV", "Win 5 battles (local count)", "Reach Stage V",
      "Raise Data to Stage IV", "Raise Data to Stage IV", "Raise Virus to Stage IV",
      "Raise Data to Stage IV", "Raise Vaccine to Stage IV",
      "Raise Vaccine to Stage IV", "Raise Vaccine to Stage V", "Raise Data to Stage V",
      "Raise Virus to Stage V", "Reach Stage VI"};
  return index < sizeof(kHints) / sizeof(kHints[0]) ? kHints[index] : "";
}

void save_profile_mirror();   // defined below, after the background globals

void save_egg_unlocks() {
  if (!g_prefs.begin("digiadv", false)) return;
  g_prefs.putUShort("eggopen", g_egg_unlock_mask);
  g_prefs.putUShort("eggpending", g_egg_notice_mask);
  g_prefs.putBytes("seenspecies", g_seen_species, sizeof(g_seen_species));
  g_prefs.putBytes("metspecies", g_met_species, sizeof(g_met_species));
  g_prefs.end();
  save_profile_mirror();
}

bool pet_has_stage_attribute(const LocalState& pet, std::uint8_t stage,
                             const char* attribute) {
  if (pet.species == nullptr || pet.stage < stage) return false;
  for (std::size_t i = 0; i < sizeof(digiadv::kSpeciesCatalog) /
                                  sizeof(digiadv::kSpeciesCatalog[0]); ++i) {
    const auto& entry = digiadv::kSpeciesCatalog[i];
    if (std::strcmp(entry.name, pet.species) == 0 &&
        std::strcmp(entry.attribute, attribute) == 0) return true;
  }
  return false;
}

bool either_pet_has_stage(const LocalState& a, const LocalState& b, std::uint8_t stage) {
  return a.stage >= stage || (partner_active && b.stage >= stage);
}

// Bits of g_life_attributes: attribute reached at stage IV (low nibble) and V.
constexpr std::uint8_t kAttrData4 = 1u << 0;
constexpr std::uint8_t kAttrVirus4 = 1u << 1;
constexpr std::uint8_t kAttrVaccine4 = 1u << 2;
constexpr std::uint8_t kAttrData5 = 1u << 3;
constexpr std::uint8_t kAttrVirus5 = 1u << 4;
constexpr std::uint8_t kAttrVaccine5 = 1u << 5;

std::uint16_t eligible_egg_mask() {
  std::uint16_t mask = 0x0003u;
  // Highest stage ever reached: the lifetime record, plus whatever is alive right now.
  std::uint8_t highest = g_life_max_stage;
  if (state.stage > highest) highest = state.stage;
  if (partner_active && partner.stage > highest) highest = partner.stage;
  if (highest >= 4 || either_pet_has_stage(state, partner, 4)) mask |= 1u << 2;
  if (g_life_wins >= 5u) mask |= 1u << 3;
  if (highest >= 5 || either_pet_has_stage(state, partner, 5)) mask |= 1u << 4;
  const bool data4 = (g_life_attributes & kAttrData4) != 0 ||
      pet_has_stage_attribute(state, 4, "Data") ||
      (partner_active && pet_has_stage_attribute(partner, 4, "Data"));
  const bool virus4 = (g_life_attributes & kAttrVirus4) != 0 ||
      pet_has_stage_attribute(state, 4, "Virus") ||
      (partner_active && pet_has_stage_attribute(partner, 4, "Virus"));
  const bool vaccine4 = (g_life_attributes & kAttrVaccine4) != 0 ||
      pet_has_stage_attribute(state, 4, "Vaccine") ||
      (partner_active && pet_has_stage_attribute(partner, 4, "Vaccine"));
  const bool data5 = (g_life_attributes & kAttrData5) != 0 ||
      pet_has_stage_attribute(state, 5, "Data") ||
      (partner_active && pet_has_stage_attribute(partner, 5, "Data"));
  const bool virus5 = (g_life_attributes & kAttrVirus5) != 0 ||
      pet_has_stage_attribute(state, 5, "Virus") ||
      (partner_active && pet_has_stage_attribute(partner, 5, "Virus"));
  const bool vaccine5 = (g_life_attributes & kAttrVaccine5) != 0 ||
      pet_has_stage_attribute(state, 5, "Vaccine") ||
      (partner_active && pet_has_stage_attribute(partner, 5, "Vaccine"));
  // The catalog has only Vaccine/Data/Virus/Free attributes (no Machine type),
  // so Metal Empire uses the agreed Data fallback. Duplicate attribute gates
  // intentionally unlock their related eggs together.
  if (data4) mask |= (1u << 5) | (1u << 6) | (1u << 8);
  if (virus4) mask |= 1u << 7;
  if (vaccine4) mask |= (1u << 9) | (1u << 10);
  if (vaccine5) mask |= 1u << 11;
  if (data5) mask |= 1u << 12;
  if (virus5) mask |= 1u << 13;
  if (highest >= 6 || either_pet_has_stage(state, partner, 6)) mask |= 1u << 14;
  return mask;
}

// Folds the live pets into the lifetime achievement record. Runs about once a
// second: the pet's own counters are sampled for growth, and a death (which zeroes
// them) only resets the sampler, never the lifetime totals.
void update_lifetime_achievements() {
  static std::uint16_t seen_wins[2] = {0, 0};
  static std::uint16_t seen_battles[2] = {0, 0};
  bool changed = false;
  for (int slot = 0; slot < 2; ++slot) {
    const LocalState* pet = slot == 0 ? &state : (partner_active ? &partner : nullptr);
    if (pet == nullptr) { seen_wins[slot] = 0; seen_battles[slot] = 0; continue; }
    if (pet->wins > seen_wins[slot]) {
      const std::uint32_t total = static_cast<std::uint32_t>(g_life_wins) +
                                  (pet->wins - seen_wins[slot]);
      g_life_wins = static_cast<std::uint16_t>(total > 0xFFFFu ? 0xFFFFu : total);
      changed = true;
    }
    if (pet->battles > seen_battles[slot]) {
      const std::uint32_t total = static_cast<std::uint32_t>(g_life_battles) +
                                  (pet->battles - seen_battles[slot]);
      g_life_battles = static_cast<std::uint16_t>(total > 0xFFFFu ? 0xFFFFu : total);
      changed = true;
    }
    // A counter that went DOWN means a new life: the pet's own counters were zeroed
    // by death or by loading a different save. Without this the sampler kept the dead
    // pet's high-water mark, so wins from the new life were silently dropped until
    // they beat it -- which is why an egg gate could sit at "5 wins" forever with
    // plenty of battles played. Re-baseline instead of subtracting.
    if (pet->wins < seen_wins[slot]) seen_wins[slot] = pet->wins;
    if (pet->battles < seen_battles[slot]) seen_battles[slot] = pet->battles;
    if (pet->stage > g_life_max_stage) {
      g_life_max_stage = pet->stage;
      changed = true;
    }
    const auto mark = [&](std::uint8_t stage, const char* attribute, std::uint8_t bit) {
      if ((g_life_attributes & bit) != 0) return;
      if (!pet_has_stage_attribute(*pet, stage, attribute)) return;
      g_life_attributes |= bit;
      changed = true;
    };
    mark(4, "Data", kAttrData4);
    mark(4, "Virus", kAttrVirus4);
    mark(4, "Vaccine", kAttrVaccine4);
    mark(5, "Data", kAttrData5);
    mark(5, "Virus", kAttrVirus5);
    mark(5, "Vaccine", kAttrVaccine5);
  }
  if (changed) save_egg_unlocks();   // NVS plus the SD profile
}

void update_egg_unlocks() {
  const bool species_changed = update_species_discoveries();
  const std::uint16_t newly = eligible_egg_mask() & ~g_egg_unlock_mask & kAllEggsMask;
  if (newly == 0) {
    if (species_changed) save_egg_unlocks();
    return;
  }
  g_egg_unlock_mask |= newly;
  g_egg_notice_mask |= newly;
  save_egg_unlocks();
  for (std::size_t i = 2; i < digiadv::egg_count(); ++i) {
    if (newly & (1u << i)) log_event("egg unlocked %s", digiadv::egg_name_at(i));
  }
}
// Distinguish a genuinely fresh device from a saved primary-pet record that could
// not be resolved by this firmware. Never send an existing save to egg selection
// merely because its species pointer is temporarily null.
bool g_primary_pet_record_present = false;

// Droppings: the device accumulates dirt and needs C to clean it. Each pet soils its
// own half of the floor — a shared counter hid the second pet's mess behind the first
// one's clean floor, and a sleeping pet blocked the other one from soiling at all.
// Counts live next to the pets rather than inside the save record, so its layout stays
// untouched.
std::uint8_t g_dirt[2] = {0, 0};
constexpr std::uint8_t kDirtMax = 4;
std::uint32_t g_dirt_next_ms[2] = {0, 0};       // when the next dropping appears
// Slot 0 soils the left half, slot 1 the right half; the piles never sit on top of a
// pet's own sprite because they are drawn on the floor line.
constexpr int kDirtX[2][kDirtMax] = {{10, 34, 58, 82}, {132, 156, 180, 204}};
std::uint8_t dirt_total() {
  return static_cast<std::uint8_t>(g_dirt[0] + g_dirt[1]);
}
constexpr std::uint32_t kDirtCleanMs = 2200;
bool g_dirt_cleaning = false;
std::uint32_t g_dirt_clean_start_ms = 0;
std::uint32_t last_dirt_animation_ms = 0;
// Random interval between droppings: never sooner than 30 minutes, at most 40.
constexpr std::uint32_t kDirtMinMs = 30u * 60u * 1000u;
constexpr std::uint32_t kDirtMaxMs = 40u * 60u * 1000u;

void save_dirt() {
  if (!g_prefs.begin("digiadv", false)) return;
  g_prefs.putUChar("dirt0", g_dirt[0]);
  g_prefs.putUChar("dirt1", g_dirt[1]);
  g_prefs.end();
}

// --- SD save mirror -------------------------------------------------------
// NVS lives wherever the partition table puts it, so a different scheme (an M5
// Launcher install, a new table) hands the app an empty store and a fresh pet
// while the old record is still on flash. The same 206-byte record is therefore
// mirrored to the SD card, which lives outside the partition table; on boot the
// newer of the two copies wins.
constexpr std::uint32_t kMirrorMagic = 0x31415344u;   // "DSA1" in file order
constexpr unsigned kMirrorSlots = 3;                   // pet0, pet1, profile

struct MirrorHeader {
  std::uint32_t magic;
  std::uint16_t version;
  std::uint16_t size;
  std::uint32_t clock;
  std::uint32_t checksum;
};

std::uint32_t mirror_checksum(const std::uint8_t* data, std::size_t size) {
  std::uint32_t hash = 0x811C9DC5u;
  for (std::size_t i = 0; i < size; ++i) {
    hash ^= data[i];
    hash *= 16777619u;
  }
  return hash;
}

const char* mirror_path(unsigned slot) {
  switch (slot) {
    case 0: return "/DigiADV/save/pet0.bin";
    case 1: return "/DigiADV/save/pet1.bin";
    default: return "/DigiADV/save/profile.bin";
  }
}

void mirror_prepare_dir() {
  if (!SD.exists("/DigiADV")) SD.mkdir("/DigiADV");
  if (!SD.exists("/DigiADV/save")) SD.mkdir("/DigiADV/save");
}

bool mirror_write(unsigned slot, const std::uint8_t* record, std::size_t size,
                  std::uint32_t clock) {
  if (!sprite.sd_available || record == nullptr) return false;
  // The same record is written on every autosave; skip identical bytes so the
  // card is not rewritten every thirty seconds for nothing.
  static std::uint32_t last_sum[kMirrorSlots] = {};
  static bool written[kMirrorSlots] = {};
  const std::uint32_t sum = mirror_checksum(record, size);
  const unsigned index = slot < kMirrorSlots ? slot : 0u;
  if (written[index] && last_sum[index] == sum) return true;
  mirror_prepare_dir();
  File file = SD.open(mirror_path(slot), FILE_WRITE);
  if (!file) return false;
  MirrorHeader header{kMirrorMagic, digiadv::kSaveVersion,
                      static_cast<std::uint16_t>(size), clock, sum};
  file.write(reinterpret_cast<const std::uint8_t*>(&header), sizeof(header));
  file.write(record, size);
  file.close();
  last_sum[index] = sum;
  written[index] = true;
  return true;
}

bool mirror_read(unsigned slot, std::uint8_t* record, std::size_t size,
                 std::uint32_t* clock) {
  if (!sprite.sd_available || record == nullptr) return false;
  File file = SD.open(mirror_path(slot), FILE_READ);
  if (!file) return false;
  MirrorHeader header{};
  if (file.read(reinterpret_cast<std::uint8_t*>(&header), sizeof(header)) !=
          static_cast<int>(sizeof(header)) ||
      header.magic != kMirrorMagic || header.size != size) {
    file.close();
    return false;
  }
  if (file.read(record, size) != static_cast<int>(size)) {
    file.close();
    return false;
  }
  file.close();
  if (header.checksum != mirror_checksum(record, size)) return false;
  if (clock != nullptr) *clock = header.clock;
  return true;
}

void save_pets() {
  if (!g_prefs.begin("digiadv", false)) return;
  std::uint8_t buffer[digiadv::kSaveSize];
  if (digiadv::serialize_state(state, buffer, sizeof(buffer)) == digiadv::kSaveSize) {
    g_prefs.putBytes("pet0", buffer, digiadv::kSaveSize);
    mirror_write(0, buffer, digiadv::kSaveSize, state.clock_seconds);
  }
  if (partner_active) {
    if (digiadv::serialize_state(partner, buffer, sizeof(buffer)) == digiadv::kSaveSize) {
      g_prefs.putBytes("pet1", buffer, digiadv::kSaveSize);
      mirror_write(1, buffer, digiadv::kSaveSize, partner.clock_seconds);
    }
    g_prefs.putBool("slot2", true);
  } else {
    g_prefs.putBool("slot2", false);
  }
  g_prefs.putUChar("active", active_slot);
  g_prefs.putBool("sound", g_sound);
  g_prefs.end();
}

// --- backgrounds -----------------------------------------------------------
//
// The original keeps backgrounds on the card at /DigiADV/backgrounds/ and switches
// between them in settings. The art here is the published scene set: the two Digital
// Monster Color scenes the owner wanted (Abandoned Office, The Grid) and the Pendulum
// Color scene library, converted by tools/build_backdrops.py.
//
// DAR1 container (true colour): 16-byte header, then 240*135 little-endian RGB565.
// The older DAJ1 files (16-colour, 4bpp) still load, because the card in the owner's
// hands may already have them.
//
// Scenes that publish day/dusk/night follow the pet, not the clock: awake shows the
// day art (a scene with only dusk and night still reads as daytime), asleep shows the
// night art. A scene with no night file is darkened instead, so every backdrop has a
// night look without needing art the source does not publish.
namespace bd = digiadv_backdrops;
constexpr int kBgCount = bd::kSceneCount;
static std::uint16_t g_bg[240 * 135];
static bool g_bg_loaded = false;
static std::uint8_t g_bg_index = 0;
static bool g_bg_night_art = false;   // the painted file is the scene's night art
static const char* g_bg_note = "";    // why the last load failed, for the settings row
static std::uint8_t g_backdrop_cursor = 0;   // chooser: the scene the highlight is on

// --- home sprite cache -----------------------------------------------------
//
// The home screen redraws every 80 ms and used to reopen the sprite file on the card
// for every pet, every frame. Opening a file on FAT is the expensive part, far more than
// the two kilobytes it yields, and with two pets that was two opens per frame on a bus
// the panel also uses. A decoded frame is kept in RAM instead, keyed by species and
// frame index; six entries cover both pets plus their blink and sleep poses.
//
// Deliberately only the decoding is cached. Drawing and the backdrop stay exactly as
// they were, because an earlier attempt to cache the backdrop as well came out as noise
// and wrong colours on the device.
constexpr int kHomeSpriteEntries = 6;
struct HomeSpriteEntry {
  char species[32];
  int frame;
  std::uint16_t pixels[32 * 32];
};
static HomeSpriteEntry g_home_sprites[kHomeSpriteEntries];
static int g_home_sprite_next = 0;

const std::uint16_t* home_sprite(const char* species, int frame) {
  if (species == nullptr || !sprite.sd_available) return nullptr;
  for (auto& entry : g_home_sprites) {
    if (entry.species[0] != '\0' && entry.frame == frame &&
        std::strcmp(entry.species, species) == 0) {
      return entry.pixels;
    }
  }
  // A miss means the species or the pose changed, not ordinary animation.
  HomeSpriteEntry& slot = g_home_sprites[g_home_sprite_next++ % kHomeSpriteEntries];
  std::snprintf(slot.species, sizeof(slot.species), "%s", species);
  slot.frame = frame;
  if (!digiadv_sd::load_frame(species, frame, slot.pixels)) {
    if (frame == 1 && digiadv_sd::load_frame(species, 0, slot.pixels)) {
      slot.frame = 0;
      return slot.pixels;
    }
    slot.species[0] = '\0';
    slot.frame = -1;
    return nullptr;
  }
  return slot.pixels;
}

const char* bg_name(int index) { return bd::kScenes[index % kBgCount].name; }

// Awake is day, asleep is night. There is no clock rule here: the pet's own state is
// what changes the scene, the way the owner asked for it.
bool bg_night() { return state.sleeping; }

// Which file to open. Asleep prefers the night art; awake prefers the day art and
// accepts dusk as daytime. `night_art` reports whether the night file was the one
// chosen, so the caller knows not to dim an image that is already dark.
const char* bg_variant_suffix(const bd::Scene& scene, bool night, bool* night_art) {
  if (night_art) *night_art = false;
  if (night) {
    if (scene.night) {
      if (night_art) *night_art = true;
      return "night";
    }
    // No night art published: fall back to the brightest the scene has and let the
    // sleep dim do the work.
    if (scene.dusk) return "dusk";
    if (scene.day) return "day";
    return nullptr;
  }
  if (scene.day) return "day";
  if (scene.dusk) return "dusk";
  if (scene.night) return "night";
  return nullptr;
}

bool bg_read_file(const char* path) {
  constexpr std::size_t kDarSize = 16 + 240 * 135 * 2;
  constexpr std::size_t kDajSize = 16 + 32 + 135 * 120;
  File file = SD.open(path, FILE_READ);
  if (!file) return false;
  const std::size_t size = file.size();
  std::uint8_t header[16];
  if (size != kDarSize && size != kDajSize) {
    ESP_LOGW("digiadv", "bg: %s wrong size %u", path, static_cast<unsigned>(size));
    file.close();
    g_bg_note = "wrong size";
    return false;
  }
  if (file.read(header, 16) != 16) {
    file.close();
    g_bg_note = "short header";
    return false;
  }
  const bool dar = memcmp(header, "DAR1", 4) == 0;
  if (!dar && memcmp(header, "DAJ1", 4) != 0) {
    ESP_LOGW("digiadv", "bg: %s bad magic", path);
    file.close();
    g_bg_note = "bad magic";
    return false;
  }
  if (dar) {
    // Straight RGB565. pushImage takes the same little-endian words the file holds.
    const std::size_t bytes = file.read(reinterpret_cast<std::uint8_t*>(g_bg), sizeof(g_bg));
    file.close();
    if (bytes != sizeof(g_bg)) {
      g_bg_note = "short read";
      return false;
    }
  } else {
    std::uint8_t palette_bytes[32];
    if (file.read(palette_bytes, 32) != 32) {
      file.close();
      g_bg_note = "short palette";
      return false;
    }
    std::uint16_t palette[16];
    for (int i = 0; i < 16; ++i) {
      palette[i] = static_cast<std::uint16_t>(palette_bytes[i * 2] | (palette_bytes[i * 2 + 1] << 8));
    }
    std::uint8_t row[120];        // 240 pixels at 4 bits
    for (int y = 0; y < 135; ++y) {
      if (file.read(row, sizeof(row)) != static_cast<int>(sizeof(row))) {
        file.close();
        g_bg_note = "short rows";
        return false;
      }
      for (int x = 0; x < 240; ++x) {
        const std::uint8_t packed = row[x >> 1];
        const int index_in_palette = (x & 1) ? (packed & 0x0F) : (packed >> 4);
        g_bg[y * 240 + x] = palette[index_in_palette];
      }
    }
    file.close();
  }
  g_bg_note = "";
  return true;
}

bool bg_load(std::uint8_t index, bool night) {
  g_bg_loaded = false;
  g_bg_night_art = false;
  if (!sprite.sd_available) return false;
  const bd::Scene& scene = bd::kScenes[index % kBgCount];
  char path[72];
  const char* suffix = bg_variant_suffix(scene, night, &g_bg_night_art);
  if (suffix != nullptr) {
    snprintf(path, sizeof(path), "/DigiADV/backgrounds/%s-%s.bin", scene.slug, suffix);
  } else {
    snprintf(path, sizeof(path), "/DigiADV/backgrounds/%s.bin", scene.slug);
  }
  if (!bg_read_file(path)) {
    // A scene whose published files are split by day and night always has a plain
    // entry in the manifest, but the card may hold only one of them; try the plain
    // name too.
    snprintf(path, sizeof(path), "/DigiADV/backgrounds/%s.bin", scene.slug);
    g_bg_night_art = false;
    if (!bg_read_file(path)) {
      ESP_LOGW("digiadv", "bg: %s missing", path);
      return false;
    }
  }
  g_bg_loaded = true;
  return true;
}

// The scene fills the screen, but text has to stay readable: the header and the
// footer strip get a dark band, the pet sits in the middle over the art.
// Rate-limited retry: if the art failed to load at boot, try again in the background until
// it succeeds instead of staying blank until the owner re-picks it in settings.
void bg_paint_retry() {
  static std::uint32_t last_try = 0;
  if (g_bg_loaded) return;
  const std::uint32_t now = millis();
  if (last_try != 0 && now - last_try < 2000u) return;
  last_try = now == 0 ? 1u : now;
  bg_load(g_bg_index, bg_night());
}

// The art changes when the pet falls asleep or wakes, so it is reloaded on that
// transition rather than on every redraw.
void bg_follow_sleep() {
  static bool painted_night = false;
  static bool have_painted = false;
  const bool night = bg_night();
  if (have_painted && night == painted_night) return;
  if (bg_load(g_bg_index, night)) {
    log_event("background %s (%s)", bg_name(g_bg_index), night ? "night" : "day");
  }
  painted_night = night;
  have_painted = true;
}

void bg_paint() {
  bg_follow_sleep();
  bg_paint_retry();
  if (g_bg_loaded) {
    // pushImage takes raw 16-bit data, and this panel wants it byte-swapped: without the
    // swap a plain grey 0xC618 background came out blue, which is exactly the symptom the
    // owner photographed. Per-pixel drawing (drawPixel/fillRect) already handles this, so
    // only the bulk blit needs it.
    ui.setSwapBytes(true);
    ui.pushImage(0, 0, 240, 135, g_bg);
    ui.setSwapBytes(false);
  } else {
    ui.fillScreen(TFT_BLACK);
  }
  ui.fillRect(0, 0, 240, 18, TFT_BLACK);
  ui.fillRect(0, 119, 240, 16, TFT_BLACK);
}

// Wiping progress is deliberately two-step: one Enter arms it, the second does it.
// Set while the Digitama grid is choosing the second pet.
bool g_pick_partner = false;

static bool g_reset_armed = false;

void reset_progress() {
  state = digiadv::LocalState{};
  partner = digiadv::LocalState{};
  state.pet_walk_rng = esp_random();
  partner_active = false;
  active_slot = 0;
  g_primary_pet_record_present = false;
  g_reset_armed = false;
  g_sound = true;
  g_led_enabled = true;
  g_dirt[0] = 0;
  g_dirt[1] = 0;
  g_dirt_cleaning = false;
  g_dirt_clean_start_ms = 0;
  g_dirt_next_ms[0] = 0;
  g_dirt_next_ms[1] = 0;
  if (g_prefs.begin("digiadv", false)) {
    g_prefs.clear();          // pets, slot2, sound, background: the whole namespace
    g_prefs.end();
  }
  g_bg_index = 0;
  g_bg_loaded = false;
  g_bg_index = 0;
  g_pick_partner = false;
  g_egg_unlock_mask = 0x0003u;
  g_egg_notice_mask = 0;
  std::memset(g_seen_species, 0, sizeof(g_seen_species));
  std::memset(g_met_species, 0, sizeof(g_met_species));
  g_seen_species_generation = 0;
  state.screen = LocalScreen::EggSelect;
  state.cursor = 0;
  log_event("progress reset");
  beep();
}

// Profile-wide data that is not part of a pet: which eggs are unlocked, which
// unlock notices are still pending, the seen-species bitmap, and the handful of
// settings worth keeping across a reflash. NVS is authoritative, but the card gets
// a copy so a partition-table change (Launcher, full flash) cannot wipe progress
// that is not stored in a pet record.
constexpr unsigned kProfileSlot = 2;                 // 0 pet0, 1 pet1, 2 profile
constexpr std::size_t kProfileHeaderBytes = 16;

std::size_t serialize_profile(std::uint8_t* out, std::size_t capacity) {
  const std::size_t need = kProfileHeaderBytes + sizeof(g_seen_species) +
                           sizeof(g_met_species);
  if (out == nullptr || capacity < need) return 0;
  out[0] = static_cast<std::uint8_t>(g_egg_unlock_mask & 0xFF);
  out[1] = static_cast<std::uint8_t>(g_egg_unlock_mask >> 8);
  out[2] = static_cast<std::uint8_t>(g_egg_notice_mask & 0xFF);
  out[3] = static_cast<std::uint8_t>(g_egg_notice_mask >> 8);
  out[4] = static_cast<std::uint8_t>(sizeof(g_seen_species));
  out[5] = active_slot;
  out[6] = g_sound ? 1u : 0u;
  out[7] = g_led_enabled ? 1u : 0u;
  out[8] = g_bg_index;
  out[9] = dirt_total();
  out[10] = static_cast<std::uint8_t>(g_life_wins & 0xFF);
  out[11] = static_cast<std::uint8_t>(g_life_wins >> 8);
  out[12] = static_cast<std::uint8_t>(g_life_battles & 0xFF);
  out[13] = static_cast<std::uint8_t>(g_life_battles >> 8);
  out[14] = g_life_max_stage;
  out[15] = g_life_attributes;
  std::memcpy(out + kProfileHeaderBytes, g_seen_species, sizeof(g_seen_species));
  std::memcpy(out + kProfileHeaderBytes + sizeof(g_seen_species), g_met_species,
              sizeof(g_met_species));
  return need;
}

bool apply_profile(const std::uint8_t* in, std::size_t length) {
  if (in == nullptr || length < kProfileHeaderBytes) return false;
  const std::size_t seen_bytes = in[4];
  if (seen_bytes != sizeof(g_seen_species) || length < kProfileHeaderBytes + seen_bytes)
    return false;
  g_egg_unlock_mask = static_cast<std::uint16_t>(
      in[0] | (static_cast<std::uint16_t>(in[1]) << 8));
  g_egg_notice_mask = static_cast<std::uint16_t>(
      in[2] | (static_cast<std::uint16_t>(in[3]) << 8));
  active_slot = in[5] < 2 ? in[5] : 0;
  g_sound = in[6] != 0;
  g_led_enabled = in[7] != 0;
  g_bg_index = in[8] < kBgCount ? in[8] : 0;
  g_dirt[0] = in[9] <= kDirtMax ? in[9] : 0;   // legacy profile: one shared count
  g_life_wins = static_cast<std::uint16_t>(in[10] | (static_cast<std::uint16_t>(in[11]) << 8));
  g_life_battles = static_cast<std::uint16_t>(in[12] | (static_cast<std::uint16_t>(in[13]) << 8));
  g_life_max_stage = in[14] <= 6 ? in[14] : 0;
  g_life_attributes = in[15];
  std::memcpy(g_seen_species, in + kProfileHeaderBytes, seen_bytes);
  // Older mirrors stop after the seen bitmap; the met bitmap is simply absent there.
  if (length >= kProfileHeaderBytes + seen_bytes + sizeof(g_met_species))
    std::memcpy(g_met_species, in + kProfileHeaderBytes + seen_bytes, sizeof(g_met_species));
  ++g_seen_species_generation;
  return true;
}

void save_profile_mirror() {
  std::uint8_t buffer[kProfileHeaderBytes + sizeof(g_seen_species) + sizeof(g_met_species)];
  const std::size_t written = serialize_profile(buffer, sizeof(buffer));
  if (written != 0) mirror_write(kProfileSlot, buffer, written, state.clock_seconds);
}

void save_settings() {
  if (!g_prefs.begin("digiadv", false)) return;
  g_prefs.putBool("sound", g_sound);
  g_prefs.putBool("led", g_led_enabled);
  g_prefs.putUChar("bg", g_bg_index);
  g_prefs.end();
  save_profile_mirror();
}

void load_pets() {
  if (!g_prefs.begin("digiadv", false)) return;
  // A stored record can be SHORTER than the current kSaveSize after a format bump.
  // Reading with the new size alone returned a short count, the check failed, and the
  // pet was silently replaced by a fresh egg. Read what is actually stored and let the
  // version-aware loader fill the rest.
  std::uint8_t buffer[digiadv::kSaveSize];
  const std::size_t stored0 = g_prefs.getBytesLength("pet0");
  g_primary_pet_record_present = stored0 > 0;
  bool slot0_decoded = false;
  if (stored0 > 0 && stored0 <= sizeof(buffer) &&
      g_prefs.getBytes("pet0", buffer, stored0) == stored0) {
    slot0_decoded = digiadv::deserialize_state(state, buffer, stored0);
    if (!slot0_decoded) {
      ESP_LOGW("digiadv", "primary pet save could not be decoded; preserving it");
    }
  }
  // The SD mirror is the fallback for a store that moved with the partition
  // table. A readable copy with a later clock wins over an older NVS record.
  {
    std::uint8_t mirror[digiadv::kSaveSize];
    std::uint32_t mirror_clock = 0;
    if (mirror_read(0, mirror, sizeof(mirror), &mirror_clock)) {
      const bool newer = slot0_decoded && mirror_clock > state.clock_seconds;
      if (!slot0_decoded || newer) {
        if (digiadv::deserialize_state(state, mirror, sizeof(mirror))) {
          slot0_decoded = true;
          g_primary_pet_record_present = true;
          log_event("pet0 restored from SD (%s)", newer ? "newer" : "nvs empty");
        }
      }
    }
  }
  const std::size_t stored1 = g_prefs.getBytesLength("pet1");
  bool slot1_decoded = false;
  if (g_prefs.getBool("slot2", false) && stored1 > 0 && stored1 <= sizeof(buffer) &&
      g_prefs.getBytes("pet1", buffer, stored1) == stored1) {
    slot1_decoded = digiadv::deserialize_state(partner, buffer, stored1);
    if (slot1_decoded) partner_active = true;
  }
  {
    std::uint8_t mirror[digiadv::kSaveSize];
    std::uint32_t mirror_clock = 0;
    if (mirror_read(1, mirror, sizeof(mirror), &mirror_clock)) {
      const bool newer = slot1_decoded && mirror_clock > partner.clock_seconds;
      if (!slot1_decoded || newer) {
        LocalState restored;
        if (digiadv::deserialize_state(restored, mirror, sizeof(mirror))) {
          partner = restored;
          partner_active = true;
          log_event("pet1 restored from SD (%s)", newer ? "newer" : "nvs empty");
        }
      }
    }
  }
  active_slot = g_prefs.getUChar("active", 0);
  g_sound = g_prefs.getBool("sound", true);
  g_led_enabled = g_prefs.getBool("led", true);
  g_dirt[0] = g_prefs.getUChar("dirt0", g_prefs.getUChar("dirt", 0));
  g_dirt[1] = g_prefs.getUChar("dirt1", 0);
  g_egg_unlock_mask = static_cast<std::uint16_t>(g_prefs.getUShort("eggopen", 0x0003u) | 0x0003u);
  g_egg_notice_mask = static_cast<std::uint16_t>(g_prefs.getUShort("eggpending", 0) &
                                                g_egg_unlock_mask & kAllEggsMask);
  std::memset(g_seen_species, 0, sizeof(g_seen_species));
  std::memset(g_met_species, 0, sizeof(g_met_species));
  const bool seen_in_nvs = g_prefs.getBytesLength("seenspecies") == sizeof(g_seen_species);
  if (seen_in_nvs)
    g_prefs.getBytes("seenspecies", g_seen_species, sizeof(g_seen_species));
  if (g_prefs.getBytesLength("metspecies") == sizeof(g_met_species))
    g_prefs.getBytes("metspecies", g_met_species, sizeof(g_met_species));
  // Eggs, unlock notices, the seen-species bitmap and the settings also live on the
  // card. When NVS lost them (new partition table, full flash) the card copy is the
  // only place that progress still exists, so restore it and write it back.
  bool profile_restored = false;
  if (!seen_in_nvs) {
    std::uint8_t profile[kProfileHeaderBytes + sizeof(g_seen_species) + sizeof(g_met_species)];
    std::uint32_t profile_clock = 0;
    if (mirror_read(kProfileSlot, profile, sizeof(profile), &profile_clock) &&
        apply_profile(profile, sizeof(profile))) {
      profile_restored = true;
      log_event("profile restored from SD (eggs %u, seen bitmap %u bytes)",
                static_cast<unsigned>(g_egg_unlock_mask),
                static_cast<unsigned>(sizeof(g_seen_species)));
    }
  }
  if (g_dirt[0] > kDirtMax) g_dirt[0] = kDirtMax;
  if (g_dirt[1] > kDirtMax) g_dirt[1] = kDirtMax;
  g_bg_index = g_prefs.getUChar("bg", 0);
  if (g_bg_index >= kBgCount) g_bg_index = 0;
  // The saved slot index decides which pet the player sees; the structs are
  // swapped rather than the pointer being kept.
  if (active_slot == 1 && partner_active) switch_pet();
  // Which Digitama the game believes each slot came from. This has to run after the
  // saves are read: logged at boot it reported "unknown" every time, because no pet was
  // loaded yet. An old save has no lineage at all (0xFF) and the resolver guesses it
  // from the species, so a wrong family here explains branches that look unavailable.
  {
    const auto egg_label = [](const digiadv::LocalState& pet) -> const char* {
      if (pet.species == nullptr) return "-";
      std::uint8_t id = pet.origin_egg_id;
      if (id >= digiadv::egg_count()) id = digiadv::egg_id_for_species(pet.species);
      return id < digiadv::egg_count() ? digiadv::egg_name_at(id) : "unknown";
    };
    log_event("lineage p1=%s p2=%s", egg_label(state),
              partner_active ? egg_label(partner) : "-");
  }
  g_prefs.end();
  if (profile_restored) {
    save_egg_unlocks();   // NVS and the card agree again after the restore
    save_settings();
  }
}

// Online battle: our pet against the second pet. Until real networking exists the
// opponent is the partner slot, which is a genuine second Digimon rather than a
// CPU clone; the battle itself is flagged so it opens the version slots, exactly as
// the owner decided ("the slot condition is simply an online battle").
// The Jogress our pet could perform with the partner right now, if any.
const digiadv::JogressRule* available_jogress() {
  if (!partner_active || !state.species || !partner.species) return nullptr;
  const digiadv::BattleForm* mate = digiadv::battle_form_by_name(partner.species);
  if (!mate) return nullptr;
  // A fusion exists only on the eggs its chart publishes it for: Greymon reaches
  // Cyberdramon on the Metal Empire egg and Asuramon on Virus Busters, and a plain
  // Digital Monster Color egg has neither. The pet's own egg decides.
  return digiadv::find_jogress_any(state.species, mate->attribute,
                                   static_cast<std::uint8_t>(mate->stage), mate->name,
                                   digiadv::kJogressRules, digiadv::jogress_rule_count(),
                                   digiadv::egg_mask_for(state.origin_egg_id));
}

// The partner sits on the right of the home screen, the same two-character
// layout Digiflip uses, scaled down so both fit.
bool draw_sd_sprite_scaled(const char* species, int x, int y, int frame, int scale) {
  if (!species || !sprite.sd_available) return false;
  if (!digiadv_sd::load_frame(species, frame, g_sd_sprite)) return false;
  for (int row = 0; row < static_cast<int>(digiadv_sd::kSpriteSize); ++row) {
    for (int col = 0; col < static_cast<int>(digiadv_sd::kSpriteSize); ++col) {
      const std::uint16_t colour = g_sd_sprite[row * digiadv_sd::kSpriteSize + col];
      if (colour == digiadv_sd::kTransparentKey) continue;
      ui.fillRect(x + col * scale, y + row * scale, scale, scale, colour);
    }
  }
  return true;
}

void pet_sprite(const char* species, int x, int y, int scale, int fixed_frame = -1) {
  const int frame = fixed_frame >= 0 ? fixed_frame : sprite_frame();
  if (draw_sd_sprite_scaled(species, x, y, frame, scale) ||
      (fixed_frame == 1 && draw_sd_sprite_scaled(species, x, y, 0, scale))) return;
  // No card or no frame: the built-in line art stands in, sized to match.
  const char* pixels = digiadv::kOriginalLineSprites[line_stage()];
  for (int row = 0; row < 32; ++row) {
    for (int col = 0; col < 32; ++col) {
      const std::uint16_t colour = digiadv::original_line_color(pixels[row * 32 + col]);
      if (colour) ui.fillRect(x + col * scale, y + row * scale, scale, scale, colour);
    }
  }
}


// --- species reference ------------------------------------------------------
// The database is far too large for the firmware, so each species has a small
// wrapped text sheet on the SD card. This keeps a window of it in RAM.
constexpr int kRefBuffer = 3000;
constexpr int kRefMaxLines = 140;
constexpr int kRefRows = 7;

char g_ref[kRefBuffer];
int g_ref_len = 0;
int g_ref_lines = 0;
int g_ref_offsets[kRefMaxLines];
int g_ref_scroll = 0;
char g_ref_title[40] = "";

// A sheet that does not depend on the card: one line per field, straight from the
// tables compiled into the firmware, so Enter on a species never does nothing when
// /DigiADV/ref/ is absent.
bool build_reference_fallback(const char* species) {
  if (species == nullptr) return false;
  std::uint8_t stage = 0;
  const char* attribute = "-";
  for (std::size_t i = 0; i < sizeof(digiadv::kSpeciesCatalog) / sizeof(digiadv::kSpeciesCatalog[0]); ++i) {
    const char* a = digiadv::kSpeciesCatalog[i].name;
    const char* b = species;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a == *b) {
      stage = digiadv::kSpeciesCatalog[i].stage;
      attribute = digiadv::kSpeciesCatalog[i].attribute;
      break;
    }
  }
  g_ref_len = 0;
  auto line = [&](const char* text) {
    const int n = static_cast<int>(strlen(text));
    if (g_ref_len + n + 2 >= kRefBuffer) return;
    memcpy(g_ref + g_ref_len, text, static_cast<std::size_t>(n));
    g_ref_len += n;
    g_ref[g_ref_len++] = '\n';
  };
  char buf[96];
  snprintf(buf, sizeof(buf), "NAME %s", species);
  line(buf);
  snprintf(buf, sizeof(buf), "STAGE %u", static_cast<unsigned>(stage));
  line(buf);
  snprintf(buf, sizeof(buf), "ATTRIBUTE %s", attribute != nullptr ? attribute : "-");
  line(buf);
  const digiadv::BattleForm* form = digiadv::battle_form_by_name(species);
  if (form != nullptr) {
    snprintf(buf, sizeof(buf), "POWER %u", form->power);
    line(buf);
  }
  int shown = 0;
  for (std::size_t i = 0; i < digiadv::evolution_rule_count() && shown < 5; ++i) {
    const digiadv::EvolutionRule& rule = digiadv::kEvolutionRules[i];
    const char* a = rule.from;
    const char* b = species;
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    if (*a != *b) continue;
    if (!species_is_discovered(rule.to)) continue;
    snprintf(buf, sizeof(buf), "%s %s", shown == 0 ? "EVOLVES TO" : "          ", rule.to);
    line(buf);
    ++shown;
  }
  if (shown == 0) line("NO EVOLUTIONS RECORDED");
  g_ref[g_ref_len] = '\0';
  g_ref_lines = 0;
  g_ref_offsets[g_ref_lines++] = 0;
  for (int i = 0; i < g_ref_len && g_ref_lines < kRefMaxLines; ++i) {
    if (g_ref[i] == '\n') {
      g_ref[i] = '\0';
      g_ref_offsets[g_ref_lines++] = i + 1;
    }
  }
  snprintf(g_ref_title, sizeof(g_ref_title), "%s", species);
  g_ref_scroll = 0;
  return true;
}

bool build_locked_reference() {
  g_ref_len = std::snprintf(g_ref, kRefBuffer,
                            "UNKNOWN DIGIMON\nThis species has not\nbeen discovered.");
  // Split the fixed-width placeholder text just like the SD-backed reference
  // sheet. Keeping each line NUL-terminated avoids printing through the newline
  // and over the next row; the two body lines also fit beside the 64 px icon.
  g_ref_lines = 1;
  g_ref_offsets[0] = 0;
  for (int i = 0; i < g_ref_len && g_ref_lines < kRefMaxLines; ++i) {
    if (g_ref[i] == '\n') {
      g_ref[i] = '\0';
      g_ref_offsets[g_ref_lines++] = i + 1;
    }
  }
  std::snprintf(g_ref_title, sizeof(g_ref_title), "???");
  g_ref_scroll = 0;
  return true;
}

int g_evo_card_scroll = 0;                        // scroll offset of the EVOLUTION card
// Hard ceiling for the EVOLUTION list scroll. The card keeps at most 96 rows and shows
// eight at a time, so 88 is the last offset that can still reveal a new row; status()
// clamps further down to the real row count. The old limit was a flat 40, which stopped
// the list dead at row 41 however many rows the form actually had.
constexpr int kEvoMaxScroll = 88;
int g_status_scroll[3] = {0, 0, 0};              // first visible row of each status page
LocalScreen g_ref_origin = LocalScreen::Catalog;   // where Esc goes back to
LocalScreen g_partner_origin = LocalScreen::Library;   // partner screen's opener
LocalScreen g_help_origin = LocalScreen::Home;         // Tab overlay's opener
LocalScreen g_shop_origin = LocalScreen::Care;          // screen that opened Shop
std::size_t g_shop_origin_item = 0;                    // Bag selection to restore on Esc
std::uint8_t g_bag_tab = 0;                             // transient inventory category
std::uint8_t g_shop_quantity = 1;                       // quantity selected for the next purchase

// A species met in battle, never raised: the header of its SD sheet is shown, the
// evolution sections are cut off and replaced by a lock note.
bool build_partial_reference(const char* species) {
  if (species == nullptr) return false;
  char slug[64];
  if (!digiadv_sd::slug_for(species, slug, sizeof(slug))) return false;
  char path[96];
  snprintf(path, sizeof(path), "/DigiADV/ref/%s.txt", slug);
  File file = SD.open(path, FILE_READ);
  if (!file) return false;
  g_ref_len = static_cast<int>(file.read(reinterpret_cast<std::uint8_t*>(g_ref), kRefBuffer - 1));
  file.close();
  if (g_ref_len <= 0) return false;
  g_ref[g_ref_len] = '\0';
  // Everything from the first "--" rule onwards is evolution data.
  for (int i = 1; i + 2 < g_ref_len; ++i) {
    if (g_ref[i - 1] == '\n' && g_ref[i] == '-' && g_ref[i + 1] == '-') {
      g_ref_len = i;
      g_ref[g_ref_len] = '\0';
      break;
    }
  }
  const char* lock =
      "\n-- evolution data --\n"
      "LOCKED\n"
      "Met in battle, never raised.\n"
      "Raise this Digimon, or\n"
      "evolve into it, to open its\n"
      "evolution data.\n";
  const int n = static_cast<int>(std::strlen(lock));
  if (g_ref_len + n < kRefBuffer) {
    std::memcpy(g_ref + g_ref_len, lock, static_cast<std::size_t>(n));
    g_ref_len += n;
  }
  g_ref[g_ref_len] = '\0';
  g_ref_lines = 0;
  g_ref_offsets[g_ref_lines++] = 0;
  for (int i = 0; i < g_ref_len && g_ref_lines < kRefMaxLines; ++i) {
    if (g_ref[i] == '\n') {
      g_ref[i] = '\0';
      g_ref_offsets[g_ref_lines++] = i + 1;
    }
  }
  std::snprintf(g_ref_title, sizeof(g_ref_title), "%s", species);
  g_ref_scroll = 0;
  return true;
}

bool open_reference(const char* species) {
  if (!species) return false;
  if (!species_is_discovered(species)) {
    if (!species_is_met(species) || !sprite.sd_available) return build_locked_reference();
    return build_partial_reference(species);
  }
  if (!sprite.sd_available) return build_reference_fallback(species);
  char slug[64];
  if (!digiadv_sd::slug_for(species, slug, sizeof(slug))) return false;
  char path[96];
  snprintf(path, sizeof(path), "/DigiADV/ref/%s.txt", slug);
  File file = SD.open(path, FILE_READ);
  if (!file) return build_reference_fallback(species);
  g_ref_len = static_cast<int>(file.read(reinterpret_cast<std::uint8_t*>(g_ref), kRefBuffer - 1));
  file.close();
  if (g_ref_len <= 0) return false;
  g_ref[g_ref_len] = '\0';
  g_ref_lines = 0;
  g_ref_offsets[g_ref_lines++] = 0;
  for (int i = 0; i < g_ref_len && g_ref_lines < kRefMaxLines; ++i) {
    if (g_ref[i] == '\n') {
      g_ref[i] = '\0';
      g_ref_offsets[g_ref_lines++] = i + 1;
    }
  }
  // The SD sheets are wrapped for a full-width page, but this card reserves its
  // right-hand side for a 64 px sprite. Re-wrap at the actual text-column width.
  {
    constexpr int kRefCols = 26;             // x=8..164; sprite starts at x=172
    static char out[kRefBuffer];
    int source_offsets[kRefMaxLines];
    const int source_lines = g_ref_lines;
    for (int i = 0; i < source_lines; ++i) source_offsets[i] = g_ref_offsets[i];
    int written = 0;
    int lines = 0;
    bool in_evolution_section = false;
    for (int li = 0; li < source_lines && lines < kRefMaxLines; ++li) {
      // A final newline is a terminator, not an extra blank page row.
      if (li == source_lines - 1 && source_offsets[li] >= g_ref_len) break;
      const char* src = g_ref + source_offsets[li];
      // Both directions are masked the same way: an entry whose species has never
      // been raised is printed as "> ???" and its requirements stay visible, which
      // is what the EVOLUTION page already does.
      const char* masked_line = nullptr;
      if (std::strcmp(src, "-- evolves from --") == 0 ||
          std::strcmp(src, "-- evolves to --") == 0) {
        in_evolution_section = true;
      } else if (src[0] == '-' && src[1] == '-') {
        in_evolution_section = false;
      }
      if (in_evolution_section && src[0] == '>') {
        const char* target = src + 1;
        while (*target == ' ') ++target;
        char name[64] = {};
        std::snprintf(name, sizeof(name), "%s", target);
        std::size_t n = std::strlen(name);
        while (n > 0 && (name[n - 1] == ' ' || name[n - 1] == '\r')) name[--n] = '\0';
        if (!species_is_discovered(name)) masked_line = "> ???";
      }
      if (masked_line != nullptr) src = masked_line;
      bool first = true;
      do {
        const int len = static_cast<int>(strlen(src));
        int take = len <= kRefCols ? len : kRefCols;
        if (take < len) {
          int cut = take;
          while (cut > 0 && src[cut] != ' ') --cut;
          if (cut > 0) take = cut;
        }
        if (written + take + 1 >= kRefBuffer || lines >= kRefMaxLines) break;
        g_ref_offsets[lines++] = written;
        for (int i = 0; i < take; ++i) out[written++] = src[i];
        out[written++] = '\0';
        src += take;
        while (*src == ' ') ++src;
        first = false;
      } while (*src != '\0' || first);
    }
    for (int i = 0; i < written; ++i) g_ref[i] = out[i];
    g_ref_lines = lines;
    g_ref_len = written;
  }
  snprintf(g_ref_title, sizeof(g_ref_title), "%s", species);
  g_ref_scroll = 0;
  return true;
}

void reference() {
  ui.fillScreen(TFT_BLACK);
  char pos[24];
  snprintf(pos, sizeof(pos), "%d/%d", g_ref_scroll + 1, g_ref_lines > 0 ? g_ref_lines : 1);
  top(g_ref_title, pos);
  for (int row = 0; row < kRefRows; ++row) {
    const int index = g_ref_scroll + row;
    if (index >= g_ref_lines) break;
    const char* line = g_ref + g_ref_offsets[index];
    const bool heading = line[0] == '-' && line[1] == '-';
    text(8, 20 + row * 12, line, heading ? CYAN : PALE);
  }
  // The species picture, in the empty right-hand side of the card. Without it the
  // registry read as a wall of text (owner's note).
  if (g_ref_title[0] != '\0') {
    // 2x art, centred on the card body's vertical middle (rows 20..104 → centre 62).
    constexpr int kIconScale = 2;
    constexpr int kIconSize = 32 * kIconScale;
    constexpr int ix = 236 - kIconSize;          // flush to the right edge
    constexpr int iy = 62 - kIconSize / 2;       // centred by height
    if (std::strcmp(g_ref_title, "???") == 0) {
      draw_question_mark(ix, iy, kIconSize);
    } else if (sprite.sd_available && draw_sd_sprite_scaled(g_ref_title, ix, iy, 0, kIconScale)) {
      // drawn
    } else {
      const char* pixels = digiadv::kOriginalLineSprites[0];
      for (int row = 0; row < 32; ++row) {
        for (int col = 0; col < 32; ++col) {
          const std::uint16_t colour = digiadv::original_line_color(pixels[row * 32 + col]);
          if (colour == 0) continue;
          ui.fillRect(ix + col * kIconScale, iy + row * kIconScale,
                      kIconScale, kIconScale, colour);
        }
      }
    }
  }
  footer("UP/DN scroll  L/R page  ESC back");
}

// --- help (Tab) -------------------------------------------------------------
int g_help_page = 0;
constexpr int kHelpPages = 7;

void help_screen() {
  char pos[16];
  snprintf(pos, sizeof(pos), "%d/%d", g_help_page + 1, kHelpPages);
  top("HELP", pos);
  int y = 20;
  auto line = [&](const char* txt, std::uint16_t colour) { text(4, y, txt, colour); y += 11; };
  if (g_help_page == 0) {
    line("Controls", CYAN);
    line("Tab help  Esc back  Enter pick", PALE);
    line("W/S move  A/D page, hold to", PALE);
    line("scroll a list or a card", PALE);
    line("P pet  B bag  S shop", PALE);
    line("J jogress  M mode change", PALE);
    line("Enter on a card opens its sheet", PALE);
    line("", PALE);
    line("Home: status, feed, train, battle,", DIM);
    line("sleep, database, system", DIM);
  } else if (g_help_page == 1) {
    line("Evolution gates", CYAN);
    line("stage time train prof mistakes", DIM);
    const char* names[5] = {"1>2","2>3","3>4","4>5","5>6"};
    for (int i = 1; i <= 5; ++i) {
      const auto g = digiadv::gate_info(static_cast<std::uint32_t>(i));
      char row[40];
      char duration[12];
      format_duration_label(duration, sizeof(duration), g.seconds);
      if (g.mistake_cap == 65535) {
        snprintf(row, sizeof(row), "%s %s %u %u no limit", names[i-1], duration,
                 g.trainings, g.proficiency);
      } else {
        snprintf(row, sizeof(row), "%s %s %u %u max %u", names[i-1], duration,
                 g.trainings, g.proficiency, g.mistake_cap);
      }
      line(row, PALE);
    }
    line("From stage 3: Mood 91 or more", PALE);
    line("From stage 4: 15 battles, then", PALE);
    line("a win-ratio roll per form", PALE);
  } else if (g_help_page == 2) {
    line("Stage clock", CYAN);
    line("Runs while awake, uninjured and", PALE);
    line("below the stress gate:", PALE);
    char row[16];
    snprintf(row, sizeof(row), "%u", static_cast<unsigned>(digiadv::stress_gate_limit()));
    line(row, PALE);
    line("Asleep or hurt: the clock stops.", PALE);
    line("", PALE);
    line("counters reset on evolution", DIM);
    line("the win ratio keeps for life", DIM);
    line("final form: time in form only,", DIM);
    line("no gate and no evolution", DIM);
  } else if (g_help_page == 3) {
    line("Care", CYAN);
    line("Hunger: four hearts, 100 points.", PALE);
    line("A call gives 10 minutes; a", PALE);
    line("missed call is one care mistake.", PALE);
    line("Mistakes cost Condition hearts,", PALE);
    line("Mood and the evolution caps.", PALE);
    line("", PALE);
    line("Energy: training 3, battle 5.", PALE);
    line("At zero the pet sleeps itself.", PALE);
    line("Bag B   Shop S", DIM);
  } else if (g_help_page == 4) {
    line("Sleep", CYAN);
    line("No schedule; sleep any time.", PALE);
    line("Going to bed has no penalty.", PALE);
    line("Energy and HP recover 1/min.", PALE);
    line("Sleep ends when both are full.", PALE);
    line("Waking early before full recovery", PALE);
    line("adds a sleep disturbance, not", PALE);
    line("a care mistake.", PALE);
    line("Needs and death clocks pause.", DIM);
    line("Zero energy: sleep, blue light.", DIM);
  } else if (g_help_page == 5) {
    line("Death rules", CYAN);
    line("Hunger: 20 empties per form.", PALE);
    line("Only a meter back at full", PALE);
    line("clears that count; a partial", PALE);
    line("meal leaves it standing.", PALE);
    line("Injuries: 12 through Stage III,", PALE);
    line("20 from Stage IV, per form.", PALE);
    line("Injured 6h without a break: death.", PALE);
    line("Sleep pauses these timers.", DIM);
    line("Sickness is not modelled.", DIM);
  } else {
    line("Neglect death", CYAN);
    line("Stage IV/V: 5 or more mistakes", PALE);
    line("once the stage clock has run", PALE);
    line("out and no evolution is ready.", PALE);
    line("Stage VI+: 5 or more mistakes", PALE);
    line("after 48h in the current form.", PALE);
    line("Final forms are not exempt.", PALE);
    line("One missed hunger call after", PALE);
    line("10 minutes = 1 care mistake.", PALE);
  }
  footer("A/D page   Tab/Esc back");
}

// Sleep animation: the pet stays still and only the letters move. Three "Z"s
// appear one after another and drift up, then the cycle restarts.
void sleep_letters(const digiadv::LocalState& pet, int x, int y) {
  static constexpr int kDx[3] = {34, 46, 58};
  static constexpr int kDy[3] = {-4, -15, -27};
  const int phase = static_cast<int>((pet.sleep_z_ms / 420u) % 4u);
  for (int i = 0; i < 3; ++i) {
    if (i > phase) break;                       // they arrive in sequence
    const int zx = x + kDx[i];
    // TFT_eSprite::print wraps an out-of-bounds cursor to the next row. A Z
    // drifting past the right edge therefore reappeared on the left; skip it
    // unless the whole default-font glyph fits in the 240 px screen.
    constexpr int kGlyphW = 6;
    if (zx < 0 || zx + kGlyphW > 240) continue;
    const uint16_t colour = (i == phase) ? PALE : DIM;
    text(zx, y + kDy[i], "Z", colour);
  }
}


// Seven 34 px cells span x=0..237 at the bottom of the 240x135 screen; the
// stride and slot order 0,1,2,3,5,6,7 come from the app image (0x3c135cb0 and
// the draw loop at 0x42043c36). Unselected cells use a dotted border, the
// selected one switches to corner brackets, as in the original capture.
void home_cell_border_w(int x, int y, int kW, int kH, bool selected) {
  ui.fillRect(x, y, kW, kH, TFT_BLACK);
  if (selected) {
    constexpr int kArm = 6;
    const uint16_t c = GREEN;
    for (int t = 0; t < 2; ++t) {
      ui.drawFastHLine(x + 1, y + t, kArm, c);
      ui.drawFastVLine(x + t, y + 1, kArm, c);
      ui.drawFastHLine(x + kW - 1 - kArm, y + t, kArm, c);
      ui.drawFastVLine(x + kW - 1 - t, y + 1, kArm, c);
      ui.drawFastHLine(x + 1, y + kH - 1 - t, kArm, c);
      ui.drawFastVLine(x + t, y + kH - kArm, kArm, c);
      ui.drawFastHLine(x + kW - 1 - kArm, y + kH - 1 - t, kArm, c);
      ui.drawFastVLine(x + kW - 1 - t, y + kH - kArm, kArm, c);
    }
    return;
  }
  // Dotted frame for the unselected cell — the widened last cell lost it before, which is
  // exactly the missing dots the owner saw on the rightmost button.
  const uint16_t c = 0x2BC5;
  for (int px = x; px < x + kW; px += 2) {
    ui.drawPixel(px, y, c);
    ui.drawPixel(px, y + kH - 1, c);
  }
  for (int py = y; py < y + kH; py += 2) {
    ui.drawPixel(x, py, c);
    ui.drawPixel(x + kW - 1, py, c);
  }
}

void home_cell_border(int x, int y, bool selected) {
  constexpr int kW = 34, kH = 26;
  ui.fillRect(x, y, kW, kH, TFT_BLACK);   // opaque plate over the background image
  if (selected) {
    constexpr int kArm = 6;
    const uint16_t c = GREEN;
    for (int t = 0; t < 2; ++t) {
      ui.drawFastHLine(x + 1, y + t, kArm, c);
      ui.drawFastVLine(x + t, y + 1, kArm, c);
      ui.drawFastHLine(x + kW - 1 - kArm, y + t, kArm, c);
      ui.drawFastVLine(x + kW - 1 - t, y + 1, kArm, c);
      ui.drawFastHLine(x + 1, y + kH - 1 - t, kArm, c);
      ui.drawFastVLine(x + t, y + kH - kArm, kArm, c);
      ui.drawFastHLine(x + kW - 1 - kArm, y + kH - 1 - t, kArm, c);
      ui.drawFastVLine(x + kW - 1 - t, y + kH - kArm, kArm, c);
    }
    return;
  }
  const uint16_t c = 0x2BC5;
  for (int px = x; px < x + kW; px += 2) {
    ui.drawPixel(px, y, c);
    ui.drawPixel(px, y + kH - 1, c);
  }
  for (int py = y; py < y + kH; py += 2) {
    ui.drawPixel(x, py, c);
    ui.drawPixel(x + kW - 1, py, c);
  }
}

void home_icon(int i, int x, int y, bool selected, bool disabled = false, int cell_w = 34) {
  if (cell_w != 34) home_cell_border_w(x, y, cell_w, 26, selected);
  else home_cell_border(x, y, selected);
  // Original home strip uses ROM frames 0,1,2,3,5,6,7; the 16x16 art sits
  // centred in the 34x26 cell.
  constexpr int kFrameForSlot[] = {0, 1, 2, 3, 5, 6, 7};
  const auto* bytes = digiadv::kOriginalHomeIconsRgb565 + kFrameForSlot[i] * 512;
  for (int row = 0; row < 16; ++row) for (int col = 0; col < 16; ++col) {
    const int offset = (row * 16 + col) * 2;
    const uint16_t pixel = bytes[offset] | (static_cast<uint16_t>(bytes[offset + 1]) << 8);
    // A disabled cell keeps its shape but loses its colours when unavailable to
    // an egg or when feeding/training/battle are locked during sleep.
    const uint16_t shown = disabled ? 0x4A69 : pixel;
    const int art_x = x + (cell_w - 16) / 2;
    if (pixel != 0xffff) ui.drawPixel(art_x + col, y + 5 + row, shown);
  }
}

// One 5-segment meter: coloured glyph plus five pale-green blocks, matching the
// three meters under the DIGI title in the original capture.
void home_meter(int x, int y, int kind, int value) {
  const uint16_t kSegOn = 0x97F2, kSegOff = 0x2BC5;
  if (kind == 0) {
    ui.fillRect(x + 2, y, 3, 3, 0xFD47);
    ui.fillRect(x + 1, y + 3, 5, 4, 0xFD47);
  } else if (kind == 1) {
    ui.fillRect(x + 3, y, 3, 3, YELLOW);
    ui.fillRect(x + 1, y + 3, 5, 2, YELLOW);
    ui.fillRect(x, y + 5, 3, 2, YELLOW);
  } else {
    ui.fillRect(x, y + 1, 3, 2, 0xFC76);
    ui.fillRect(x + 4, y + 1, 3, 2, 0xFC76);
    ui.fillRect(x + 1, y + 3, 5, 2, 0xFC76);
    ui.fillRect(x + 2, y + 5, 3, 2, 0xFC76);
  }
  // One cube is twenty units, as the owner specified. The cube in progress fills
  // proportionally, a pixel at a time: 25 shows one full cube plus a thin sliver
  // of the next instead of reading as a clean twenty.
  const int clamped = value < 0 ? 0 : (value > 100 ? 100 : value);
  for (int i = 0; i < 5; ++i) {
    const int cell_x = x + 9 + i * 9;
    const int remaining = clamped - i * 20;
    ui.fillRect(cell_x, y, 7, 7, kSegOff);
    if (remaining >= 20) {
      ui.fillRect(cell_x, y, 7, 7, kSegOn);
    } else if (remaining > 0) {
      const int width_px = (remaining * 7 + 19) / 20;   // rounding up keeps a trace visible
      ui.fillRect(cell_x, y, width_px, 7, kSegOn);
    }
  }
}

// Home pet: the logical art is 16x16 (the 32x32 arrays store each pixel twice
// for stages 1-6), drawn 3x = 48 px as measured on the original capture.
// [OUR IMPROVEMENT] Eye rectangles, hand-checked on the extracted 16x16 art so a
// blink reads as closed eyes and never paints over the head. Coordinates are in
// logical sprite pixels; x<0 means "no eye for this stage".
struct EyeRect { int x; int y; int w; int h; uint16_t fill; };
constexpr EyeRect kEyeRects[7][2] = {
    {{-1, 0, 0, 0, 0}, {-1, 0, 0, 0, 0}},                    // Digi-Egg: no face
    {{5, 12, 1, 2, 0x10A3}, {9, 12, 1, 2, 0x10A3}},          // Botamon
    {{7, 11, 2, 2, 0xF579}, {13, 11, 1, 2, 0xF579}},         // Koromon
    {{6, 4, 2, 2, 0xFF74}, {-1, 0, 0, 0, 0}},                // Agumon
    {{7, 3, 1, 2, 0x4945}, {-1, 0, 0, 0, 0}},                // Greymon
    {{8, 5, 1, 2, 0xA5B8}, {-1, 0, 0, 0, 0}},                // MetalGreymon
    {{7, 4, 2, 1, 0xA5B8}, {-1, 0, 0, 0, 0}},                // WarGreymon
};

void home_pet(const digiadv::LocalState& pet, int x, int y) {
  // The home screen used to draw the built-in line art for EVERY species, so a
  // Gabumon appeared as the line's stage shape. It now prefers the species sprite
  // and only falls back to the line art when the SD card has nothing for it.
  // Sleep is a still pose: always show frame 2 (index 1), never the walking
  // alternation driven by millis(). Only the Z letters animate while asleep.
  const int frame = pet.sleeping ? 1
      : (pet.injured ? (((millis() / 600u) % 3u == 2u) ? 1 : 0) : sprite_frame());
  // The frame comes from RAM here; the card is read only when the species or pose
  // changes, which is what took the stutter out of two pets on screen.
  const std::uint16_t* art = home_sprite(pet.species, frame);
  if (art == nullptr && pet.sleeping) art = home_sprite(pet.species, 0);
  if (art != nullptr) {
    constexpr int kScale = 2;                 // 32x32 -> 64x64
    constexpr int kFeet = 100;                // same baseline as the line art
    const bool mirror = pet.pet_dir > 0;      // art faces left, so flip when heading right
    const int left = x - 8;                   // centre 64 in the old 48-wide slot
    const int top = kFeet - 32 * kScale + (y - 52);
    for (int row = 0; row < 32; ++row) {
      for (int col = 0; col < 32; ++col) {
        const std::uint16_t colour = art[row * 32 + col];
        if (colour == digiadv_sd::kTransparentKey) continue;
        const int px = mirror ? left + (31 - col) * kScale : left + col * kScale;
        ui.fillRect(px, top + row * kScale, kScale, kScale, colour);
      }
    }
    return;
  }

  // Built-in line art fallback: the same 64 px box as the card sprite (scale 2, offset -8).
  // It used to draw at scale 3 straight from x, so a 96 px pet ran off the edge and looked
  // like it was walking into the wall.
  const int stage = line_stage_for(pet);
  const char* pixels = digiadv::kOriginalLineSprites[stage];
  constexpr int kScale = 2;
  constexpr int kSpan = 32 * kScale;              // 64 px
  const int left = x - 8;                         // same centring as the sprite path
  const int top = y + 48 - kSpan;                 // feet on the same baseline
  // Mirror when walking left: the original leaves the art unflipped, which is
  // the "walks backwards" quirk the owner wants corrected.
  const bool mirror = stage != 0 && pet.pet_dir > 0;
  for (int row = 0; row < 32; ++row) {
    for (int col = 0; col < 32; ++col) {
      const uint16_t color = digiadv::original_line_color(pixels[row * 32 + col]);
      if (!color) continue;
      const int px = mirror ? left + (31 - col) * kScale : left + col * kScale;
      ui.fillRect(px, top + row * kScale, kScale, kScale, color);
    }
  }
  if (!pet.sleeping && pet.pet_blinking) {
    for (const auto& eye : kEyeRects[stage]) {
      if (eye.x < 0) continue;
      const int ex = mirror ? left + kSpan - (eye.x + eye.w) * kScale : left + eye.x * kScale;
      ui.fillRect(ex, top + eye.y * kScale, eye.w * kScale, eye.h * kScale, eye.fill);
    }
  }
}

// Pixel reconstruction based on the owner's request: a squat, tiered mound with a
// broad base and uneven pyramid-like sides (not the old pawn-shaped curl).
// Keep the pink-violet body and yellow scent marks; only the larger broom moves.
void draw_dirt_pile(int x, int ground_y, int swept_columns = 0) {
  static constexpr char kPile[] =
      ".........ppppp........."
      "........ppppppp........"
      ".......ppppppppp......."
      "...y..ppppppppppp..Y..."
      ".....ppppppppppppp....."
      "....ppppppppppppppp...."
      "...ppppppppppppppppp..."
      "..ppppppppppppppppppp.."
      ".ppppppphppppppppppppp."
      "ppppppppppppppppppppppp"
      "ppppppppppppppppppppppp"
      "ppppppppppppppppppppppp"
      "dpppppppppppppppppppppd"
      ".dpppppppppppppppppppd."
      "..ddddpppppppppppdddd..";
  constexpr int kWidth = 23;
  constexpr int kHeight = (sizeof(kPile) - 1) / kWidth;
  constexpr std::uint16_t kYellow = 0xFFE0;
  constexpr std::uint16_t kGold = 0xD6A0;
  constexpr std::uint16_t kPink = 0xD81A;
  constexpr std::uint16_t kDarkPink = 0x780F;
  constexpr std::uint16_t kHighlight = 0xF49E;
  constexpr std::uint16_t kPinkHighlight = 0xEA3F;
  for (int row = 0; row < kHeight; ++row) {
    for (int col = 0; col < kWidth; ++col) {
      if (col < swept_columns) continue;
      const char pixel = kPile[row * kWidth + col];
      if (pixel == '.') continue;
      const std::uint16_t color = pixel == 'y' ? kYellow
                                  : pixel == 'Y' ? kGold
                                  : pixel == 'd' ? kDarkPink
                                  : pixel == 'h' ? kHighlight
                                  : pixel == 'P' ? kPinkHighlight
                                                 : kPink;
      ui.drawPixel(x + col, ground_y - kHeight + row, color);
    }
  }
}

// millis() wraps every 49.7 days. Comparing timestamps with `>=` breaks across the
// wrap; the signed difference is the comparison that stays correct on both sides.
bool time_reached(std::uint32_t now, std::uint32_t deadline) {
  return static_cast<std::int32_t>(now - deadline) >= 0;
}
bool time_before(std::uint32_t now, std::uint32_t deadline) {
  return static_cast<std::int32_t>(now - deadline) < 0;
}

int dirt_broom_x(std::uint32_t now_ms) {
  const std::uint32_t elapsed = now_ms - g_dirt_clean_start_ms;
  const std::uint32_t linear = elapsed >= kDirtCleanMs ? 1000u : elapsed * 1000u / kDirtCleanMs;
  // Smoothstep eases the sweep in and out so the broom does not start/stop abruptly.
  const std::uint32_t eased = linear * linear * (3000u - 2u * linear) / 1000000u;
  return -14 + static_cast<int>(eased) * 268 / 1000;
}

void draw_dirt_broom(std::uint32_t now_ms) {
  if (!g_dirt_cleaning) return;
  const int x = dirt_broom_x(now_ms);
  // Taller contrasting handle and a broad, bristled head so the cleanup action
  // reads clearly at Cardputer scale instead of looking like a tiny dash.
  ui.drawLine(x + 9, 72, x - 12, 96, 0x39E7);
  ui.drawLine(x + 7, 72, x - 14, 95, 0xF49E);
  ui.fillRect(x - 24, 92, 23, 8, 0xB2A5);
  ui.drawFastHLine(x - 23, 92, 21, YELLOW);
  ui.drawFastHLine(x - 22, 99, 19, 0x69A4);
  for (int i = 0; i < 6; ++i) {
    ui.drawFastVLine(x - 22 + i * 4, 96, 4, (i & 1) ? 0x69A4 : 0xD6A0);
  }
  if ((now_ms / 110u) & 1u) {
    ui.drawPixel(x - 29, 90, PALE);
    ui.drawPixel(x - 33, 96, YELLOW);
    ui.drawPixel(x - 27, 86, PALE);
  }
}

// Sleep look: dim the scene in place without covering it with a black plate.
void dim_for_sleep() {
  for (int y = 0; y < 135; ++y) {
    for (int x = 0; x < 240; ++x) {
      const std::uint16_t px = ui.readPixel(x, y);
      ui.drawPixel(x, y, static_cast<std::uint16_t>((px >> 1) & 0x7BEF));
    }
  }
}

void home() {
  bg_paint();
  // Night art is already dark; dimming it again would just be a black screen. A scene
  // with no night file has no such art, so the dim is what gives it a night look.
  if (state.sleeping && !g_bg_night_art) dim_for_sleep();
  const std::uint32_t egg_now = millis();
  const int egg_lift = static_cast<int>((egg_now / 220u) % 4u);            // 0..3 px bob
  const int egg_wobble = ((egg_now / 300u) % 4u == 1u) ? 1 : (((egg_now / 300u) % 4u == 3u) ? -1 : 0);
  const auto lane_x = [](int x, int minimum, int maximum) {
    return x < minimum ? minimum : (x > maximum ? maximum : x);
  };
  // Layout follows the original capture: two header rows, separator, pet in the
  // middle, seven-cell strip flush with the bottom edge.
  textf(2, 1, CYAN, "DIGI://0%u", static_cast<unsigned>(active_slot + 1));
  if (!sprite.sd_available) text(62, 1, "NOSD", RED);
  // This top-right badge is the original Wi-Fi/AP indicator, not a sleep label.
  // Sleep is already shown by the Z animation and dimmed scene.
  wifi_badge(200, 1);
  // Row 1, not row 2: row 2 belongs to the three meters, and the health meter's
  // segments reach x=170.
  // The left meter is hunger; the lightning glyph is energy.
  // Keep each value paired with its icon so the home indicator agrees with FOOD status.
  home_meter(2, 9, 0, state.hunger_hearts);
  home_meter(60, 9, 1, state.energy);
  home_meter(118, 9, 2, state.hp);
  ui.drawRect(198, 9, 16, 8, PALE);
  ui.fillRect(214, 11, 2, 4, PALE);
  // Real battery gauge: the icon used to show the pet's energy, which is why it moved with
  // the pet instead of the charge.
  const int battery = M5Cardputer.Power.getBatteryLevel();
  const int cells = battery < 0 ? 0 : (battery + 19) / 20;
  if (cells > 0) ui.fillRect(200, 11, (12 * cells) / 5, 4, battery <= 20 ? RED : CYAN);
  if (battery >= 0) textf(221, 9, PALE, "%d", battery);
  ui.drawFastHLine(0, 17, 240, 0x2BC5);
  // The original prints a status line here after an event ("database updated").
  if (g_message != nullptr && millis() < g_message_until) {
    text(2, 19, g_message, YELLOW);
  }
  if (state.injured) text_center(120, 28, "INJURED", RED);
  // Each slot owns a lane and a label, and switching pets only changes which one the
  // buttons drive. Slot 0 lives on the left, slot 1 on the right, so a pet never jumps
  // lanes when you press P and is still standing where you left it when you come back.
  constexpr int kLaneMin[2] = {8, 136};
  constexpr int kLaneMax[2] = {64, 184};
  for (int slot = 0; slot < 2; ++slot) {
    if (slot == 1 && !partner_active) break;
    const digiadv::LocalState& pet = (slot == static_cast<int>(active_slot)) ? state : partner;
    if (pet.species == nullptr) continue;
    const bool is_egg = pet.stage == 0;
    int x = 0;
    if (is_egg) {
      // An egg floats in place: the field centre when it is alone, a half each when a
      // second pet shares the screen (x+24 is the drawn centre of the 48 px sprite).
      x = (partner_active ? (slot == 0 ? 36 : 156) : 96) + egg_wobble;
      const int w = 24 - egg_lift * 4;
      ui.fillRect(x + 16 - w / 2, 88, w, 2, egg_lift ? 0x2124 : DIM);
    } else if (pet.sleeping) {
      // While asleep the pet is DRAWN where it nodded off, even if the model moved on.
      if (g_sleep_pet_x[slot] < 0)
        g_sleep_pet_x[slot] = static_cast<int>(pet.pet_left_milli / 1000);
      x = lane_x(g_sleep_pet_x[slot], kLaneMin[slot], kLaneMax[slot]);
    } else {
      g_sleep_pet_x[slot] = -1;
      x = lane_x(static_cast<int>(pet.pet_left_milli / 1000), kLaneMin[slot], kLaneMax[slot]);
    }
    const int lift = is_egg ? egg_lift : (!pet.sleeping && pet.pet_hop ? -1 : 0);
    home_pet(pet, x, 52 + lift);
    if (pet.sleeping) sleep_letters(pet, x, 52);
    if (partner_active) {
      text_center(x + 16, 24, slot == 0 ? "P1" : "P2",
                  slot == static_cast<int>(active_slot) ? CYAN : PALE);
    }
  }
  // Persistent piles are swept away one by one as the animated broom crosses them.
  // Both halves are drawn and both are swept by the single broom pass.
  const int broom_x = g_dirt_cleaning ? dirt_broom_x(millis()) : -1000;
  for (int slot = 0; slot < 2; ++slot) {
    if (slot == 1 && !partner_active) break;
    for (int i = 0; i < static_cast<int>(g_dirt[slot]); ++i) {
      const int x = kDirtX[slot][i];
      int swept_columns = g_dirt_cleaning ? broom_x - x : 0;
      if (swept_columns < 0) swept_columns = 0;
      if (swept_columns >= 23) continue;
      draw_dirt_pile(x, 99, swept_columns);
    }
  }
  draw_dirt_broom(millis());
  // 0 status, 1 feed, 2 training, 3 battle, 4 sleep, 5 registry, 6 settings.
  const bool egg = state.stage == 0;
  // Full-width plate under the strip (owner: a sliver of the background peeked out at the
  // right edge). The cells sit on top; the last one is widened to close the 2 px gap that
  // seven 34 px cells leave on a 240 px screen.
  constexpr int kHomeY = 109, kHomeH = 26;
  ui.fillRect(0, kHomeY, 240, kHomeH, TFT_BLACK);
  for (int i = 0; i < 7; ++i) {
    // Feeding, training and battle are unavailable to eggs and while the pet sleeps.
    // Baby: training is allowed, battle is not.
    const bool sleeping_action = state.sleeping && (i == 1 || i == 2 || i == 3);
    // The sleep slot greys out when there is nothing left to restore, matching the
    // model's refusal: a fully rested pet would wake on the next tick.
    const bool sleep_unavailable = i == 4 && !digiadv::can_sleep(state);
    const bool disabled = sleeping_action || sleep_unavailable ||
                          (egg && (i == 1 || i == 2 || i == 3)) ||
                          (state.stage >= 1 && state.stage <= 2 && i == 3);
    const int x = i * 34;
    const int w = (i == 6) ? (240 - x) : 34;      // 36 px for the last cell
    home_cell_border_w(x, kHomeY, w, kHomeH, i == static_cast<int>(state.home_icon));
    home_icon(i, x, kHomeY, i == static_cast<int>(state.home_icon), disabled, w);
  }
}

// Long names get a marquee instead of being cut off, but only while the cursor is on the
// row (owner's request). The row is filled with its own background first, then the two
// parked copies are drawn and everything outside the column is repainted, which is the
// clipping we can do without a scissor API.
void text_marquee(int x, int y, const char* s, std::uint16_t colour, int width,
                  std::uint16_t bg, bool active) {
  if (s == nullptr) return;
  const int text_w = static_cast<int>(strlen(s)) * 6;      // built-in font is 6 px wide
  ui.fillRect(x, y - 1, width, 10, bg);
  if (!active || text_w <= width) {
    // Clip at the field edge rather than drawing the whole string: TFT_eSPI wraps text
    // at the screen border, so an unselected long row (the Jogress line with an egg
    // name, for one) spilled its tail onto the next row and painted over it.
    const int right_edge = x + width;
    const int fits = width / 6;
    const int len = static_cast<int>(strlen(s));
    const int keep = len > fits ? (fits > 2 ? fits - 2 : fits) : len;
    for (int i = 0; i < keep; ++i) {
      const char glyph[2] = {s[i], '\0'};
      text(x + i * 6, y, glyph, colour);
    }
    // A cut row says so: without the dots a truncated egg name looks like the whole
    // answer, and the rest only appears once the row is selected.
    if (len > fits && fits > 2) text(x + (fits - 2) * 6, y, "..", colour);
    return;
  }
  // Do not rely on TFT_eSPI's text clipping: on Cardputer it clips primitives
  // but can let the second marquee copy paint over adjacent labels. Render only
  // complete 6px glyph cells whose bounds fit the field.
  const int gap = 18;
  const int span = text_w + gap;
  const int off = static_cast<int>((millis() / 45u) % static_cast<std::uint32_t>(span));
  const int right = x + width;
  for (int copy = 0; copy < 2; ++copy) {
    const int copy_x = x - off + copy * span;
    for (int i = 0; s[i] != '\0'; ++i) {
      const int glyph_x = copy_x + i * 6;
      if (glyph_x < x || glyph_x + 6 > right) continue;
      char glyph[2] = {s[i], '\0'};
      text(glyph_x, y, glyph, colour);
    }
  }
}

void care() {
  if (state.care_item >= 4) { state.care_item = 0; state.cursor = 0; }
  ui.fillScreen(TFT_BLACK);
  text(4, 3, active_slot == 0 ? "DIGI://01" : "DIGI://02", CYAN);
  text(62, 3, "FOOD / MEDICINE", PALE);
  textf(187, 3, PALE, "DP %u", state.dp);
  ui.drawFastHLine(4, 18, 232, DIM);
  textf(5, 22, PALE, "HUNGER %u/100", static_cast<unsigned>(state.hunger_hearts));
  textf(92, 22, PALE, "MOOD %u", static_cast<unsigned>(state.bond));
  // The gauge takes a 0..100 value and does its own scaling to the bar width, so the
  // percentage must not be pre-scaled: multiplying by 70/100 first squared the scale,
  // which left the bar at a fraction of its width even at a full stomach (100 showed
  // about two thirds, 19 showed a stub).
  bar(161, 24, 70, state.hunger_hearts, GREEN);

  static const char* names[] = {"Normal Meat", "Large Meat",
                                "Nutri Meal", "Medicine"};
  static constexpr std::size_t slots[] = {0, 1, 2, 5};
  for (int i = 0; i < 4; ++i) {
    const int col = i % 2, row = i / 2;
    const int x = col ? 122 : 4, y = 36 + row * 19;
    const bool selected = i == static_cast<int>(state.care_item);
    ui.drawRect(x, y, 114, 16, GREEN);
    if (selected) ui.fillRect(x + 1, y + 1, 112, 14, GREEN);
    const unsigned count = state.items[slots[i]];
    item_icon(digiadv::kItems[slots[i]], x + 2, y + 3,
              selected ? TFT_BLACK : YELLOW);
    text_marquee(x + 13, y + 2, names[i], selected ? TFT_BLACK : PALE,
                 70, selected ? GREEN : TFT_BLACK, selected);
    textf(x + 87, y + 2, selected ? TFT_BLACK : (count ? PALE : DIM), "x%u", count);
  }
  static const char* full_names[] = {"Normal Meat", "Large Meat",
                                     "Nutrition Meal", "Healing Medicine"};
  static const char* effects[] = {"FULL +25  MOOD +2", "FULL +60  MOOD +3",
                                  "FULL +45  MOOD +8  EN +10",
                                  "CURE INJURY  HP +10  EN -5"};
  text(5, 96, full_names[state.care_item % 4], PALE);
  text(5, 108, effects[state.care_item % 4], YELLOW);
  footer("ARROWS SELECT  ENTER USE  S SHOP  B BAG");
}
// Which pet the status pages describe. P flips this instead of opening a menu: the two
// pets share the screens, only the numbers change.
bool g_status_view_partner = false;

void draw();

// Average draw cost over the last hundred frames, logged once a minute. It exists so a
// performance change can be argued with numbers from the device, not with how it feels.
static std::uint32_t g_frame_us_sum = 0;
static std::uint32_t g_frame_count = 0;
static std::uint32_t g_frame_log_ms = 0;   // defined below; the repeat needs a redraw per step

// Scrolling the status pages by holding a key. A fresh press is still handled by
// key(), so the repeat only starts after a short hold and then runs while the key
// stays down; releasing stops it. Without this the pages had to be tapped row by row.
void status_scroll_by(int step) {
  if (step == 0) return;
  if (state.status_page == 2) {
    int scroll = g_evo_card_scroll + step;
    if (scroll < 0) scroll = 0;
    if (scroll > kEvoMaxScroll) scroll = kEvoMaxScroll;   // status() clamps to the real row count
    g_evo_card_scroll = scroll;
    return;
  }
  int& scroll = g_status_scroll[state.status_page < 3 ? state.status_page : 0];
  scroll += step;
  if (scroll < 0) scroll = 0;
  // The real limit is the row count, which only status() knows; it clamps to
  // `count - kVisible` before drawing. A hard 24 here silently cut the tail off the
  // page once a conditional row (Item bonus) pushed the RECORD block down: the block
  // heading showed and its two values never did.
  if (scroll > 39) scroll = 39;   // one less than the 40-row buffer
}

// The same hold-to-scroll serves every list: the status pages, the species
// catalogue and the reference sheet. A fresh press is still handled by key(),
// so the repeat only starts after a short hold and then steps while the key
// stays down; releasing stops it.
void tick_list_repeat() {
  static int held_dir = 0;
  static std::uint32_t next_ms = 0;
  const bool list_screen = state.screen == LocalScreen::StatusPage ||
                           state.screen == LocalScreen::Catalog ||
                           state.screen == LocalScreen::Reference;
  if (!list_screen) {
    held_dir = 0;
    return;
  }
  // isKeyPressed is non-const in this component, so the object is used directly.
  const bool up_held = M5Cardputer.Keyboard.isKeyPressed(';') ||
                       M5Cardputer.Keyboard.isKeyPressed(':');
  const bool down_held = M5Cardputer.Keyboard.isKeyPressed('.') ||
                         M5Cardputer.Keyboard.isKeyPressed('>');
  const int want = down_held == up_held ? 0 : (down_held ? 1 : -1);
  const std::uint32_t now = millis();
  if (want == 0) {
    held_dir = 0;
    return;
  }
  if (want != held_dir) {
    // The press itself already moved one row; hold before repeating.
    held_dir = want;
    next_ms = now + 500u;
    return;
  }
  if (static_cast<std::int32_t>(now - next_ms) < 0) return;
  if (state.screen == LocalScreen::StatusPage) {
    status_scroll_by(want);
  } else if (state.screen == LocalScreen::Catalog) {
    digiadv::move_catalog(state, want);
  } else {
    const int last = g_ref_lines > kRefRows ? g_ref_lines - kRefRows : 0;
    g_ref_scroll += want;
    if (g_ref_scroll < 0) g_ref_scroll = 0;
    if (g_ref_scroll > last) g_ref_scroll = last;
  }
  next_ms = now + 40u;
  draw();
}

void status() {
  const digiadv::LocalState& s = (g_status_view_partner && partner_active) ? partner : state;
  // Three pages, one subject each: the pet itself, the pools that train it, and
  // where it can evolve. Left/right turns the page; up/down scrolls the list,
  // because the full-word labels no longer fit one screen.
  static const char* const kTitles[3] = {"STATUS", "TRAINING", "EVOLUTION"};
  const std::uint8_t page = state.status_page < 3 ? state.status_page : 0;
  char counter[8];
  snprintf(counter, sizeof(counter), "%u/3", static_cast<unsigned>(page + 1));
  top_with_slot(kTitles[page], "", (active_slot ^ ((g_status_view_partner && partner_active) ? 1u : 0u)));
  text_right(232, 3, counter, PALE);
  if (page != 2) {
    // Every page uses the same block language: a yellow heading, a full-width
    // rule under it, then the values. A block that is short still gets its rule,
    // and one blank row separates blocks.
    static char lines[40][48];
    static std::uint16_t colours[40];
    static bool rules[40];
    int count = 0;
    const auto add_text = [&](std::uint16_t colour, const char* line) {
      if (count < 40) {
        snprintf(lines[count], sizeof(lines[0]), "%s", line);
        colours[count] = colour;
        rules[count] = false;
      }
      ++count;
    };
    const auto add_rule = [&]() {
      if (count < 40) {
        lines[count][0] = '\0';
        colours[count] = DIM;
        rules[count] = true;
      }
      ++count;
    };
    const auto add_block = [&](const char* title) {
      add_text(YELLOW, title);
      add_rule();
    };
    char buf[48];
    static const char* const kStatLabel[6] = {"Life", "Melee Attack", "Melee Defense",
                                              "Ranged Attack", "Ranged Defense", "Speed"};
    if (page == 0) {
      const digiadv::BattleForm* form = s.species ? digiadv::battle_form_by_name(s.species) : nullptr;
      const std::uint16_t max_hp = form ? digiadv::battle_max_hp(*form, s.battle_stat[0]) : 100;
      const std::uint32_t age_seconds = s.clock_seconds > s.hatched_clock_seconds
                                            ? s.clock_seconds - s.hatched_clock_seconds : 0;
      char age_label[12];
      add_block("INFO");
      snprintf(buf, sizeof(buf), "Stage %u  %s", static_cast<unsigned>(s.stage),
               s.species ? s.species : "-");
      add_text(PALE, buf);
      format_clock_label(age_label, sizeof(age_label), age_seconds);
      snprintf(buf, sizeof(buf), "Age %s", age_label);
      add_text(PALE, buf);
      add_text(PALE, "");
      add_block("CHARACTERISTICS");
      if (form != nullptr) {
        snprintf(buf, sizeof(buf), "Battle Power %u",
                 static_cast<unsigned>(form->power) + s.trait_power);
        add_text(PALE, buf);
      } else {
        add_text(PALE, "Battle Power unknown");
      }
      snprintf(buf, sizeof(buf), "HP %u/%u",
               static_cast<unsigned>(digiadv::battle_hp_from_percent(s.hp, max_hp)),
               static_cast<unsigned>(max_hp));
      add_text(PALE, buf);
      if (s.trait_power != 0) {
        snprintf(buf, sizeof(buf), "Item bonus +%u", static_cast<unsigned>(s.trait_power));
        add_text(DIM, buf);
      }
      add_text(PALE, "");
      add_block("STATS");
      for (int i = 0; i < 6; ++i) {
        const unsigned bonus = i == 1 ? s.perm_attack : (i == 2 ? s.perm_defense : 0u);
        snprintf(buf, sizeof(buf), "%s %u", kStatLabel[i],
                 static_cast<unsigned>(s.battle_stat[i]) + bonus);
        add_text(PALE, buf);
      }
      add_text(PALE, "");
      add_block("CARE");
      snprintf(buf, sizeof(buf), "Care mistakes %u", static_cast<unsigned>(s.mistakes));
      add_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Injuries %u", static_cast<unsigned>(s.injuries));
      add_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Overfeed %u", static_cast<unsigned>(s.overfeed));
      add_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Sleep disturbances %u",
               static_cast<unsigned>(s.sleep_disturbances));
      add_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Condition %u/4",
               static_cast<unsigned>(digiadv::condition_hearts(s)));
      add_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Effort %u/4", static_cast<unsigned>(digiadv::effort_hearts(s)));
      add_text(PALE, buf);
      // Mood is a live gate from stage III up, so it belongs with the care counters.
      snprintf(buf, sizeof(buf), "Mood %u", static_cast<unsigned>(s.bond));
      add_text(PALE, buf);
      add_text(PALE, "");
      add_block("RECORD");
      const std::uint16_t local_wins = s.wins >= s.link_wins
                                           ? static_cast<std::uint16_t>(s.wins - s.link_wins) : 0;
      const unsigned local_rate = s.battles
          ? static_cast<unsigned>(static_cast<std::uint32_t>(local_wins) * 100u / s.battles) : 0u;
      snprintf(buf, sizeof(buf), "Battles %u  Wins %u  %u%%", static_cast<unsigned>(s.battles),
               static_cast<unsigned>(local_wins), local_rate);
      add_text(PALE, buf);
      const std::uint32_t online_total = static_cast<std::uint32_t>(s.link_wins) + s.link_losses;
      const unsigned online_rate = online_total
          ? static_cast<unsigned>(static_cast<std::uint32_t>(s.link_wins) * 100u / online_total)
          : 0u;
      snprintf(buf, sizeof(buf), "Online battles %u  Wins %u  %u%%",
               static_cast<unsigned>(online_total), static_cast<unsigned>(s.link_wins),
               online_rate);
      add_text(PALE, buf);
    } else {
      add_block("ENERGY");
      snprintf(buf, sizeof(buf), "Energy %u/100", static_cast<unsigned>(s.energy));
      add_text(PALE, buf);
      add_text(PALE, "");
      add_block("POOLS");
      for (int i = 0; i < 6; ++i) {
        snprintf(buf, sizeof(buf), "%s %u/100", kStatLabel[i],
                 static_cast<unsigned>(s.stat_pool[i]));
        add_text(PALE, buf);
      }
      add_text(PALE, "");
      add_block("PROGRESS");
      snprintf(buf, sizeof(buf), "Trainings %u", static_cast<unsigned>(s.training_actions));
      add_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Battles %u", static_cast<unsigned>(s.battles_for_evolution));
      add_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Effort %u/4", static_cast<unsigned>(digiadv::effort_hearts(s)));
      add_text(PALE, buf);
      add_text(DIM, "One Effort heart per 10 trainings");
      add_text(DIM, "or battles, maximum 4");
    }
    constexpr int kVisible = 8;
    int scroll = g_status_scroll[page];
    if (scroll > count - kVisible) scroll = count > kVisible ? count - kVisible : 0;
    if (scroll < 0) scroll = 0;
    g_status_scroll[page] = scroll;
    for (int i = 0; i < kVisible; ++i) {
      const int idx = scroll + i;
      if (idx >= count) break;
      const int y = 20 + i * 12;
      if (rules[idx]) ui.drawFastHLine(0, y + 5, 240, colours[idx]);
      else text(4, y, lines[idx], colours[idx]);
    }
    if (count > kVisible) {
      textf_right(206, 3, DIM, "%d/%d", scroll + 1, count - kVisible + 1);
    }
  } else {
    // Evolution card: the branches out of the current form with their conditions spelled out,
    // plus the stage gate. Lines are short so nothing is cut; left/right scrolls.
    // 96 rows: the widest form has ten branches with several condition lines each, plus
    // the Jogress block. The old 48 dropped the tail silently; this leaves headroom so a
    // future branch does not quietly truncate the card again.
    static char ev_lines[96][48];
    static std::uint16_t ev_colours[96];
    static bool ev_rules[96];
    static int ev_count = 0;
    static std::uint8_t ev_built = 255;
    static const char* ev_species = nullptr;
    static std::uint32_t ev_seen_generation = 0xFFFFFFFFu;
    if (ev_built != s.stage || ev_species != s.species ||
        ev_seen_generation != g_seen_species_generation) {
      ev_built = s.stage;
      ev_species = s.species;
      ev_seen_generation = g_seen_species_generation;
      ev_count = 0;
      g_evo_card_scroll = 0;
      // Same block language as the other pages: yellow heading, full-width rule,
      // then values. Condition lines are indented and dim so the target names
      // stay readable.
      const auto push_text = [&](std::uint16_t colour, const char* txt) {
        if (ev_count < 96) {
          snprintf(ev_lines[ev_count], sizeof(ev_lines[0]), "%s", txt);
          ev_colours[ev_count] = colour;
          ev_rules[ev_count] = false;
          ++ev_count;
        }
      };
      const auto push_rule = [&]() {
        if (ev_count < 96) {
          ev_lines[ev_count][0] = '\0';
          ev_colours[ev_count] = DIM;
          ev_rules[ev_count] = true;
          ++ev_count;
        }
      };
      const auto push = [&](const char* txt) {
        push_text(txt[0] == ' ' ? DIM : PALE, txt);
      };
      push_text(YELLOW, "EVOLUTION");
      push_rule();
      // Row 2 is the live countdown; it is rewritten every frame after this cache
      // is built, so it scrolls with the list instead of sticking to the top.
      push_text(PALE, "Evolution");
      push_text(PALE, "");
      char buf[48];
      char duration[12];
      const auto gate = digiadv::gate_info(s.stage);
      // A form with nothing to evolve into has no gate to show: printing a dwell
      // time and counters for it read as requirements the pet could still meet.
      if (digiadv::form_is_final(s)) {
        push_text(YELLOW, "STAGE GATE");
        push_rule();
        push_text(PALE, "Final form");
        push_text(DIM, "No further evolution");
        push_text(DIM, "from this form");
      } else {
      push_text(YELLOW, "STAGE GATE");
      push_rule();
      format_duration_label(duration, sizeof(duration), gate.seconds);
      snprintf(buf, sizeof(buf), "Time %s", duration);
      push_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Trainings required %u", static_cast<unsigned>(gate.trainings));
      push_text(PALE, buf);
      snprintf(buf, sizeof(buf), "Proficiency required %u", static_cast<unsigned>(gate.proficiency));
      push_text(PALE, buf);
      }
      if (!digiadv::form_is_final(s) && s.stage >= digiadv::kMoodGateFromStage) {
        snprintf(buf, sizeof(buf), "Mood required %u", static_cast<unsigned>(digiadv::kMoodEvolveMin));
        push_text(PALE, buf);
        snprintf(buf, sizeof(buf), "Mood now %u", static_cast<unsigned>(s.bond));
        push_text(s.bond >= digiadv::kMoodEvolveMin ? PALE : DIM, buf);
      } else {
        push_text(DIM, "Mood not required yet");
      }
      push_text(PALE, "");
      push_rule();
      // Count first: the widest forms have ten ordinary branches, so a hard cap of six
      // silently hid real routes. Render what fits and state the remainder instead of
      // dropping it.
      constexpr int kMaxBranches = 12;
      int shown = 0;
      char last_branch_name[28] = {0};
      int branch_total = 0;
      int form_total = 0;
      int fusion_total = 0;
      for (std::size_t i = 0; i < digiadv::evolution_rule_count(); ++i) {
        const digiadv::EvolutionRule& r = digiadv::kEvolutionRules[i];
        if (s.species == nullptr) break;
        if (!same_species_name(r.from, s.species)) continue;
        // A row from another device line is not a branch this pet can ever take, so it
        // must not be counted: Coronamon's Vital Bracelet fusion is not a second form.
        if (digiadv::evolution_egg_is_other_device(r.eggs)) continue;
        // Nor is a row published for a different Digitama: "not on your Digitama" read
        // as a second form that was simply broken. The card now lists what THIS pet can
        // take, and the count says the same.
        if (!digiadv::evolution_egg_allows(r.eggs, s.origin_egg_id)) continue;
        if (digiadv::evolution_is_jogress_row(r.flags)) {
          // Counted apart: a fusion needs a partner, but leaving it out of the heading
          // made a form with three published routes read as "1 forms".
          bool seen_fusion = false;
          for (std::size_t j = 0; j < i; ++j) {
            const digiadv::EvolutionRule& earlier = digiadv::kEvolutionRules[j];
            if (!same_species_name(earlier.from, r.from)) continue;
            if (!digiadv::evolution_is_jogress_row(earlier.flags)) continue;
            if (same_species_name(earlier.to, r.to)) { seen_fusion = true; break; }
          }
          if (!seen_fusion) ++fusion_total;
          continue;
        }
        ++branch_total;
        bool seen = false;
        for (std::size_t j = 0; j < i; ++j) {
          const digiadv::EvolutionRule& earlier = digiadv::kEvolutionRules[j];
          if (!same_species_name(earlier.from, r.from)) continue;
          if (same_species_name(earlier.to, r.to)) { seen = true; break; }
        }
        if (!seen) ++form_total;
      }
      // The count belongs on screen: the card lists the forms, and "5 entries" against a
      // card's 10 is impossible to settle by eye without it.
      {
        char heading[44];
        if (fusion_total > 0) {
          snprintf(heading, sizeof(heading), "Evolves to (%d forms, %d fusions)",
                   form_total, fusion_total);
        } else {
          snprintf(heading, sizeof(heading), "Evolves to (%d forms)", form_total);
        }
        push_text(YELLOW, heading);
      }
      for (std::size_t i = 0;
           i < digiadv::evolution_rule_count() && shown < kMaxBranches; ++i) {
        const digiadv::EvolutionRule& rule = digiadv::kEvolutionRules[i];
        if (s.species == nullptr) break;
        const char* a = rule.from;
        const char* b = s.species;
        while (*a != '\0' && *a == *b) { ++a; ++b; }
        if (*a != *b) continue;
        // Jogress routes are not auto-evolutions, so they are listed in their own block
        // below; skipping them here used to hide them from the screen completely, as if
        // the form had no other way out.
        // A Jogress row is listed in its own block below: the requirement is a partner,
        // and one pair can also be a plain evolution (Garurumon -> Metal Mamemon on
        // Ver.2), so this has to be judged per row, not per pair name.
        if (digiadv::evolution_is_jogress_row(rule.flags)) continue;
        if (digiadv::evolution_egg_is_other_device(rule.eggs)) continue;
        if (!digiadv::evolution_egg_allows(rule.eggs, s.origin_egg_id)) continue;
        // A branch published as alternatives has one row per alternative; the name is
        // printed once and the rest read "or", so a five-way route does not look like
        // five different forms.
        const char* previous_to = shown > 0 ? last_branch_name : nullptr;
        const char* shown_name = species_is_discovered(rule.to) ? rule.to : "???";
        if (previous_to != nullptr && same_species_name(previous_to, rule.to)) {
          // An alternative of the same form. The marker carries the name too: a bare
          // "or" next to an undiscovered "???" read as if a second, nameless form
          // existed.
          char alt[32];
          snprintf(alt, sizeof(alt), "or %s", shown_name);
          push(alt);
        } else {
          push(shown_name);
          snprintf(last_branch_name, sizeof(last_branch_name), "%s", rule.to);
        }
        // Which Digitama this branch belongs to, and whether the pet on screen has it.
        // Naming the product was not enough: the question a player asks is "can MY egg
        // take this route", and a Pendulum-born Gabumon must not read the Ver.1-5
        // branches as its own. A curated edge names one exact Digitama, because a Baby I
        // can hatch from more than one egg.
        if (rule.eggs != 0) {
          char egg_line[40];
          snprintf(egg_line, sizeof(egg_line), "  %s", digiadv::evolution_egg_label(rule.eggs));
          push_text(DIM, egg_line);
          if (!digiadv::evolution_egg_allows(rule.eggs, s.origin_egg_id))
            push_text(RED, "  not on your Digitama");
        }
        if ((rule.flags & 0x80u) != 0) { push(" needs unlisted terms"); ++shown; continue; }
        // Every bound the model can actually evaluate, not just the first four: the
        // Pendulum branches are often gated on Condition/Effort hearts alone, and
        // printing "no extra terms" for them was simply wrong.
        const struct { std::uint16_t bit, lo, hi; const char* tag; const char* unit; } f[] = {
            {1u << 0, rule.care_min, rule.care_max, "care mistakes", ""},
            {1u << 1, rule.train_min, rule.train_max, "training", ""},
            {1u << 2, rule.battle_min, rule.battle_max, "battles", ""},
            {1u << 3, rule.disturb_min, rule.disturb_max, "disturbances", ""},
            {1u << 4, rule.condition_min, rule.condition_max, "Condition", " hearts"},
            {1u << 5, rule.effort_min, rule.effort_max, "Effort", " hearts"},
            // Overfeeding is evaluated by the model too; leaving it out is what made
            // branches with only that term read "no extra terms". Link battles are
            // printed by format_link_evolution_requirement below, so adding bit 9 here
            // would list the same requirement twice.
            {1u << 8, rule.overfeed_min, rule.overfeed_max, "overfeed", ""},
        };
        bool any = false;
        for (const auto& one : f) {
          if ((rule.flags & one.bit) == 0) continue;
          if (one.hi == 999) {
            snprintf(buf, sizeof(buf), " %s %u+%s", one.tag, static_cast<unsigned>(one.lo), one.unit);
          } else {
            snprintf(buf, sizeof(buf), " %s %u-%u%s", one.tag, static_cast<unsigned>(one.lo),
                     static_cast<unsigned>(one.hi), one.unit);
          }
          push(buf);
          any = true;
        }
        if ((rule.flags & (1u << 6)) != 0) {
          snprintf(buf, sizeof(buf), " win rate %u%%+", static_cast<unsigned>(rule.win_ratio_min));
          push(buf);
          any = true;
        }
        if (format_link_evolution_requirement(buf, sizeof(buf), rule)) {
          push(buf);
          any = true;
        }
        if (format_slot_evolution_requirement(buf, sizeof(buf), rule)) {
          push(buf);
          any = true;
        }
        // No evaluable term is not the same as "this branch is free": several routes
        // (every CWaC card among them) are published without any condition text at all,
        // and the old wording read as if the card had simply failed to print them.
        if (!any) push("  no terms published");
        ++shown;
      }
      if (shown == 0) push(" none recorded");
      if (branch_total > shown) {
        snprintf(buf, sizeof(buf), " +%d more branches", branch_total - shown);
        push(buf);
      }
      // A Mode Change is an action, not a gate: the canon lists it with no counters, no
      // time and no battles, so the card names the alternate form and says what it takes.
      {
        int modes = 0;
        for (std::size_t i = 0; i < digiadv::mode_change_count(); ++i) {
          const digiadv::ModeChangeRule& m = digiadv::kModeChanges[i];
          if (!same_species_name(m.from, s.species)) continue;
          if (modes == 0) {
            push_text(PALE, "");
            push_text(YELLOW, "Mode change");
            push_rule();
          }
          push(species_is_discovered(m.to) ? m.to : "???");
          push(" press M");
          ++modes;
        }
        if (modes == 0) {
          push_text(PALE, "");
          push_text(YELLOW, "Mode change");
          push_rule();
          push(" none for this form");
        }
      }
      // Jogress block: a fusion is not something the stage clock can deliver, so it is
      // named separately and always carries the partner requirement.
      constexpr int kMaxJogress = 8;
      int jogress_shown = 0;
      int jogress_total = 0;
      if (s.species != nullptr) {
        for (std::size_t i = 0; i < digiadv::evolution_rule_count(); ++i) {
          const digiadv::EvolutionRule& r = digiadv::kEvolutionRules[i];
          if (!digiadv::evolution_is_jogress_row(r.flags)) continue;
          if (!digiadv::evolution_egg_allows(r.eggs, s.origin_egg_id)) continue;
          if (!same_species_name(r.from, s.species)) continue;
          ++jogress_total;
        }
        for (std::size_t i = 0;
             i < digiadv::evolution_rule_count() && jogress_shown < kMaxJogress; ++i) {
          const digiadv::EvolutionRule& rule = digiadv::kEvolutionRules[i];
          if (!digiadv::evolution_is_jogress_row(rule.flags)) continue;
          if (!digiadv::evolution_egg_allows(rule.eggs, s.origin_egg_id)) continue;
          const char* a = rule.from;
          const char* b = s.species;
          while (*a != '\0' && *a == *b) { ++a; ++b; }
          if (*a != *b) continue;
          if (jogress_shown == 0) {
            push_text(PALE, "");
            push_text(YELLOW, "Jogress to");
            push_rule();
          }
          // A fusion can be bound to the eggs its chart publishes it for: Greymon
          // reaches Cyberdramon on Metal Empire and Asuramon on Virus Busters. The row
          // stays a plain target name; when this pet's egg does not have the route the
          // following line says which egg does, which reads better than bracketed labels
          // on every row.
          const digiadv::JogressRule* jr = jogress_rule_for(rule.from, rule.to);
          const std::uint16_t rule_eggs = jr != nullptr ? jr->eggs : 0;
          const bool egg_allowed =
              rule_eggs == 0 || (rule_eggs & digiadv::egg_mask_for(s.origin_egg_id)) != 0;
          push(species_is_discovered(rule.to) ? rule.to : "???");
          if (!format_jogress_evolution_requirement(buf, sizeof(buf), rule))
            snprintf(buf, sizeof(buf), " needs a partner");
          push(buf);
          if (!egg_allowed) {
            char egg_label[28] = {0};
            for (std::uint8_t e = 0; e < 16; ++e) {
              if ((rule_eggs & digiadv::egg_mask_for(e)) == 0) continue;
              const char* egg = digiadv::egg_name_at(e);
              if (egg == nullptr) continue;
              snprintf(egg_label, sizeof(egg_label), "%s", egg);
              // "Digitama" only costs columns in a 48-wide row.
              for (char* q = egg_label; *q; ++q) {
                if (q[0] == ' ' && q[1] == 'D' && q[2] == 'i' && q[3] == 'g') { *q = '\0'; break; }
              }
              break;
            }
            snprintf(buf, sizeof(buf), " needs %s egg",
                     egg_label[0] != '\0' ? egg_label : "another");
            push(buf);
          }
          ++jogress_shown;
        }
        if (jogress_shown == 0) {
          push_text(PALE, "");
          push_text(YELLOW, "Jogress to");
          push_rule();
          push(" none for this form");
        } else if (jogress_total > jogress_shown) {
          snprintf(buf, sizeof(buf), " +%d more fusions", jogress_total - jogress_shown);
          push(buf);
        }
      }
    }
    // Keep the countdown row current without rebuilding the whole branch list.
    if (ev_count > 2) {
      char done_label[12], span_label[12];
      if (s.stage == 0) {
        const std::uint32_t hatch_total = digiadv::HatchConfig{}.hatch_ms / 1000u;
        std::uint32_t hatch_done = s.egg_timer_ms / 1000u;
        if (hatch_done > hatch_total) hatch_done = hatch_total;
        format_duration_label(done_label, sizeof(done_label), hatch_done);
        format_duration_label(span_label, sizeof(span_label), hatch_total);
        snprintf(ev_lines[2], sizeof(ev_lines[2]), "Hatch %s / %s", done_label, span_label);
      } else if (digiadv::form_is_final(s)) {
        // No clock and no gate: the row says so instead of counting to a target that
        // does not exist.
        snprintf(ev_lines[2], sizeof(ev_lines[2]), "Final form");
      } else {
        const auto gate = digiadv::gate_info(s.stage);
        format_duration_label(done_label, sizeof(done_label), s.stage_timer_ms / 1000u);
        format_duration_label(span_label, sizeof(span_label), gate.seconds);
        snprintf(ev_lines[2], sizeof(ev_lines[2]), "Evolution %s / %s", done_label, span_label);
      }
    }
    constexpr int kEvoVisible = 8;
    if (g_evo_card_scroll > ev_count - kEvoVisible) {
      g_evo_card_scroll = ev_count > kEvoVisible ? ev_count - kEvoVisible : 0;
    }
    for (int i = 0; i < kEvoVisible; ++i) {
      const int idx = g_evo_card_scroll + i;
      if (idx >= ev_count) break;
      const int y = 20 + i * 12;
      if (ev_rules[idx]) ui.drawFastHLine(0, y + 5, 240, ev_colours[idx]);
      else text(4, y, ev_lines[idx], ev_colours[idx]);
    }
    if (ev_count > kEvoVisible) {
      textf_right(206, 3, DIM, "%u/%u", static_cast<unsigned>(g_evo_card_scroll + 1),
                  static_cast<unsigned>(ev_count - kEvoVisible + 1));
    }
  } footer("L/R page  U/D scroll  P  Esc back"); }
void training_menu() {
  // The device's menu, from the owner's photo: two columns of three modes with their values,
  // a rule, then life/threshold on the left and EV/cost on the right.
  //   DIGI TRAINING                    EN 100
  //   [icon] STAMINA 50   |  [icon] STRENGTH 11
  //   [icon] DEFENSE  9   |  [icon] SHOOTING  13
  //   [icon] RESIST   9   |  [icon] AGILITY  21
  //   LIFE 50             |  EV 0/100
  //                         |  +5 EV
  //   arrows select  Enter train  Esc back
  top_with_slot("DIGI TRAINING", "", active_slot);
  textf(196, 3, PALE, "EN %u", static_cast<unsigned>(state.energy));
  static const char* const kNames[6] = {
      "STAMINA", "STRENGTH", "DEFENSE", "SHOOTING", "RESIST", "AGILITY"};
  for (int i = 0; i < 6; ++i) {
    // Row-major order matches the original two-column grid:
    // STAMINA | STRENGTH, DEFENSE | SHOOTING, RESIST | AGILITY.
    const int col = i % 2;
    const int row = i / 2;
    const int x = 4 + col * 118;
    const int y = 22 + row * 18;
    constexpr int kCellWidth = 112;
    constexpr int kCellHeight = 16;
    const bool sel = i == static_cast<int>(state.cursor);
    ui.drawRect(x, y, kCellWidth, kCellHeight, GREEN);
    if (sel) ui.fillRect(x + 1, y + 1, kCellWidth - 2, kCellHeight - 2, GREEN);
    training_icon(static_cast<unsigned>(i), x + 2, y + 3,
                  sel ? TFT_BLACK : CYAN);
    textf(x + 13, y + 3, sel ? TFT_BLACK : PALE, "%s", kNames[i]);
  }
  ui.drawFastHLine(4, 78, 232, DIM);
  const unsigned mode = static_cast<unsigned>(state.cursor) % 6u;
  static const char* const kStatNames[6] = {
      "LIFE", "MEL ATK", "MEL DEF", "RNG ATK", "RNG DEF", "SPEED"};
  const unsigned stat_value = static_cast<unsigned>(state.battle_stat[mode]);
  textf(6, 82, PALE, "%s %u", kStatNames[mode], stat_value);
  textf(130, 82, PALE, "EV %u/100", static_cast<unsigned>(state.stat_pool[mode]));
  // Show the exact battle stat(s) affected by this training and their gains by
  // result tier: miss +0, good +1/+2 (based on average score), perfect +3.
  static const char* const kTrainingGain[6] = {
      "LIFE +0/+1/+2/+3", "MEL ATK +0/+1/+2/+3",
      "MEL DEF +0/+1/+2/+3", "RNG ATK +0/+1/+2/+3",
      "RNG DEF +0/+1/+2/+3", "SPEED +0/+1/+2/+3"};
  textf(6, 94, PALE, "%s", kTrainingGain[mode]);
  textf(130, 94, DIM, "+5 EV");
  if (mode == 0) text(6, 106, "HP +0/+2/+4/+6", PALE);
  footer("ARROWS SELECT  ENTER TRAIN  ESC BACK");
}

// The play field, from the decompiled original: a frame at (3, 21) measuring 234x88,
// and the control hint printed below it. Our version drew loose elements with no frame
// at all, which is most of why it looked wrong.
// The original's frame is not a rectangle: sub_4200ed48 draws eight 5 px ticks, two at
// each corner, i.e. a viewfinder bracket. That single detail is most of the difference
// between "looks wrong" and "looks like the device".
void frame_ticks(int x, int y, int w, int h, uint16_t colour) {
  constexpr int kTick = 5;
  ui.drawFastHLine(x, y, kTick, colour);                       // top-left
  ui.drawFastVLine(x, y, kTick, colour);
  ui.drawFastHLine(x + w - 6, y, kTick, colour);               // top-right
  ui.drawFastVLine(x + w - 1, y, kTick, colour);
  ui.drawFastVLine(x, y + h - 6, kTick, colour);               // bottom-left
  ui.drawFastHLine(x, y + h - 1, kTick, colour);
  ui.drawFastVLine(x + w - 1, y + h - 6, kTick, colour);       // bottom-right
  ui.drawFastHLine(x + w - 6, y + h - 1, kTick, colour);
}

// The field is not one frame for all modes. The renderer draws it as
//   mode 0            (3, 21) 234 x 78
//   modes 1..4        (3, 45) 234 x 54
//   mode 5            (3, 31) 234 x 78
// and only modes 0..4 get the ground line at (5, 98) length 58.
void training_frame(int mode) {
  if (mode == 0) {
    // Stamina's original field is a cyan full frame; the other modes use a band.
    // The clean reference places the ground at y=106 and the hint inside the top row.
    ui.drawRect(4, 19, 232, 92, CYAN);
    ui.drawFastHLine(6, 101, 228, PALE);
    ui.drawFastHLine(6, 105, 228, 0x2BC5);
    return;
  }
  if (mode == 2) {
    // Defense's original field is a clean framed play area; unlike the later
    // modes it has no dotted backdrop and the hint sits inside its top band.
    ui.drawRect(4, 20, 232, 88, DIM);
    return;
  }
  // Measured from the original's renderer (sub_4201cf58): the field is delimited by two rules
  // drawn across the whole width, `sub_420550f0(ctx, 0, 0x13, 0xf0)` at y=19 and the same at
  // the mode's bottom row — 110 normally, 100 for the mode that shortens the band. What we
  // drew before was a rounded viewfinder frame, which the device does not use here.
  // Field box below the hint strip, as the owner's photos show: header rule, centred hint,
  // then a bordered field. Corners read rounded because the border is drawn one pixel in.
  constexpr int kFieldTop = 32, kFieldBottom = 108;
  if (mode == 1) {
    // Match Stamina's divider above the hint while keeping the playfield sides open.
    ui.drawFastHLine(4, kFieldTop, 232, DIM);
    ui.drawFastVLine(4, kFieldTop + 1, kFieldBottom - kFieldTop - 1, DIM);
    ui.drawFastVLine(235, kFieldTop + 1, kFieldBottom - kFieldTop - 1, DIM);
    ui.drawFastHLine(4, kFieldBottom, 232, DIM);
  } else {
    ui.drawRect(4, kFieldTop, 232, kFieldBottom - kFieldTop, DIM);
  }
  // Strength has its own framed charge gauge across the floor area. The full-width
  // rules duplicated the field border there and the floor rules crossed the gauge,
  // producing the stack of parallel lines visible in the owner's photo.
  if (mode != 1) {
    ui.drawFastHLine(0, kFieldTop, 240, DIM);
    ui.drawFastHLine(0, kFieldBottom, 240, DIM);
  }
  // Shooting has one floor rule above the lower field border, as in the original.
  if (mode == 3) {
    ui.drawFastHLine(6, 98, 227, PALE);
  } else if (mode != 1 && mode != 5) {
    // Other training modes retain their recovered paired ground rules.
    ui.drawFastHLine(6, 101, 227, PALE);
    ui.drawFastHLine(6, 105, 227, DIM);
  }
}

const char* training_keys(int mode) {
  static const char* const kKeys[6] = {
      "SPACE JUMP      ESC EXIT",
      "ENTER/SPACE: HOLD  RELEASE: STRIKE",
      "SPACE BLOCK   ONCE PER ROUND",
      "SPACE/ENTER FIRE   ESC BACK",
      "A/D MOVE  CATCH ON ARRIVAL",
      "ARROWS / A-D  C CAL  I BACK",
  };
  return kKeys[mode % 6];
}

const char* training_hint(int mode) {
  // Recovered from sub_42001330: one hint per mode, in the original's order.
  static const char* const kHints[6] = {
      "OBSTACLE AHEAD - SPACE TO JUMP",
      "HOLD TO CHARGE, RELEASE TO STRIKE",
      "INCOMING SHOT - BLOCK AT THE LINE",
      "DISC MOVES RIGHT - TIME YOUR SHOT",
      "MOVE TO CATCH THE INCOMING SHOT",
      "AUTO-JUMP - MOVE BY TILT",
  };
  return kHints[mode % 6];
}

void training_result(const char* title, const char* result) {
  const auto& session = state.training_session;
  const auto dimension = static_cast<unsigned>(state.training_mode) % 6u;
  static const char* kStatNames[6] = {"LIFE", "MEL ATK", "MEL DEF", "RNG ATK", "RNG DEF", "SPEED"};

  // The device's result screen, identical for every mode, and every number on it is
  // computed from what actually happened: grade from the trials, AVG from points per
  // trial, EV from the award, the stat line from the settled gain, COMBO from the run.
  ui.fillScreen(TFT_BLACK);
  const auto trials = digiadv::training_required_trials(
      static_cast<std::uint8_t>(state.training_session.mode));
  char counter[8];
  snprintf(counter, sizeof(counter), "%u/%u", session.completed_trials, trials);
  top(state.training_mode == TrainingMode::Stamina ? "STAMINA" : title, counter, 17);
  const auto average = trials ? session.accumulated_points / trials : 0u;
  const uint8_t gain = state.last_stat_gain;
  const unsigned after = state.battle_stat[dimension];
  const unsigned before = after > gain ? after - gain : 0u;
  const bool good = session.grade >= 2;
  const uint16_t grade_colour = strcmp(result, "PERFECT") == 0 ? YELLOW
      : strcmp(result, "GOOD") == 0 ? GREEN : DIM;
  text(6, 34, result, grade_colour);
  textf(150, 34, PALE, "AVG %u", average);
  // The result page remains open while inventory/console actions can reset EV.
  // Read the live pool here; the old version accidentally printed battle_stat
  // (the `after` value) as the EV meter, making a reset look ineffective.
  const unsigned ev_after = state.stat_pool[dimension];
  textf(6, 46, PALE, "EV +%u  %u/100", state.last_ev_gain, ev_after);
  if (state.training_mode == TrainingMode::Stamina) {
    textf(6, 58, PALE, "LIFE +%u  HP +%u  %u>%u", gain, gain * 2u, before, after);
  } else {
    textf(6, 58, PALE, "%s +%u  %u>%u", kStatNames[dimension], gain, before, after);
  }
  ui.drawRect(6, 70, 228, 8, DIM);
  bar(8, 72, 224, average, good ? GREEN : YELLOW);
  textf(6, 84, state.training_settled ? GREEN : DIM, "COMBO %u  %s",
        state.training_combo, state.training_settled ? "SAVED" : "PENDING");
  footer("ENTER RETRY  ESC BACK");
}

// The charge strip (strength mode): the gauge sits inside this bordered band and the
// door stands on top of it — the two must not overlap.
constexpr int kGaugeStripTop = 94;
constexpr int kGaugeStripBottom = 104;
constexpr int kStrengthPetLeft = 5;
constexpr int kStrengthPetWidth = 32;

// Declared here, defined with the sprite code further down: the training scenes need
// the sprite API and the scene helpers before their definitions appear.
bool load_species_frame(const char* name, int frame);
void draw_sprite_scaled(int x, int y, int scale, int white_from_row);
// Which way the sprite is mirrored; the definition lives next to the blit.
enum class Facing { Right, Left };
extern Facing g_pet_facing;
extern bool g_agility_facing_right;
void training_ground();
void training_pet();
extern const int kGroundY;
void training_dots(int mode);

void training_result_intro(const char* title) {
  const auto& session = state.training_session;
  // The interstitial is the session result, not just the final trial: a single
  // missed ball must prevent PERFECT even when the last catch was successful.
  const bool perfect = session.grade >= 3;
  const bool good = session.grade == 2;
  const char* label = perfect ? "PERFECT" : good ? "GOOD" : "MISS";
  const uint16_t colour = perfect ? YELLOW : good ? GREEN : DIM;
  const auto trials = digiadv::training_required_trials(
      static_cast<std::uint8_t>(session.mode));
  char counter[8];
  snprintf(counter, sizeof(counter), "%u/%u", session.completed_trials, trials);

  ui.fillScreen(TFT_BLACK);
  top(state.training_mode == TrainingMode::Stamina ? "STAMINA" : title, counter, 17);
  text_big(perfect ? 70 : good ? 94 : 96, 38, label, colour);
  g_pet_facing = Facing::Right;
  if (load_species_frame(state.species, 0)) draw_sprite_scaled(40, 64, 1, -1);
  else original_line_sprite(40, 64, 1);
  textf(136, 88, PALE, "COMBO %u", state.training_combo);
  ui.drawFastHLine(4, 106, 232, DIM);

  // Success grades carry a short moving-spark animation; MISS is intentionally
  // still and grey, as in the owner's recording.
  if (perfect || good) {
    const int drift = static_cast<int>((state.training_feedback_ms / 70u) % 5u);
    for (int i = 0; i < 4; ++i) {
      const int x = 143 + i * 15 + ((i & 1) ? drift : 4 - drift);
      const int y = 54 + ((i + state.training_feedback_ms / 80u) % 3u);
      ui.fillRect(x, y, 2, 2, perfect ? YELLOW : GREEN);
    }
  }
  textf(5, 119, PALE, "EV+%u %s", state.last_ev_gain,
        state.training_settled ? "SAVED" : "PENDING");
}

void training_stamina() {
  training_ground();
  // The original uses the shared thin ground rules; extra dashed/platform strokes made
  // the reconstruction look like a different game.
  const int jump_off = static_cast<int>(state.play.jump_y);   // negative while airborne
  const int pet_y = 69 + jump_off;
  // Use the active digimon's SD artwork, as on the other training scenes. The generic
  // embedded outline is only a fallback for a missing SD asset, never the normal pet.
  g_pet_facing = Facing::Right;
  if (load_species_frame(state.species, 0)) draw_sprite_scaled(40, pet_y, 1, -1);
  else original_line_sprite(40, pet_y, 1);
  // Measured Stamina scene: short platform under the pet and a narrow upright obstacle.
  ui.drawFastHLine(48, 101, 47, PALE);
  ui.fillRect(state.play.object_x, 75, 10, 26, YELLOW);
}

void training_strength() {
  // The original's target is a tall panel standing on the ground, with a full-width
  // charge gauge below it and the combo on its own line (owner's video of Strength).
  training_ground();
  training_pet();
  // Match the original target: a narrow cool-cyan frame around a recessed gray
  // panel, split by one horizontal seam. Avoid the yellow center crack from the
  // earlier approximation; it is not present in the owner's reference.
  constexpr int dx = 160, dw = 26, dh = 40;
  constexpr int dy = 58;
  // On a strike the original box first cracks through its middle, then splits into two
  // outlined halves with a few bright fragments. Keep the animation timestamp-based so it
  // remains coherent across the normal redraw cadence.
  const std::uint32_t since = millis() - state.training_hit_ms;
  constexpr std::uint32_t kCrackMs = 180;
  constexpr std::uint32_t kBreakMs = digiadv::kStrengthStrikeAnimationMs;
  const bool perfect_hit = state.training_session.last_points == 100;
  const bool good_hit = state.training_session.last_points >= 50 && !perfect_hit;
  const std::uint32_t effect_ms = perfect_hit ? kBreakMs
      : good_hit ? digiadv::kStrengthGoodCrackMs : 0;
  const bool breaking = state.training_hit_ms != 0 && effect_ms != 0 && since < effect_ms;
  if (breaking) {
    const int half_w = dw / 2;
    if (since < kCrackMs || good_hit) {
      // GOOD leaves a growing crack only; PERFECT continues into the split animation.
      ui.fillRect(dx, dy, dw, dh, 0x39E7);
      ui.drawRect(dx, dy, dw, dh, CYAN);
      ui.drawRect(dx + 3, dy + 3, dw - 6, dh - 6, 0xAD55);
      ui.drawFastHLine(dx + 4, dy + dh / 2, dw - 8, DIM);
      const int crack_age = static_cast<int>(since < kCrackMs ? since : kCrackMs);
      const int segments = 2 + crack_age / 20;
      for (int i = 0; i < segments; ++i) {
        const int crack_x = dx + half_w + ((i & 1) ? 1 : -2);
        const int crack_y = dy + 4 + i * 3;
        ui.fillRect(crack_x, crack_y, 2, 3, (i % 3) == 0 ? YELLOW : PALE);
      }
      return;
    }

    const std::uint32_t split_ms = since - kCrackMs;
    int separation = 1 + static_cast<int>(split_ms / 70u);
    if (separation > 9) separation = 9;
    const int left_x = dx - separation;
    const int right_x = dx + half_w + separation;
    const auto draw_half = [&](int x) {
      ui.fillRect(x, dy, half_w, dh, 0x39E7);
      ui.drawRect(x, dy, half_w, dh, CYAN);
      ui.drawRect(x + 2, dy + 3, half_w - 4, dh - 6, 0xAD55);
      ui.drawFastHLine(x + 3, dy + dh / 2, half_w - 6, DIM);
    };
    draw_half(left_x);
    draw_half(right_x);
    const int drift = static_cast<int>(split_ms / 45u);
    for (int i = 0; i < 4; ++i) {
      const int side = (i & 1) ? 1 : -1;
      const int sx = dx + half_w + side * (2 + drift + (i / 2) * 2);
      const int sy = dy + 11 + (i / 2) * 10 + ((i & 1) ? drift / 2 : -drift / 2);
      ui.fillRect(sx, sy, 2, 2, i == 0 ? YELLOW : (i == 1 ? PALE : CYAN));
    }
    return;
  }
  ui.fillRect(dx, dy, dw, dh, 0x39E7);
  ui.drawRect(dx, dy, dw, dh, CYAN);
  ui.drawRect(dx + 3, dy + 3, dw - 6, dh - 6, 0xAD55);
  ui.drawFastHLine(dx + 4, dy + dh / 2, dw - 8, DIM);
  ui.fillRect(dx - 2, kGaugeStripTop + 1, dw + 4, 2, 0x2945);
  // The gauge is a track with coloured zones: release while the marker is inside the middle
  // band for a PERFECT, as the close-up of the original shows.
  // The gauge is NOT full width: measured from the capture it starts around x=68 and ends
  // at 228. White centre is a full-power hit; the yellow shoulders around it land weaker,
  // which is what the owner described.
  // Keep the sides and lower edge of the strike strip, but omit its top rule:
  // that rule ran immediately beneath the moving marker and looked like a second line.
  ui.drawFastVLine(4, kGaugeStripTop + 1, kGaugeStripBottom - kGaugeStripTop - 1, DIM);
  ui.drawFastVLine(235, kGaugeStripTop + 1, kGaugeStripBottom - kGaugeStripTop - 1, DIM);
  ui.drawFastHLine(4, kGaugeStripBottom, 232, DIM);
  constexpr int gx = 68, gy = 99, gw = 160;
  // Zones right-to-left, as the device shows them: a dark band at the ends, then yellow,
  // and GREEN in the centre where the hit lands at full power.
  ui.fillRect(gx, gy, gw, 4, 0x18E3);                      // dark shoulders
  ui.fillRect(gx + gw * 30 / 100, gy, gw * 15 / 100, 4, YELLOW);
  ui.fillRect(gx + gw * 55 / 100, gy, gw * 15 / 100, 4, YELLOW);
  ui.fillRect(gx + gw * 45 / 100, gy, gw * 10 / 100, 4, GREEN);    // full-power window
  const unsigned hold = state.training_hold > 100 ? 100 : state.training_hold;
  const int mx = gx + gw * hold / 100;
  ui.fillTriangle(mx - 3, gy - 5, mx + 3, gy - 5, mx, gy - 1, TFT_WHITE);  // marker
  // The 32 px pet reaches three pixels below the strike strip. Clear that dangling
  // remnant without disturbing the field's bottom border.
  ui.fillRect(kStrengthPetLeft, kGaugeStripBottom + 1, kStrengthPetWidth, 3, TFT_BLACK);
}

void training_defense() {
  // The owner's video shows a VERTICAL block line just right of the pet, the shot sliding
  // in leftwards along a mid row, and a launcher plate at the right edge of the field.
  // vline(78,57,36) block line, launcher fillRect(197,68,7,28) with detail (204,71,13,8),
  // shot tail vline(x,54,47) and the mid rule hline(72,81,156).
  // Defense, measured from the owner's capture: the shield is a RING with a vertical bar
  // through it (not a line), the launcher is a small box inside a bracket, and the pet
  // stands on a short platform at the left.
  ui.drawFastVLine(78, 57, 36, PALE);
  ui.drawRect(202, 62, 16, 24, DIM);                 // tall launcher box
  ui.fillRect(197, 70, 13, 8, PALE);                 // muzzle opening points into the field
  ui.drawFastHLine(5, 98, 58, PALE);                 // short platform under the pet
  // Blocking raises the original circular shield around the vertical timing line.
  if (state.play.block_used) ui.drawCircle(78, 74, 14, PALE);
  // The projectile launches from the muzzle and travels left toward the timing line.
  ui.fillCircle(state.play.object_x, 74, 3, YELLOW);
  if (state.play.object_x < 202) {
    ui.drawFastHLine(state.play.object_x + 3, 73, 7, PALE);  // tail trails back to launcher
  }
  training_pet();
}

void training_shooting() {
  // Shooting, from the owner's capture:
  //   [O] [O] [O]  -  [O] [O]     targets stay raised until a hit, then fall
  //   HITS 1/6   AMMO 9/10
  // clean field, six gold/cyan discs, hit/ammo counters, current pet and floor,
  // remaining time and controls under the field.
  const unsigned seconds = (digiadv::kShootingDurationMs - state.play.elapsed_ms + 999) / 1000;
  for (std::uint8_t i = 0; i < digiadv::kShootingTargets; ++i) {
    // Reconstructed trajectory: anchor=(41 + elapsed/20 + 44*i) % 264. The target
    // art is centered 9 px behind that anchor; hit-testing uses the same anchor.
    const int x = digiadv::training_shooting_target_center_x(state.play.elapsed_ms, i);
    const std::uint8_t bit = static_cast<std::uint8_t>(1u << i);
    if (state.play.falling_target_mask & bit) {
      const auto since = state.play.elapsed_ms - state.play.target_fall_started_ms[i];
      if (since >= digiadv::kShootingTargetFallDurationMs) continue;
      const int fall_x = state.play.target_fall_x[i];
      if (fall_x < -8 || fall_x > 248) continue;
      const int y = 48 + static_cast<int>(since * 42u / digiadv::kShootingTargetFallDurationMs);
      ui.drawCircle(fall_x, y, 8, YELLOW);
      ui.drawCircle(fall_x, y, 5, YELLOW);
      ui.fillCircle(fall_x, y, 2, 0x07FF);
      continue;
    }
    if (!(state.play.target_mask & bit)) continue;
    if (x < -8 || x > 248) continue;
    // Original target discs use a gold double ring and a cool-colour centre.
    ui.drawCircle(x, 48, 8, YELLOW);
    ui.drawCircle(x, 48, 5, YELLOW);
    ui.fillCircle(x, 48, 2, 0x07FF);
  }
  // Fixed firing origin. The upward-pointing marker makes the stationary shot lane
  // visible while the targets move across it.
  ui.fillTriangle(digiadv::kShootingShotX - 5, 63,
                  digiadv::kShootingShotX + 5, 63,
                  digiadv::kShootingShotX, 56, YELLOW);
  textf(6, 66, PALE, "HITS %u/%u  AMMO %u/%u", state.play.hits, digiadv::kShootingTargets,
        state.play.ammo, digiadv::kShootingAmmo);
  if (load_species_frame(state.species, 0)) {
    draw_sprite_scaled(112, 78, 1, -1);
  } else {
    original_line_sprite(112, 78);
  }
  textf(6, 112, YELLOW, "REMAINING %us", seconds);
}

void training_ready_screen(int mode) {
  static const char* const titles[] = {"STAMINA TRAINING", "STRENGTH TRAINING",
      "DEFENSE TRAINING", "SHOOTING TRAINING", "RESIST TRAINING", "AGILITY TRAINING"};
  ui.fillScreen(TFT_BLACK);
  // Keep the full heading inside the 240 px display. The generic top() uses a
  // fixed x=190 for its right label, which makes this one wrap at the edge.
  top(titles[mode % 6], "", 17);
  text_right(236, 3, "HOW TO PLAY", PALE);
  training_frame(mode);
  ui.setTextSize(1);
  text_center(120, 48, training_hint(mode), PALE);
  text_center(120, 68, training_keys(mode), YELLOW);
  text_center(120, 94, "ENTER/SPACE: START", GREEN);
  text(5, 121, "ESC: BACK", PALE);
}

void training_resist() {
  // The original draws a ring the player moves to intercept a single dot; there are no
  // lane rules on screen (owner's video of 抗性训练 resist training).
  // The catcher is a ring at x=86 drawn as circle(86,y,9) plus circle(86,y,6).
  const int lane_y[3] = {48, 68, 88};
  const int cy = lane_y[state.play.catcher_lane] + 6;
  // Show only the three paths used by the catcher/projectile lanes. The old
  // dotted grid added several unused rows and made the field look like extra lanes.
  for (int lane = 0; lane < 3; ++lane) {
    const int path_y = lane_y[lane] + 6;
    for (int x = 12; x <= 228; x += 7) ui.drawPixel(x, path_y, 0x0861);
  }
  if (load_species_frame(state.species, 0)) {
    draw_sprite_scaled(6, 64, 1, -1);
  } else {
    original_line_sprite(6, 64, 1);
  }
  ui.drawFastHLine(6, 96, 56, PALE);                 // the short platform under the pet
  // Original catcher: two thin cyan outlines (radii 9 and 6), not a filled donut.
  ui.drawCircle(86, cy, 9, CYAN);
  ui.drawCircle(86, cy, 6, CYAN);
  const int px = state.play.projectile_x;
  const int py = lane_y[state.play.projectile_lane] + 6;
  ui.fillCircle(px, py, 2, YELLOW);                  // the incoming shot is a small dot
}

void training_agility() {
  // The original Agility exercise steers by tilting the Cardputer. Keep A/D as
  // a keyboard fallback for boards without an IMU and for precise testing.
  if (M5.Imu.isEnabled()) {
    float ax = 0.0f, ay = 0.0f, az = 0.0f;
    if (M5.Imu.getAccel(&ax, &ay, &az)) {
      if (!g_agility_tilt_calibrated) {
        g_agility_tilt_zero = ax;
        g_agility_tilt_calibrated = true;
      } else if (g_agility_keyboard_direction == 0) {
        const float tilt = ax - g_agility_tilt_zero;
        const int direction = tilt > 0.18f ? 1 : (tilt < -0.18f ? -1 : 0);
        digiadv::training_move(state, direction);
      }
    }
  }
  // Render the six recovered world-space platforms through the following camera.
  for (const auto& p : state.play.agility_platforms) {
    const int y = 106 - static_cast<int>(p.y - state.play.camera_y);
    const int x = static_cast<int>(p.x - p.width * 0.5f);
    if (y >= 20 && y <= 110) ui.drawFastHLine(x, y, static_cast<int>(p.width), PALE);
  }
  if (load_species_frame(state.species, 0)) {
    // In Agility the pet turns whichever way the player steers: compare the position with
    // the previous frame instead of watching keys, so tilt input turns it too.
    static int last_x = -1;
    const int now_x = state.play.agility_x;
    if (last_x >= 0 && now_x != last_x) g_agility_facing_right = now_x > last_x;
    last_x = now_x;
    g_pet_facing = g_agility_facing_right ? Facing::Right : Facing::Left;
    const int pet_y = 106 - static_cast<int>(state.play.player_y - state.play.camera_y) - 32;
    draw_sprite_scaled(state.play.agility_x - 16, pet_y, 1, -1);
    g_pet_facing = Facing::Right;   // leave the shared state pointing right
  } else {
    const int pet_y = 106 - static_cast<int>(state.play.player_y - state.play.camera_y) - 32;
    ui.fillRect(state.play.agility_x - 16, pet_y, 32, 32, GREEN);
  }
}

void training_game() {
  const char* titles[] = {"STAMINA TRAINING", "STRENGTH TRAINING", "DEFENSE TRAINING",
                          "SHOOTING TRAINING", "RESIST TRAINING", "AGILITY TRAINING"};
  const int mode = static_cast<int>(state.training_mode) % 6;
  const char* title = titles[mode];
  if (state.training_blocked) {
    top(title, "");
    const bool low_energy = state.energy == 0;  // nothing left at all
    text(60, 48, low_energy ? "LOW ENERGY" : "NOT READY", YELLOW);
    text(48, 64, low_energy ? "Out of stamina" : "Training unavailable", PALE);
    footer("ESC BACK");
    return;
  }
  if (state.training_finished) {
    const auto& session = state.training_session;
    const char* result = session.grade >= 3 ? "PERFECT"
        : session.grade == 2 ? "GOOD" : "MISS";
    if (state.training_feedback_ms != 0) training_result_intro(title);
    else training_result(title, result);
    return;
  }
  if (state.training_ready) {
    training_ready_screen(mode);
    return;
  }
  char counter[8];
  snprintf(counter, sizeof(counter), "%u/%u", state.training_round + 1,
           digiadv::training_required_trials(mode));
  if (mode == 0) {
    // Keep the compact original layout while using English-only UI text.
    ui.fillScreen(TFT_BLACK);
    ui.drawFastHLine(4, 17, 232, 0x2BC5);
    text(5, 3, "STAMINA", CYAN);
    text(202, 3, counter, CYAN);
  } else if (mode == 5) {
    ui.fillScreen(TFT_BLACK);
    top(title, "", 17);
    const auto score = digiadv::training_agility_points(
        state.play.max_height_cm, state.play.max_chain);
    textf(173, 3, CYAN, "H%03u S%03u",
          static_cast<unsigned>(state.play.max_height_cm),
          static_cast<unsigned>(score));
  } else {
    ui.fillScreen(TFT_BLACK);
    top(title, counter, 17);
  }
  training_frame(mode);
  switch (state.training_mode) {
    case TrainingMode::Stamina: training_stamina(); break;
    case TrainingMode::Strength: training_strength(); break;
    case TrainingMode::Defense: training_defense(); break;
    case TrainingMode::Shooting: training_shooting(); break;
    case TrainingMode::Resist: training_resist(); break;
    case TrainingMode::Agility: training_agility(); break;
  }
  // The original puts the hint on the field's first row, the combo on its own line under
  // the frame, and the keys in the footer bar.
  if (!state.training_blocked && mode != 0 && mode != 1 && mode != 2 && mode != 3) {
    training_dots(mode);
  }
  // Explicitly restore the normal font size: several screens use enlarged text, and
  // inheriting that size made the Stamina hint expand into the playfield.
  ui.setTextSize(1);
  if (mode == 0 || mode == 1 || mode == 2) {
    const auto feedback_age = state.training_feedback_ms;
    if (feedback_age != 0) {
      const auto points = state.training_session.last_points;
      const bool perfect = points == 100;
      const bool good = points >= 50 && points < 100;
      if (perfect || good) {
        // Original success labels stay visible while small sparks move around them.
        if (mode == 0) {
          text(96, 25, perfect ? "PERFECT." : "GOOD", perfect ? YELLOW : GREEN);
          textf(163, 37, GREEN, "%u COMBO!", state.training_combo);
        } else {
          text_center(120, 25, perfect ? "PERFECT." : "GOOD",
                      perfect ? YELLOW : GREEN);
        }
        if (feedback_age <= 520) {
          const int drift = static_cast<int>((feedback_age / 70u) % 5u);
          for (int i = 0; i < 3; ++i) {
            const int sx = mode == 0
                ? 169 + i * 13 + ((i & 1) ? drift : 4 - drift)
                : 164 + i * 13 + ((i & 1) ? drift : 4 - drift);
            const int sy = 28 + ((i + feedback_age / 80u) % 3u);
            ui.fillRect(sx, sy, 2, 2, perfect ? YELLOW : GREEN);
          }
        }
      } else {
        // Miss is shown in the original neutral grey and has no sparkle animation.
        if (mode == 0) text(116, 29, "MISS", DIM);
        else text_center(120, 25, "MISS", DIM);
      }
    } else if (mode == 2 && !state.play.resolved && state.play.event_ms > state.play.elapsed_ms &&
               state.play.event_ms - state.play.elapsed_ms <= 650u) {
      text_center(178, 42, "ATTACK WARNING", YELLOW);
      text_center(120, 24, training_hint(mode), PALE);
    } else if (mode == 0 && !state.play.resolved &&
               state.play.object_x <= 130 && state.play.object_x > 72) {
      // Cue before the impact window, not after Space has already started the jump.
      text(148, 44, "JUMP!", GREEN);
    } else if (mode == 0) {
      text(120, 25, "WAIT...", PALE);
    } else if (mode != 3) {
      text_center(120, 24, training_hint(mode), PALE);
    }
  } else if (mode != 3) {
    text_center(120, mode == 2 ? 24 : 36, training_hint(mode), PALE);
  }
  if (mode == 5) {
    textf(5, 113, state.play.chain ? YELLOW : PALE, "COMBO %u",
          static_cast<unsigned>(state.play.chain));
    text(5, 125, training_keys(mode), PALE);
  } else if (mode != 5 && mode != 3) textf(5, mode == 2 ? 110 : 113, state.training_combo ? YELLOW : PALE, "COMBO %u",
                      state.training_combo);
  if (mode == 0) {
    text(5, 121, "SPACE: JUMP  ESC: EXIT", PALE);
  } else {
    text(5, mode == 2 ? 122 : 125, training_keys(mode), PALE);
  }
}

void battle_menu() {
  top_with_slot("BATTLE NET / HOLD", "", active_slot);
  wifi_badge(200, 1);
  // Two entries: the record moved onto the STATUS page, so a third row that only
  // led to another screen would be a detour.
  const char* n[] = {"Start local battle", "Online battle"};
  // An egg fights nothing: the same rule the home strip already applies to feeding and
  // training covers battles too, including the ones against another person.
  const bool blocked = state.stage <= 2 || state.hp == 0 || state.injured ||
      state.energy == 0;
  for (int i = 0; i < 2; ++i) {
    const int y = 34 + i * 22;
    const bool off = blocked;
    frame(8, y - 2, 224, 15, i == static_cast<int>(state.cursor) ? GREEN : DIM);
    const uint16_t colour = off ? DIM : (i == static_cast<int>(state.cursor) ? YELLOW : PALE);
    const char* reason = state.injured ? "  (injured)"
                         : state.stage == 0 ? "  (egg)"
                         : state.stage <= 2 ? "  (baby)"
                         : state.hp == 0 ? "  (HP 0)" : "  (low energy)";
    textf(14, y, colour, "%d %s%s", i + 1, n[i], off ? reason : "");
  }
  footer(state.injured ? "TREAT INJURY BEFORE BATTLE"
         : state.hp == 0 ? "HP 0 - USE HP POTION"
         : "Enter select  Esc back");
}
// The command selected on the battle screen; the original offers three and confirms
// with Enter (「1近攻 2防御 3技能 Enter确认」).
static digiadv::BattleCommand g_battle_command = digiadv::BattleCommand::Melee;

struct BattleVisualClock {
  std::uint16_t shown_exchange = 0;
  std::uint32_t exchange_started_ms = 0;
  std::uint16_t player_hp_before = 0;
  std::uint16_t enemy_hp_before = 0;
  std::uint16_t player_damage_before = 0;
  std::uint16_t enemy_damage_before = 0;
  std::uint16_t enemy_damage_total = 0;
  bool animating = false;
};
BattleVisualClock g_battle_visual;
// Battle pacing. One side's action is: approach the target, hold the impact pose,
// walk back. Measured feel from the owner: the whole exchange read as rushed at
// 150 ms moves and a one-second pause, so each move is 300 ms and the reading pause
// is 500 ms.
constexpr std::uint32_t kBattleApproachMs = 300u;   // home -> target
constexpr std::uint32_t kBattleHoldMs = 250u;       // impact pose
constexpr std::uint32_t kBattleActionMs = kBattleApproachMs + kBattleHoldMs;
constexpr std::uint32_t kBattleReturnMs = 300u;     // target -> home
constexpr std::uint32_t kBattleImpactMs = kBattleApproachMs;      // melee lands on arrival
constexpr std::uint32_t kBattleSkillImpactMs = 450u;              // projectile flight
constexpr std::uint32_t kBattleActionPauseMs = 500u;
constexpr std::uint32_t kBattleTurnMs = kBattleActionMs + kBattleActionPauseMs;
constexpr std::uint32_t kBattleExchangeMs = 2u * kBattleTurnMs;

struct BattleRollback {
  bool valid = false;
  std::uint32_t hp = 0, rng_state = 0;
  std::uint16_t dp = 0, battles = 0, skill_charges = 0;
  std::uint16_t battle_player_hp = 0, battle_enemy_hp = 0, battle_enemy_power = 0;
  std::uint16_t battle_damage = 0, battle_exchanges = 0;
  std::uint8_t combo = 0, battle_enemy_attr = 3, player_x = 0, enemy_x = 0;
  bool battle_started_below_half_hp = false, battle_is_link = false;
  bool battle_last_result_won = false, battle_last_player_missed = false;
  bool battle_last_enemy_missed = false, battle_last_enemy_action_skipped = false;
  digiadv::BattleCommand battle_last_player_command = digiadv::BattleCommand::Melee;
  digiadv::BattleCommand battle_last_enemy_command = digiadv::BattleCommand::Melee;
  const char* battle_forced_enemy = nullptr;
  const char* battle_enemy_name = nullptr;
  const char* battle_player_name = nullptr;
} g_battle_rollback;

void capture_battle_rollback(const digiadv::LocalState& s) {
  g_battle_rollback = BattleRollback{};
  auto& b = g_battle_rollback;
  b.valid = true;
  b.hp = s.hp; b.rng_state = s.rng_state;
  b.dp = s.dp; b.battles = s.battles; b.skill_charges = s.skill_charges;
  b.battle_player_hp = s.battle_player_hp; b.battle_enemy_hp = s.battle_enemy_hp;
  b.battle_enemy_power = s.battle_enemy_power; b.battle_damage = s.battle_damage;
  b.battle_exchanges = s.battle_exchanges; b.combo = s.combo;
  b.battle_enemy_attr = s.battle_enemy_attr; b.player_x = s.player_x; b.enemy_x = s.enemy_x;
  b.battle_started_below_half_hp = s.battle_started_below_half_hp;
  b.battle_is_link = s.battle_is_link; b.battle_last_result_won = s.battle_last_result_won;
  b.battle_last_player_missed = s.battle_last_player_missed;
  b.battle_last_enemy_missed = s.battle_last_enemy_missed;
  b.battle_last_enemy_action_skipped = s.battle_last_enemy_action_skipped;
  b.battle_last_player_command = s.battle_last_player_command;
  b.battle_last_enemy_command = s.battle_last_enemy_command;
  b.battle_forced_enemy = s.battle_forced_enemy;
  b.battle_enemy_name = s.battle_enemy_name; b.battle_player_name = s.battle_player_name;
}

void cancel_local_battle() {
  if (g_battle_rollback.valid) {
    const auto& b = g_battle_rollback;
    state.hp = b.hp; state.rng_state = b.rng_state;
    state.dp = b.dp; state.battles = b.battles; state.skill_charges = b.skill_charges;
    state.battle_player_hp = b.battle_player_hp; state.battle_enemy_hp = b.battle_enemy_hp;
    state.battle_enemy_power = b.battle_enemy_power; state.battle_damage = b.battle_damage;
    state.battle_exchanges = b.battle_exchanges; state.combo = b.combo;
    state.battle_enemy_attr = b.battle_enemy_attr; state.player_x = b.player_x; state.enemy_x = b.enemy_x;
    state.battle_started_below_half_hp = b.battle_started_below_half_hp;
    state.battle_is_link = b.battle_is_link; state.battle_last_result_won = b.battle_last_result_won;
    state.battle_last_player_missed = b.battle_last_player_missed;
    state.battle_last_enemy_missed = b.battle_last_enemy_missed;
    state.battle_last_enemy_action_skipped = b.battle_last_enemy_action_skipped;
    state.battle_last_player_command = b.battle_last_player_command;
    state.battle_last_enemy_command = b.battle_last_enemy_command;
    state.battle_forced_enemy = b.battle_forced_enemy;
    state.battle_enemy_name = b.battle_enemy_name; state.battle_player_name = b.battle_player_name;
  }
  state.battle_active = false;
  state.battle_intro = false;
  state.battle_result_pending = false;
  state.screen = LocalScreen::BattleMenu;
  state.cursor = 0;
  g_battle_visual = BattleVisualClock{};
  g_battle_rollback.valid = false;
  save_pets();  // overwrite any autosave made during the now-cancelled match
}

const char* battle_attribute_label(std::uint8_t attribute) {
  switch (attribute) {
    case 0: return "VACCINE";
    case 1: return "VIRUS";
    case 2: return "DATA";
    default: return "FREE";
  }
}

std::uint16_t battle_attribute_colour(std::uint8_t attribute) {
  switch (attribute) {
    case 0: return YELLOW;
    case 1: return 0xA11F;  // Virus: bright violet
    case 2: return CYAN;
    default: return PALE;
  }
}

void draw_battle_impact(int cx, int cy) {
  // Three separate, ragged claw cuts: crimson edges, dark torn centres, and
  // a few small flecks. Keep the parallel gashes readable over 32x32 sprites.
  constexpr std::uint16_t kScar = 0xF800;  // red
  constexpr std::uint16_t kTorn = 0xA000;  // deep red
  constexpr std::uint16_t kFresh = 0xF9C7; // light red highlight
  constexpr int offsets[3] = {-9, -1, 7};
  for (const int dx : offsets) {
    for (int segment = 0; segment < 4; ++segment) {
      const int x = cx + dx + segment * 2;
      const int y = cy - 10 + segment * 5;
      const int height = (segment == 1 || segment == 3) ? 4 : 5;
      ui.fillRect(x, y, 4, height, kScar);
      ui.fillRect(x + 1, y + 1, 2, height - 2, kTorn);
      if (segment == 0 || segment == 2) ui.drawPixel(x, y + 2, kFresh);
    }
  }
  // Tiny torn flecks break the outlines without turning the wounds into sparks.
  ui.fillRect(cx - 14, cy - 8, 2, 3, kScar);
  ui.fillRect(cx + 12, cy + 6, 3, 2, kScar);
}

void draw_battle_skill_splash(int cx, int cy, std::uint16_t colour) {
  // Outline only the impact splash so it stays distinct from the same-colored orb.
  // Layer the outlines beneath the filled lobes; this remains a burst, not a ring.
  constexpr std::uint16_t kOutline = 0xFFFF;
  constexpr int x_offsets[] = {0, -6, 5, -4, 6};
  constexpr int y_offsets[] = {0, -3, -4, 5, 4};
  constexpr int radii[] = {5, 3, 3, 3, 3};
  for (int i = 0; i < 5; ++i) {
    ui.fillCircle(cx + x_offsets[i], cy + y_offsets[i], radii[i] + 1, kOutline);
  }
  for (int i = 0; i < 5; ++i) {
    ui.fillCircle(cx + x_offsets[i], cy + y_offsets[i], radii[i], colour);
  }
}

void draw_battle_skill_cast(int cx, int cy, std::uint16_t colour,
                            std::uint32_t frame) {
  // Short, orbiting energy sparks make the CPU's stationary cast visibly animate.
  const int phase = static_cast<int>(frame % 4u);
  ui.fillCircle(cx - 12 + phase * 2, cy - 8, 2, colour);
  ui.fillCircle(cx + 12 - phase * 2, cy - 4, 3, colour);
  ui.fillCircle(cx - 9, cy + 8 - phase * 2, 2, colour);
  ui.fillCircle(cx + 8, cy + 9 - ((phase + 2) % 4) * 2, 2, colour);
}

void draw_battle_shield(int cx, int cy) {
  const std::uint16_t shield = 0x4DFF;
  // Stepped silhouette reads as a shield without obscuring the sprite.
  ui.fillRect(cx - 7, cy - 10, 14, 3, shield);
  ui.fillRect(cx - 10, cy - 7, 20, 8, shield);
  ui.fillRect(cx - 8, cy + 1, 16, 4, shield);
  ui.fillRect(cx - 5, cy + 5, 10, 4, shield);
  ui.fillRect(cx - 2, cy + 9, 4, 3, shield);
  ui.fillRect(cx - 4, cy - 6, 8, 12, 0x021F);
  ui.fillRect(cx - 2, cy - 4, 4, 8, shield);
}

void draw_battle_fireball(int x, int y, std::uint16_t colour, bool moving_left = false) {
  // Small bright core with a short tail: readable without dominating the sprites.
  ui.fillCircle(x, y, 7, colour);
  ui.fillCircle(x, y, 3, PALE);
  const int tail_direction = moving_left ? 1 : -1;
  ui.fillRect(x + tail_direction * 8, y - 2, 5, 4, colour);
  ui.fillRect(x + tail_direction * 12, y - 1, 3, 2, PALE);
  ui.fillRect(x - 1, y - 1, 2, 2, TFT_WHITE);
}

void battle_intro_screen() {
  top_with_slot("LOCAL BATTLE", "VS", active_slot);
  frame(6, 22, 228, 76);
  const auto* player = digiadv::battle_form_by_name(state.battle_player_name);
  const auto* enemy = digiadv::battle_form_by_name(state.battle_enemy_name);
  const int f = sprite_frame();
  const char* player_name = state.species ? state.species : state.battle_player_name;
  if (!draw_sd_sprite(player_name, 34, 43, f, true))
    original_line_sprite_at_stage(line_stage_for_species(player_name), 34, 43, 1, true);
  if (!draw_sd_sprite(state.battle_enemy_name, 174, 43, f, false))
    original_line_sprite_at_stage(line_stage_for_species(state.battle_enemy_name), 174, 43);
  text_center(120, 53, "VS", YELLOW);
  // Each name owns half the frame and scrolls inside it, so a long species name
  // never collides with "VS" or drops onto the attribute row.
  text_marquee(10, 81, 100, player_name ? player_name : "YOUR DIGIMON", PALE);
  text_marquee(130, 81, 100, state.battle_enemy_name ? state.battle_enemy_name : "OPPONENT",
               YELLOW);
  if (player) text_center(60, 91, battle_attribute_label(player->attribute),
                          battle_attribute_colour(player->attribute));
  if (enemy) text_center(180, 91, battle_attribute_label(enemy->attribute),
                         battle_attribute_colour(enemy->attribute));
  footer("ENTER: FIGHT");
}

void battle_result_screen() {
  top_with_slot("BATTLE RESULT", state.battle_last_result_won ? "WIN" : "LOSE",
                active_slot);
  frame(6, 22, 228, 76);
  const int f = sprite_frame();
  const char* player_name = state.species ? state.species : state.battle_player_name;
  if (!draw_sd_sprite(player_name, 44, 42, f, true))
    original_line_sprite_at_stage(line_stage_for_species(player_name), 44, 42, 1, true);
  if (!draw_sd_sprite(state.battle_enemy_name, 164, 42, f, false))
    original_line_sprite_at_stage(line_stage_for_species(state.battle_enemy_name), 164, 42);
  const char* outcome = state.battle_last_result_won ? "WIN!" : "LOSE";
  text_center(120, 80, outcome, state.battle_last_result_won ? GREEN : RED);
  text_center(120, 92, state.battle_last_result_won ? "OPPONENT DEFEATED" : "TRY AGAIN", PALE);
  if (state.battle_last_result_won) {
    char dp_reward[16];
    snprintf(dp_reward, sizeof(dp_reward), "DP +%u",
             static_cast<unsigned>(state.battle_dp_gain));
    text_center(120, 105, dp_reward, CYAN);
  }
  footer("Enter: continue");
}

void battle_game() {
  if (state.battle_intro) {
    g_battle_visual.enemy_damage_total = 0;
    g_battle_visual.shown_exchange = state.battle_exchanges;
    g_battle_visual.animating = false;
    battle_intro_screen();
    return;
  }
  const std::uint32_t now_ms = millis();
  if (state.battle_exchanges != g_battle_visual.shown_exchange) {
    g_battle_visual.shown_exchange = state.battle_exchanges;
    g_battle_visual.exchange_started_ms = now_ms;
    g_battle_visual.player_hp_before = static_cast<std::uint16_t>(
        state.battle_player_hp + state.battle_last_enemy_damage);
    g_battle_visual.enemy_hp_before = static_cast<std::uint16_t>(
        state.battle_enemy_hp + state.battle_last_player_damage);
    g_battle_visual.player_damage_before = state.battle_damage >= state.battle_last_player_damage
        ? static_cast<std::uint16_t>(state.battle_damage - state.battle_last_player_damage) : 0;
    g_battle_visual.enemy_damage_before = g_battle_visual.enemy_damage_total;
    g_battle_visual.animating = true;
  }
  // A guard already absorbs the blow, so a defending fighter does not also earn
  // the one-second impact pose: the exchange moves on as soon as the hit lands.
  // A guarded or missed attack has nothing left to read once the attacker has
  // walked back, so the command prompt returns at the end of the return instead of
  // after another second of watching an empty field.
  const bool player_attack_blocked =
      state.battle_last_enemy_command == digiadv::BattleCommand::Defend ||
      state.battle_last_player_missed;
  const bool enemy_attack_blocked =
      state.battle_last_player_command == digiadv::BattleCommand::Defend ||
      state.battle_last_enemy_missed;
  const std::uint32_t player_turn_ms = kBattleActionMs + kBattleReturnMs +
      (player_attack_blocked ? 0u : kBattleActionPauseMs);
  const std::uint32_t enemy_turn_ms = kBattleActionMs + kBattleReturnMs +
      (enemy_attack_blocked ? 0u : kBattleActionPauseMs);
  const std::uint32_t exchange_total_ms = player_turn_ms + enemy_turn_ms;
  std::uint32_t exchange_ms = 0;
  if (g_battle_visual.animating) {
    exchange_ms = now_ms - g_battle_visual.exchange_started_ms;
    if (exchange_ms >= exchange_total_ms) g_battle_visual.animating = false;
  }
  if (state.battle_result_pending && !g_battle_visual.animating) {
    battle_result_screen();
    return;
  }

  top_with_slot("BATTLE", "", active_slot);
  frame(6, 22, 228, 76);

  const auto* player_form = digiadv::battle_form_by_name(state.battle_player_name);
  const auto* enemy_form = digiadv::battle_form_by_name(state.battle_enemy_name);
  unsigned shown_player_hp = state.battle_player_hp;
  unsigned shown_enemy_hp = state.battle_enemy_hp;
  unsigned shown_player_damage = state.battle_damage;
  unsigned shown_enemy_damage = g_battle_visual.enemy_damage_total;
  if (g_battle_visual.animating) {
    const std::uint32_t elapsed = now_ms - g_battle_visual.exchange_started_ms;
    shown_player_hp = g_battle_visual.player_hp_before;
    shown_enemy_hp = g_battle_visual.enemy_hp_before;
    // Both visual bars begin at the previous exchange's values. Apply each side's
    // damage only when that fighter's hit frame appears, exactly once per exchange.
    const auto player_command = state.battle_last_player_command;
    const auto enemy_command = state.battle_last_enemy_command;
    const std::uint32_t player_impact_ms =
        player_command == digiadv::BattleCommand::Skill ? kBattleSkillImpactMs : kBattleImpactMs;
    const std::uint32_t enemy_impact_ms =
        enemy_command == digiadv::BattleCommand::Skill ? kBattleSkillImpactMs : kBattleImpactMs;
    if (elapsed >= player_impact_ms) {
      shown_enemy_hp = shown_enemy_hp > state.battle_last_player_damage
          ? shown_enemy_hp - state.battle_last_player_damage : 0;
      shown_player_damage = g_battle_visual.player_damage_before + state.battle_last_player_damage;
    }
    if (elapsed >= player_turn_ms + enemy_impact_ms) {
      shown_player_hp = shown_player_hp > state.battle_last_enemy_damage
          ? shown_player_hp - state.battle_last_enemy_damage : 0;
      shown_enemy_damage = g_battle_visual.enemy_damage_before + state.battle_last_enemy_damage;
      g_battle_visual.enemy_damage_total = static_cast<std::uint16_t>(shown_enemy_damage);
    }
  }
  const unsigned player_hp_pct = player_form
      ? digiadv::battle_hp_to_percent(static_cast<std::uint16_t>(shown_player_hp),
          digiadv::battle_max_hp(*player_form, state.battle_stat[0])) : 0;
  const unsigned enemy_hp_pct = enemy_form
      ? digiadv::battle_hp_to_percent(static_cast<std::uint16_t>(shown_enemy_hp),
                                      digiadv::battle_opponent_max_hp(*enemy_form, *player_form,
                                                                     state.battle_stat[0],
                                                                     state.ev_reset_item_used)) : 0;
  const auto hp_colour = [](unsigned pct) {
    return pct > 50 ? GREEN : (pct > 20 ? YELLOW : RED);
  };
  // Species names instead of HP percentages: the bars already carry the ratio, and the
  // numbers are still on the lower line. Same halves and the same marquee as the link
  // fight, so a long name cannot run into its neighbour.
  // The battle frame's top border runs at y=22; at y=19 the names straddled it and the
  // green line showed through between them. The whole header moved below it.
  const char* player_label = state.species ? state.species : state.battle_player_name;
  text_marquee(8, 24, 108, player_label, CYAN, false);
  text_marquee(124, 24, 108, state.battle_enemy_name, CYAN, true);
  bar(8, 33, 104, static_cast<int>(player_hp_pct), hp_colour(player_hp_pct));
  bar(128, 33, 104, static_cast<int>(enemy_hp_pct), hp_colour(enemy_hp_pct));

  const int f = sprite_frame();
  const char* player_sprite_name = state.species ? state.species : state.battle_player_name;
  int player_sprite_x = state.player_x;
  int enemy_sprite_x = static_cast<int>(state.enemy_x) - 16;
  int player_sprite_y = 49;
  int enemy_sprite_y = 49;
  const bool player_phase = g_battle_visual.animating && exchange_ms < player_turn_ms;
  // Render each fighter's action separately, then hold its impact frame for a full
  // second so the hit/guard/miss cannot disappear before the player sees it.
  const std::uint32_t turn_ms = player_phase ? exchange_ms : exchange_ms - player_turn_ms;
  const std::uint32_t phase_ms = g_battle_visual.animating
      ? (turn_ms < kBattleActionMs ? turn_ms : kBattleImpactMs) : 0u;
  // Approach, hold the impact pose through the action window, then walk back. The
  // old version stopped at the lunge offset and the next exchange drew the pet at
  // home, which read as a teleport.
  const auto lunge = [](std::uint32_t t) {
    if (t < kBattleApproachMs) return static_cast<int>(42u * t / kBattleApproachMs);
    if (t < kBattleActionMs) return 42;
    const std::uint32_t back = t - kBattleActionMs;
    if (back >= kBattleReturnMs) return 0;
    return 42 - static_cast<int>(42u * back / kBattleReturnMs);
  };
  bool show_impact = false;
  bool show_skill_impact = false;
  bool show_shield = false;
  bool show_miss = false;
  bool show_fireball = false;
  bool show_enemy_skill_cast = false;
  int effect_x = 120;
  int fireball_x = 120;
  std::uint16_t fireball_colour = YELLOW;
  const bool defeated_enemy_turn = g_battle_visual.animating && !player_phase &&
      state.battle_last_enemy_action_skipped;
  if (g_battle_visual.animating && !defeated_enemy_turn) {
    const auto attacker_command = player_phase ? state.battle_last_player_command
                                               : state.battle_last_enemy_command;
    const bool attacker_missed = player_phase ? state.battle_last_player_missed
                                              : state.battle_last_enemy_missed;
    const bool target_guarding = player_phase
        ? (!state.battle_last_enemy_action_skipped &&
           state.battle_last_enemy_command == digiadv::BattleCommand::Defend)
        : state.battle_last_player_command == digiadv::BattleCommand::Defend;
    int target_x = player_phase ? enemy_sprite_x + 16 : player_sprite_x + 16;
    if (attacker_command != digiadv::BattleCommand::Defend &&
        attacker_command != digiadv::BattleCommand::Skill) {
      const int offset = lunge(turn_ms);
      if (player_phase) player_sprite_x += offset;
      else enemy_sprite_x -= offset;
    }
    if (attacker_missed && phase_ms >= kBattleImpactMs &&
        phase_ms < kBattleImpactMs + 200u) {
      const std::uint32_t back = phase_ms - kBattleImpactMs;
      const int recoil = static_cast<int>(6u * back / 100u);
      if (player_phase) enemy_sprite_x += (back < 100u ? recoil : 12 - recoil);
      else player_sprite_x -= (back < 100u ? recoil : 12 - recoil);
    }
    // phase_ms is intentionally clamped to the impact hold frame (250 ms).
    // Use the real turn time here, otherwise the projectile reappears at 250 ms
    // and stays frozen in front of the target for the rest of the turn.
    const std::uint32_t projectile_visible_ms = player_phase
        ? kBattleActionMs + 200u : exchange_total_ms;
    if (attacker_command == digiadv::BattleCommand::Skill &&
        turn_ms < projectile_visible_ms) {
      const int start_x = player_phase ? player_sprite_x + 34 : enemy_sprite_x - 4;
      const int end_x = player_phase ? enemy_sprite_x + 5 : player_sprite_x + 24;
      const std::uint32_t travel_ms = turn_ms < kBattleActionMs ? turn_ms : kBattleActionMs;
      // Keep the signed x delta signed before multiplying. The foe travels left,
      // and usual arithmetic conversions otherwise turn this into unsigned math,
      // overflowing the projectile position off-screen.
      const int travel = (end_x - start_x) * static_cast<int>(travel_ms) /
                         static_cast<int>(kBattleActionMs);
      const std::uint8_t attr = player_phase
          ? (player_form ? player_form->attribute : 3)
          : (enemy_form ? enemy_form->attribute : 3);
      fireball_x = start_x + travel;
      fireball_colour = battle_attribute_colour(attr);
      // Keep the orb at the target briefly after arrival. The impact phase below
      // uses the same 450 ms boundary, so slow display refreshes cannot skip it.
      show_fireball = true;
    }
    if (!player_phase && attacker_command == digiadv::BattleCommand::Skill &&
        turn_ms < kBattleActionMs) {
      show_enemy_skill_cast = true;
      // A slight lift-and-settle plus colored sparks gives the CPU a cast phase
      // without reusing the melee lunge.
      enemy_sprite_y -= ((turn_ms / 90u) & 1u) ? 2 : 0;
    }
    const std::uint32_t impact_ms =
        attacker_command == digiadv::BattleCommand::Skill ? kBattleSkillImpactMs : kBattleImpactMs;
    // A miss is announced once, when the blow would have landed, and then holds for the
    // rest of that fighter's turn: flipping the row back to the action caption mid-read
    // was noise.
    if (attacker_missed && turn_ms >= impact_ms) show_miss = true;
    if (turn_ms >= impact_ms && turn_ms < kBattleActionMs) {
      if (target_guarding && !attacker_missed) {
        effect_x = target_x;
        show_shield = true;
      } else if (attacker_missed) {
        effect_x = target_x;
      } else {
        const std::uint16_t damage = player_phase ? state.battle_last_player_damage
                                                  : state.battle_last_enemy_damage;
        const bool damage_landed = damage > 0;
        show_skill_impact = damage_landed &&
            attacker_command == digiadv::BattleCommand::Skill;
        show_impact = damage_landed &&
            attacker_command != digiadv::BattleCommand::Skill;
        if (damage_landed) {
          const int shake = ((phase_ms / 30u) & 1u) ? 3 : -3;
          if (player_phase) enemy_sprite_x += shake;
          else player_sprite_x += shake;
          target_x += shake;
        }
        effect_x = target_x;
      }
    }
  }
  if (show_enemy_skill_cast) {
    const int cast_frame = static_cast<int>(turn_ms / 75u);
    draw_battle_skill_cast(enemy_sprite_x + 16, enemy_sprite_y + 14,
                           fireball_colour, static_cast<std::uint32_t>(cast_frame));
  }
  if (!draw_sd_sprite(player_sprite_name, player_sprite_x, player_sprite_y, f, true)) {
    original_line_sprite_at_stage(line_stage_for_species(player_sprite_name),
                                  player_sprite_x, player_sprite_y, 1, true);
  }
  if (!draw_sd_sprite(state.battle_enemy_name, enemy_sprite_x, enemy_sprite_y, f, false)) {
    original_line_sprite_at_stage(line_stage_for_species(state.battle_enemy_name),
                                  enemy_sprite_x, enemy_sprite_y);
  }
  if (show_shield) draw_battle_shield(effect_x, 64);
  if (show_impact) draw_battle_impact(effect_x, 64);
  if (show_skill_impact) draw_battle_skill_splash(effect_x, 64, fireball_colour);
  // Draw the projectile last: at impact it shares the target sprite with the
  // burst, and must stay visible above that effect rather than read as a claw hit.
  if (show_fireball) draw_battle_fireball(fireball_x, 63, fireball_colour, !player_phase);
  // One feedback row above the fighters, shared with the action caption: the miss takes
  // it once and keeps it for the rest of the turn.
  if (show_miss) text_center(120, 40, "MISS", YELLOW);
  ui.drawFastHLine(8, 94, 224, GREEN);
  textf(8, 106, CYAN, "HP %u/%u DMG %u", shown_player_hp,
        player_form ? digiadv::battle_max_hp(*player_form, state.battle_stat[0]) : 0,
        shown_player_damage);
  char foe_hp_damage[32];
  snprintf(foe_hp_damage, sizeof(foe_hp_damage), "FOE HP %u/%u DMG %u",
           shown_enemy_hp,
           enemy_form && player_form
               ? digiadv::battle_opponent_max_hp(*enemy_form, *player_form, state.battle_stat[0],
                                                 state.ev_reset_item_used)
               : 0,
           shown_enemy_damage);
  text_right(231, 106, foe_hp_damage, PALE);
  if (g_battle_visual.animating) {
    // Only the OPPONENT's action is captioned (owner's choice): the player pressed the
    // button and knows what they chose, but the foe's guard or skill is otherwise
    // invisible. The player's own turn leaves the row empty.
    // Centred between the fighters, just under the two health bars: that band is empty in
    // both fights. Only an actual action is named — a defeated foe shows nothing, and a
    // miss is already drawn over the target.
    // A miss takes the row for its impact window; the caption waits so the two never
    // print over each other.
    if (!show_miss && !player_phase && !state.battle_last_enemy_action_skipped) {
      const auto action = state.battle_last_enemy_command;
      const char* what = action == digiadv::BattleCommand::Defend ? "DEFEND"
          : action == digiadv::BattleCommand::Skill ? "SKILL" : "ATTACK";
      char caption[24];
      snprintf(caption, sizeof(caption), "FOE %s", what);
      // Under the bars, in the same row the miss uses.
      text_center(120, 40, caption, PALE);
    }
  } else {
    char skill[18];
    snprintf(skill, sizeof(skill), "3 SKILL %u/%u", state.skill_charges,
             digiadv::skill_charges_max(state.stage));
    const char* names[3] = {"1 ATTACK", "2 DEFENSE", skill};
    for (int i = 0; i < 3; ++i) {
      const bool sel = static_cast<int>(g_battle_command) == i;
      const bool empty = i == 2 && state.skill_charges == 0;
      const int x[3] = {8, 74, 150};
      textf(x[i], 84, sel ? (empty ? DIM : YELLOW) : DIM, "%s", names[i]);
    }
  }
  footer(state.battle_player_hp ? "1-3 pick  Enter confirm  Esc back" : "Esc back");
}
bool bag_item_matches_tab(std::size_t index, unsigned tab) {
  if (index >= digiadv::item_count()) return false;
  const auto& item = digiadv::kItems[index];
  switch (tab % 3u) {
    case 0: return item.potion == 0;  // food and meals
    case 1: return item.potion == 2 || item.hp_restore != 0;  // recovery items
    default: return item.potion == 1 || item.potion == 4;  // permanent stat / EV items
  }
}

std::size_t bag_tab_count(unsigned tab, bool owned_only) {
  std::size_t count = 0;
  for (std::size_t i = 0; i < digiadv::item_count(); ++i) {
    if (bag_item_matches_tab(i, tab) && (!owned_only || state.items[i] != 0)) ++count;
  }
  return count;
}

std::size_t bag_tab_item(unsigned tab, std::size_t position, bool owned_only) {
  for (std::size_t i = 0; i < digiadv::item_count(); ++i) {
    if (!bag_item_matches_tab(i, tab) || (owned_only && state.items[i] == 0)) continue;
    if (position-- == 0) return i;
  }
  return digiadv::item_count();
}

void bag_move_selection(int delta) {
  const std::size_t count = bag_tab_count(g_bag_tab, true);
  if (count == 0) return;
  std::size_t position = 0;
  bool found = false;
  for (; position < count; ++position) {
    if (bag_tab_item(g_bag_tab, position, true) == state.bag_item) {
      found = true;
      break;
    }
  }
  if (!found) position = delta < 0 ? 0 : count - 1;
  else position = (position + count + (delta < 0 ? count - 1 : 1)) % count;
  state.bag_item = bag_tab_item(g_bag_tab, position, true);
}

void bag_change_tab(int delta) {
  g_bag_tab = static_cast<std::uint8_t>((g_bag_tab + 3u + (delta < 0 ? 2u : 1u)) % 3u);
  if (bag_tab_count(g_bag_tab, true) != 0) {
    state.bag_item = bag_tab_item(g_bag_tab, 0, true);
  } else if (bag_tab_count(g_bag_tab, false) != 0) {
    state.bag_item = bag_tab_item(g_bag_tab, 0, false);
  }
}

void bag(bool shop) {
  char head[24];
  snprintf(head, sizeof(head), "DP %u", static_cast<unsigned>(state.dp));
  top_with_slot(shop ? "DIGI SHOP" : "DIGI BAG", head, active_slot);

  constexpr std::size_t kVisibleRows = 4;
  const std::size_t rows = shop ? digiadv::item_count() : bag_tab_count(g_bag_tab, true);
  const std::size_t selected_position = [&]() {
    if (shop) return state.bag_item;
    for (std::size_t p = 0; p < rows; ++p)
      if (bag_tab_item(g_bag_tab, p, true) == state.bag_item) return p;
    return std::size_t{0};
  }();
  const std::size_t first = selected_position >= kVisibleRows
      ? selected_position - kVisibleRows + 1 : 0;

  if (shop) {
    text(5, 20, "ITEM", CYAN);
    text(139, 20, "UNIT", CYAN);
    text(198, 20, "OWNED", CYAN);
  } else {
    static const char* const kTabs[3] = {"FOOD", "MEDICINE", "SPECIAL"};
    for (unsigned tab = 0; tab < 3; ++tab) {
      const int x = 8 + static_cast<int>(tab) * 78;
      const bool active = tab == g_bag_tab;
      if (active) ui.fillRect(x - 3, 19, 70, 13, GREEN);
      text(x, 21, kTabs[tab], active ? TFT_BLACK : PALE);
    }
  }
  ui.drawFastHLine(4, 33, 232, DIM);

  for (std::size_t row = 0; row < kVisibleRows; ++row) {
    const std::size_t position = first + row;
    if (position >= rows) break;
    const std::size_t i = shop ? position : bag_tab_item(g_bag_tab, position, true);
    if (i >= digiadv::item_count()) continue;
    const auto& item = digiadv::kItems[i];
    const int y = 36 + static_cast<int>(row) * 12;
    const bool selected = i == state.bag_item;
    if (selected) ui.fillRect(4, y - 1, 232, 11, GREEN);
    const uint16_t label_colour = selected ? TFT_BLACK : PALE;
    item_icon(item, 8, y + 1, selected ? TFT_BLACK : CYAN);
    text_marquee(20, y, item.name, label_colour, shop ? 104 : 171,
                 selected ? GREEN : TFT_BLACK, selected);
    if (shop) {
      const bool afford = state.dp >= item.price;
      // A free item must not read as "0 DP", which looks like a broken price.
      if (item.price == 0)
        text(143, y, "FREE", selected ? TFT_BLACK : PALE);
      else
        textf(143, y, selected ? TFT_BLACK : (afford ? PALE : DIM), "%u DP",
              static_cast<unsigned>(item.price));
      if (i == 7 && state.ev_reset_item_used)
        text(199, y, "USED", selected ? TFT_BLACK : DIM);
      else if (i == 7 && state.ev_reset_item_bought)
        text(199, y, "OWNED", selected ? TFT_BLACK : DIM);
      else textf(203, y, selected ? TFT_BLACK : DIM, "x%u",
                 static_cast<unsigned>(state.items[i]));
    } else {
      textf(203, y, selected ? TFT_BLACK : PALE, "x%u",
            static_cast<unsigned>(state.items[i]));
    }
  }

  const bool has_selected = shop || rows != 0;
  if (has_selected && state.bag_item < digiadv::item_count()) {
    const auto& selected_item = digiadv::kItems[state.bag_item];
    char desc1[48];
    char desc2[48];
    if (selected_item.potion == 4) {
      snprintf(desc1, sizeof(desc1), "RESET ALL SIX EV COUNTERS");
      snprintf(desc2, sizeof(desc2), "TRAINED STATS ARE KEPT");
    } else if (selected_item.hp_restore != 0) {
      snprintf(desc1, sizeof(desc1), "BATTLE HP +%u", selected_item.hp_restore);
      snprintf(desc2, sizeof(desc2), "Capped at current form max HP");
    } else if (selected_item.potion == 2) {
      snprintf(desc1, sizeof(desc1), "CURES INJURY  HP +10%%");
      snprintf(desc2, sizeof(desc2), "ENERGY -5");
    } else if (selected_item.potion == 1) {
      snprintf(desc1, sizeof(desc1), "PERMANENT MELEE %s +1",
               selected_item.name[0] == 'A' ? "ATK" : "DEF");
      snprintf(desc2, sizeof(desc2), "Bonus capped at +40");
    } else {
      snprintf(desc1, sizeof(desc1), "FULL +%u  MOOD +%u",
               selected_item.fullness, selected_item.mood);
      if (selected_item.stamina != 0) snprintf(desc2, sizeof(desc2), "ENERGY +%u", selected_item.stamina);
      else snprintf(desc2, sizeof(desc2), "No energy recovery");
    }
    text(5, 87, shop ? "SELECTED ITEM" : "ITEM EFFECT", CYAN);
    text(5, 97, desc1, PALE);
    if (shop) {
      if (selected_item.price == 0)
        textf(5, 108, DIM, "QTY %u   TOTAL FREE", static_cast<unsigned>(g_shop_quantity));
      else
        textf(5, 108, DIM, "QTY %u   TOTAL %u DP", static_cast<unsigned>(g_shop_quantity),
              static_cast<unsigned>(selected_item.price) * g_shop_quantity);
    } else {
      text(5, 108, desc2, DIM);
    }
  } else {
    text(5, 89, "NO ITEMS IN THIS TAB", DIM);
  }
  footer(shop ? "UP/DN SELECT  L/R QTY  ENTER BUY  ESC" :
                "UP/DN SELECT  L/R TAB  ENTER USE  ESC");
}

void wifi() {
  // This screen used to be fiction: a made-up SSID "S113nc3", a fake scan count and a
  // fabricated -31 dBm reading. The link configuration lives further down the file, so
  // the screen reports what the state actually knows and points at the console for the
  // rest, rather than inventing numbers.
  const bool connected = cardputer_test::wifi_joined();
  top("WI-FI / CONNECT", connected ? "CONNECTED" : "OFFLINE");
  textf(6, 24, connected ? GREEN : YELLOW, "STATUS %s",
        connected ? "connected" : "offline");
  text(6, 44, "The link settings are edited from the console:", PALE);
  text(6, 58, "ssid <name>   pass <value>", DIM);
  text(6, 70, "relay <host>  port <n>", DIM);
  text(6, 82, "token <value>", DIM);
  text(6, 100, "Console: Tab, then help 2", PALE);
  footer("B BACK");
}
// --- hardware report -------------------------------------------------------
//
// One firmware has to run on both Cardputers: the original has no PSRAM and 8 MB
// of flash, the ADV has PSRAM and 16 MB. The build avoids both (PSRAM off, DIO
// flash, 8 MB layout), and this report is how the owner can see on the device
// which board was detected and whether the assumptions hold.
const char* board_name() {
  switch (M5.getBoard()) {
    case m5::board_t::board_M5Cardputer: return "Cardputer";
    case m5::board_t::board_M5CardputerADV: return "Cardputer ADV";
    default: return "unknown board";
  }
}

void board_report() {
  // printf, not Serial: Arduino's Serial is UART0 only, while the USB port the
  // device is plugged into is the secondary IDF console.
  ESP_LOGI("digiadv", "boot on %s (flash=%uMB psram=%uMB heap=%u)", board_name(),
           static_cast<unsigned>(ESP.getFlashChipSize() / (1024 * 1024)),
           static_cast<unsigned>(ESP.getPsramSize() / (1024 * 1024)),
           static_cast<unsigned>(ESP.getFreeHeap()));
}

// The board table knows the SD pins for whichever device was detected; the
// constants above are only used if it returns nothing.
struct SdPins {
  int sck;
  int miso;
  int mosi;
  int cs;
};

SdPins sd_pins() {
  SdPins pins{kSdSck, kSdMiso, kSdMosi, kSdCs};
  const int sck = M5.getPin(m5::pin_name_t::sd_spi_sclk);
  const int miso = M5.getPin(m5::pin_name_t::sd_spi_cipo);
  const int mosi = M5.getPin(m5::pin_name_t::sd_spi_copi);
  const int cs = M5.getPin(m5::pin_name_t::sd_spi_cs);
  if (sck >= 0 && miso >= 0 && mosi >= 0 && cs >= 0) {
    pins.sck = sck;
    pins.miso = miso;
    pins.mosi = mosi;
    pins.cs = cs;
  }
  return pins;
}

std::size_t cursor_count(const LocalState& s) {
  switch (s.screen) {
    case LocalScreen::Settings: return 8;
    case LocalScreen::TrainingMenu: return 6;
    case LocalScreen::BattleMenu: return 2;
    case LocalScreen::Partner: return 4;
    case LocalScreen::Library: return 3;
    case LocalScreen::Guide: return 9;
    case LocalScreen::Care: return 5;
    case LocalScreen::Bag: return digiadv::item_count();
    case LocalScreen::Shop: return digiadv::item_count();
    default: return 4;
  }
}


// Shares the sprite buffer with the home screen: one 32x32 frame, drawn at 2x so
// it reads at the size the original uses during the sequence.
bool load_species_frame(const char* name, int frame) {
  if (name == nullptr || !sprite.sd_available) return false;
  // Training redraws at gameplay rate. Re-reading a 32x32 sprite from SD on
  // every frame throttled the loop and made both the obstacle and gauge crawl.
  // Keep the last decoded frame in the shared sprite buffer; only load on a key
  // change. The renderer already consumes that buffer synchronously.
  static char cached_name[64] = {};
  static int cached_frame = -1;
  static std::uint16_t cached_pixels[digiadv_sd::kSpriteSize * digiadv_sd::kSpriteSize];
  if (cached_frame == frame && std::strcmp(cached_name, name) == 0) {
    std::memcpy(g_sd_sprite, cached_pixels, sizeof(cached_pixels));
    return true;
  }
  if (!digiadv_sd::load_frame(name, frame, g_sd_sprite)) return false;
  std::memcpy(cached_pixels, g_sd_sprite, sizeof(cached_pixels));
  std::snprintf(cached_name, sizeof(cached_name), "%s", name);
  cached_frame = frame;
  return true;
}

// Which way the pet is drawn: the sprite art faces left, so "right" is a horizontal mirror.
// Agility sets this from the steering input; every other mode asks for right.
Facing g_pet_facing = Facing::Right;
bool g_agility_facing_right = true;

void draw_sprite_scaled(int x, int y, int scale, int white_from_row) {
  const int size = static_cast<int>(digiadv_sd::kSpriteSize);
  for (int row = 0; row < size; ++row) {
    for (int col = 0; col < size; ++col) {
      const int src_col = (g_pet_facing == Facing::Right) ? (size - 1 - col) : col;
      const std::uint16_t colour = g_sd_sprite[row * size + src_col];
      if (colour == digiadv_sd::kTransparentKey) continue;
      const bool white = white_from_row >= 0 && row >= white_from_row;
      ui.fillRect(x + col * scale, y + row * scale, scale, scale,
                  white ? TFT_WHITE : colour);
    }
  }
}

// The ground the pet stands on, from the renderer: a single line drawn with
// sub_420550f0(ctx, 5, 0x62, 0x3a) — that is x = 5, y = 98, length 58. A 32x32 sprite
// at 2x puts its feet exactly on it at y = 34, which is the other row constant the
// renderer computes.
void training_ground() {
  // The frame draws it; kept for modes that want to place objects relative to it.
}

// The other training modes use a faint dot lattice inset from the frame.
void training_dots(int mode) {
  // The field box is (4,32)-(236,108) for every mode now.
  // Shooting and Resist have clean fields; Resist draws only its three actual paths
  // in training_resist() and must not get the generic full-field lattice.
  if (mode == 3 || mode == 4) return;
  const int top = 38, bottom = 104;
  for (int y = top; y <= bottom; y += 7) {
    for (int x = 9; x <= 231; x += 7) ui.drawPixel(x, y, 0x0861);
  }
}

constexpr int kPetLeft = 5;
constexpr int kPetTop = 34;   // 2x sprite, feet on the ground line at 98
constexpr int kGroundY = 98;

// Draws the pet on the training field the way the renderer does: one sprite, no bob.
void training_pet() {
  // The renderer's pet row is height/2 + 0x22 (34) for every mode except Stamina, which
  // stands on 0x48 (72) instead. At 2x the 32 px art starts at 34 with its feet on the
  // ground line at 98; at 1x on row 72 it starts at 40.
  const bool stamina = (static_cast<int>(state.training_mode) % 6) == 0;
  // Stamina: 1x sprite standing on the measured ground line at y=106, at x≈40.
  if (stamina) {
    if (load_species_frame(state.species, 0)) {
      draw_sprite_scaled(40, 69, 1, -1);
    } else {
      original_line_sprite(40, 69, 1);
    }
    return;
  }
  // The photos show the pet at its native 32 px in every mode, standing on the field's own
  // floor row — a 2x sprite was twice too big.
  const int scale = 1;
  const bool defense = state.training_mode == TrainingMode::Defense;
  const int left = defense ? 20 : kPetLeft;
  const int top = defense ? 66 : 76;
  if (load_species_frame(state.species, 0)) {
    draw_sprite_scaled(left, top, scale, -1);
  } else {
    original_line_sprite(left, top, scale);
  }
}


// The evolution screen, rebuilt from the decompiled original.
//
// The original is NOT a long cinematic: it is a 1.6 second technical readout —
// 「数码信号解析」 ("digital signal analysis") in the corner, a percentage at the top
// right, a framed sprite that grows to fit, three phase captions that step at 40 %
// and 80 % (「解析信号...」 parsing signal, 「形态显现...」 form appearing,
// 「构建数据...」 building data), a two-name line, a signal-strength line, and a
// 224 x 5 progress bar at y = 112 with a 3 px fill. Total 1600 ms, measured from
// `param_1 - start < 0x640` and a percent computed against 0x640.
//
// Our previous version was a 14 second blue field with a white ball and English
// placeholders, which is why it looked nothing like the device.
void evo_screen() {
  const std::uint32_t elapsed = millis() - g_evo.start_ms;
  const int pct = elapsed >= kEvoRunMs ? 100 : static_cast<int>(elapsed * 100u / kEvoRunMs);

  // Three phases, in the order the owner described from the device:
  //   0..45 %   the old form contracts and brightens into a core
  //  45..60 %  the core pulses as a white ball
  //  60..100 %  the NEW form grows out of that ball, ring by ring from the centre
  constexpr uint16_t kNight = 0x0862, kScan = 0x10C3;
  constexpr uint16_t kOrange = 0xFD20, kGreen = 0x07E0;
  ui.fillScreen(kNight);
  for (int y = 0; y < 135; y += 2) ui.drawFastHLine(0, y, 240, kScan);

  // Flying dashes: two streams, different speeds and lengths.
  for (int i = 0; i < 14; ++i) {
    const int speed = 60 + (i * 37) % 90;
    const int y = 20 + (i * 53) % 96;
    const int len = 6 + (i * 17) % 26;
    const int span = 240 + len;
    const int travel = static_cast<int>((elapsed * speed / 1000) % span);
    const int x = (i & 1) ? (span - travel - len) : (travel - len);
    ui.fillRect(x, y, len, 1, (i % 3) ? kOrange : kGreen);
  }

  constexpr int kCx = 120 - 32, kCy = 76 - 32;     // 2x sprite origin, centred
  const bool have_new = g_evo.to[0] != '\0';

  if (pct < 45) {
    // Keep the old sprite at a fixed native size and dissolve it across its
    // whole footprint. Do not use a shrinking circular mask: that reads as
    // scaling the current form down.
    const unsigned dissolve = static_cast<unsigned>(pct) * 100u / 45u;
    const unsigned glow = static_cast<unsigned>(pct) * 100u / 45u;
    draw_evo_source(g_evo.from, dissolve, glow,
                    static_cast<int>((elapsed / 120u) & 1u));
  } else if (pct < 60) {
    // Phase 2: a compact ball that visibly throbs before the next form appears.
    const int local = pct - 45;                       // 0..14
    const int radius = 9 + local / 3 + ((elapsed / 90u) & 1u ? 4 : 0);
    ui.fillCircle(120, 76, radius, TFT_WHITE);
    ui.fillCircle(120, 76, radius > 3 ? radius - 3 : 1, 0xFFE0);
  } else {
    // Phase 3: the new form grows out of the ball, ring by ring. Pixels outside the
    // growing radius stay hidden, so it looks like the sprite condenses out of the light.
    const int local = pct - 60;                       // 0..40
    if (g_evo.death) {
      // Form the same Digitama the player originally selected. Older saves can lack
      // lineage metadata; only those use the generic embedded fallback.
      constexpr int kSize = 32;
      const int radius = 1 + local * 26 / 40;
      const int r2 = radius * radius;
      const char* egg_name = g_evo.death_egg_id < digiadv::egg_count()
          ? digiadv::egg_name_at(g_evo.death_egg_id) : nullptr;
      const bool external = load_species_frame(egg_name, 0);
      const char* pixels = digiadv::kOriginalLineSprites[0];
      for (int row = 0; row < kSize; ++row) {
        for (int col = 0; col < kSize; ++col) {
          const std::uint16_t colour = external
              ? g_sd_sprite[row * kSize + col]
              : digiadv::original_line_color(pixels[row * kSize + col]);
          if ((external && colour == digiadv_sd::kTransparentKey) || (!external && colour == 0)) continue;
          const int dx = col - kSize / 2, dy = row - kSize / 2;
          if (dx * dx + dy * dy > r2) continue;
          ui.fillRect(kCx + col * 2, kCy + row * 2, 2, 2, colour);
        }
      }
    } else if (have_new && load_species_frame(g_evo.to, 0)) {
      constexpr int kSize = 32;
      const int radius = 1 + local * 26 / 40;         // 1..27 px in sprite space
      const int r2 = radius * radius;
      for (int row = 0; row < kSize; ++row) {
        for (int col = 0; col < kSize; ++col) {
          const std::uint16_t colour = g_sd_sprite[row * kSize + col];
          if (colour == digiadv_sd::kTransparentKey) continue;
          const int dx = col - kSize / 2, dy = row - kSize / 2;
          const int d2 = dx * dx + dy * dy;
          if (d2 > r2) continue;
          const bool edge = d2 > (radius - 3) * (radius - 3);
          ui.fillRect(kCx + col * 2, kCy + row * 2, 2, 2, edge ? 0xFFE0 : colour);
        }
      }
    } else if (have_new) {
      original_line_sprite(kCx, kCy, 2);
    }
  }

  text_center(120, 4, g_evo.death
      ? (pct >= 100 ? "DIGITAMA FORMED" : "LIFE CYCLE ENDING")
      : (pct >= 100 ? "EVOLUTION COMPLETE" : "REBUILDING DATA STRUCTURE"), kOrange);
  if (g_evo.from_partner && !g_evo.death) {
    text(2, 4, "P2", CYAN);       // which pet this belongs to
  }
  if (g_evo.death && pct >= 100) {
    // The animation and the caption must name the same egg, and the bonus shown here is
    // the one just granted to that egg, not the pet's old power.
    const char* egg_name = g_evo.death_egg_id < digiadv::egg_count()
        ? digiadv::egg_name_at(g_evo.death_egg_id)
        : (state.origin_egg_id < digiadv::egg_count()
               ? digiadv::egg_name_at(state.origin_egg_id) : "Digitama");
    text_center(120, 92, egg_name, PALE);
    const unsigned bonus = state.traited_egg_pending ? state.traited_egg_bonus : 0u;
    textf(6, 104, YELLOW, "POWER BONUS +%u", bonus);
  } else {
    char pct_text[8];
    snprintf(pct_text, sizeof(pct_text), "%u%%", static_cast<unsigned>(pct));
    if (pct >= 100 && state.trait_power != 0) {
      text_center(120, 92, pct_text, PALE);
      textf(6, 104, YELLOW, "POWER BONUS +%u", static_cast<unsigned>(state.trait_power));
    } else {
      text_center(120, 108, pct_text, PALE);
    }
  }
  ui.drawRect(10, 119, 220, 6, DIM);
  const int fill = 216 * pct / 100;
  if (fill > 0) ui.fillRect(12, 121, fill, 2, kGreen);
}



// Set while the catalogue is being used to pick a partner species instead of
// opening a reference sheet.

void library_menu() {
  top("LIBRARY", partner_active ? "P2 SET" : "NO P2");
  const char* rows[3] = {"1 Species catalog", partner_active ? "2 Partner / switch" : "2 Set partner",
                         "3 Rules & mechanics"};
  for (int i = 0; i < 3; ++i) {
    const int y = 36 + i * 18;
    frame(8, y - 2, 224, 15, i == static_cast<int>(state.cursor) ? GREEN : DIM);
    textf(14, y, i == static_cast<int>(state.cursor) ? YELLOW : PALE, "%s", rows[i]);
  }
  footer("Enter open  Esc back");
}

struct GuideTopic {
  const char* title;
  const char* lines[20];
};

constexpr GuideTopic kGuideTopics[] = {
    {"Care calls", {"Hunger has four hearts over", "100 points.",
                    "An empty meter triggers a call.", "Answer within 10 minutes.",
                    "After that, one care mistake", "is recorded for the missed call.",
                    "Energy has no call: at zero the", "pet lies down by itself.",
                    "20 empty hunger events/form or", "6h continuously injured can kill.",
                    "Injuries: 12 through Stage III,", "20 at Stage IV+ per form/device.",
                    "Mistakes cost Condition hearts,", "Mood and the evolution caps.",
                    "They never kill on their own.", "Keep the meter above zero.", "", "", ""}},
    {"Hunger", {"Meat adds one hunger heart", "and 1 weight.",
                "Feeding stops at four hearts.", "At full, heart loss pauses for", "60 minutes.",
                "After the pause, the next loss", "waits one full stage interval.",
                "All Digimon use DMC stage", "median intervals:",
                "Baby I 3m; Baby II 30m;", "Child 43m; Adult 48m;", "Perfect 59m; Super Ult. 63m.",
                "Filling the meter does not", "cause an immediate loss when", "the 60-minute pause ends.", ""}},
    {"Energy", {"Energy is the shared limit for", "training and battles; there is", "no separate TP meter.",
                 "Passive idle energy loss", "pauses for 60 minutes when", "energy reaches full.",
                 "The pause only stops idle", "decay: normally 1 energy per", "minute while awake.",
                 "Training and battle costs", "still apply normally.",
                 "Energy spent during the pause", "is not refunded or protected.",
                 "Rest and energy items can", "restore energy.", "", "", ""}},
    {"Sleep", {"There is no fixed bedtime.", "Let the Digimon sleep whenever", "it wants to rest; going to bed", "does not cause a penalty.",
                "Hunger loss and idle energy", "drain pause; stage time too.", "Energy and HP recover during", "sleep, one point per minute.",
                "Let it rest until energy and HP", "are full. Waking it early by", "interaction counts as a sleep", "disturbance, not a care mistake.",
                "", "", "", "", ""}},
    {"Training", {"Training is selected from the", "Training menu; six game types", "are available.",
                  "Each completed session costs", "energy. The game result updates", "the relevant training stat.",
                  "Training sessions and battles", "both contribute to Effort.",
                  "Effort rises 1 heart per 10", "training sessions / battles", "combined (max 4).",
                  "Condition and Effort are", "separate evolution factors.",
                  "Use the catalog card for", "species-specific requirements.", "", ""}},
    {"Battles", {"A battle costs energy and", "updates the battle record.",
                 "Attribute advantage adds 5", "percentage points to hit rate:",
                 "Vaccine beats Virus; Virus", "beats Data; Data beats Vaccine.",
                 "Free has no advantage or", "weakness.",
                 "Battle outcomes and wins can", "affect evolution requirements.",
                 "Battle energy costs still", "apply during the full-energy", "idle-loss pause.", "", "", ""}},
    {"Evolution", {"Evolution needs the stage", "timer and a valid species route.",
                   "Routes can require stage time,", "training, proficiency, battles", "or wins.",
                   "Condition: +1 per care mistake", "(and eligible low-HP battle", "losses); max 4.",
                   "Effort: +1 per 10 trainings /", "battles combined; max 4.",
                   "Some routes also limit sleep", "disturbances or require win rate.",
                   "From Stage III on, Mood must", "reach 91 before any evolution.",
                   "The catalog card shows the", "known routes and requirements.",
                   "If no route is met, evolution", "does not pick a random form.", "", ""}},
    {"Partner & Jogress", {"A second Digimon occupies slot 2", "and keeps its own saved state.",
                           "Switching changes which pet is", "active; it does not merge them.",
                           "Jogress requires a matching", "species pair and rule.",
                           "The Partner screen shows the", "available action for the pair.",
                           "Mode change is separate: it", "requires a species with a", "defined alternate form.",
                           "The Library can set or switch", "the partner.", "", "", ""}},
    {"Food & items", {"Normal Meat: +25 hunger points", "(one heart), +2 mood.",
                       "Large Meat: +60 hunger points", "and +3 mood.",
                       "Nutritious Meal: +45 hunger,", "+8 mood, +10 energy.",
                       "Attack / Defense Potion: +1", "permanent stat; cap 40 each.",
                       "Healing Medicine: treats injury,", "+10 HP, costs 5 energy.",
                       "HP Potion: restores up to 50", "battle HP points.",
                       "EV Reset clears training EVs,", "not stats already earned.",
                       "Use Bag to consume; Shop to", "buy. Failed use costs no item."}},
};
constexpr int kGuideTopicCount = sizeof(kGuideTopics) / sizeof(kGuideTopics[0]);
bool g_guide_detail = false;
int g_guide_scroll = 0;
constexpr int kGuideVisibleLines = 7;

void guide_screen() {
  char pos[16];
  snprintf(pos, sizeof(pos), "%u/%d", static_cast<unsigned>(state.cursor) + 1,
           kGuideTopicCount);
  if (g_guide_detail) {
    const GuideTopic& topic = kGuideTopics[state.cursor % kGuideTopicCount];
    top(topic.title, pos);
    int line_count = 0;
    for (const char* row : topic.lines) if (row != nullptr && *row != '\0') ++line_count;
    const int max_scroll = line_count > kGuideVisibleLines ? line_count - kGuideVisibleLines : 0;
    if (g_guide_scroll > max_scroll) g_guide_scroll = max_scroll;
    int logical = 0;
    int visible = 0;
    for (const char* row : topic.lines) {
      if (row == nullptr || *row == '\0') continue;
      if (logical++ < g_guide_scroll) continue;
      if (visible >= kGuideVisibleLines) break;
      text(5, 27 + visible * 12, row, PALE);
      ++visible;
    }
    footer(max_scroll ? "Up/Down scroll  L/R topic" : "L/R topic  Esc list");
    return;
  }
  top("RULES & MECHANICS", pos);
  int first = state.cursor > 5 ? state.cursor - 5 : 0;
  if (first > kGuideTopicCount - 6) first = kGuideTopicCount - 6;
  for (int row = 0; row < 6 && first + row < kGuideTopicCount; ++row) {
    const int i = first + row;
    const int y = 28 + row * 14;
    frame(5, y - 1, 230, 13, i == static_cast<int>(state.cursor) ? GREEN : DIM);
    text(11, y + 1, kGuideTopics[i].title,
         i == static_cast<int>(state.cursor) ? YELLOW : PALE);
  }
  footer("Enter details  Up/Down select");
}

void partner_screen() {
  top("PARTNER", partner_active ? "SLOT 2" : "EMPTY");
  const digiadv::JogressRule* jogress = available_jogress();
  const bool can_mode_change = digiadv::has_mode_change(state.species);

  char jogress_row[64];   // "Jogress: needs Nightmare Soldiers" plus the key prefix
  if (!partner_active) snprintf(jogress_row, sizeof(jogress_row), "1 Set a partner");
  else if (jogress != nullptr) snprintf(jogress_row, sizeof(jogress_row), "1 Jogress -> %s", jogress->to);
  else if (!partner_active) snprintf(jogress_row, sizeof(jogress_row), "1 Set a partner");
  else {
    // No usable rule: either this pair has no fusion at all, or the fusion exists on a
    // different egg than the one this pet hatched from. Saying which is the difference
    // between "nothing here" and "you need that egg", and the owner asked for the egg
    // dependency to be visible rather than implied.
    const digiadv::BattleForm* mate = partner.species != nullptr
        ? digiadv::battle_form_by_name(partner.species) : nullptr;
    const digiadv::JogressRule* elsewhere = mate != nullptr
        ? digiadv::find_jogress_any(state.species, mate->attribute,
                                    static_cast<std::uint8_t>(mate->stage), mate->name,
                                    digiadv::kJogressRules, digiadv::jogress_rule_count())
        : nullptr;
    if (elsewhere != nullptr) {
      char egg_name[28] = {0};
      for (std::uint8_t e = 0; e < 16; ++e) {
        if ((elsewhere->eggs & digiadv::egg_mask_for(e)) == 0) continue;
        const char* egg = digiadv::egg_name_at(e);
        if (egg == nullptr) continue;
        snprintf(egg_name, sizeof(egg_name), "%s", egg);
        for (char* q = egg_name; *q; ++q) {
          if (q[0] == ' ' && q[1] == 'D' && q[2] == 'i' && q[3] == 'g') { *q = '\0'; break; }
        }
        break;
      }
      snprintf(jogress_row, sizeof(jogress_row), "1 Jogress: needs %s",
               egg_name[0] != '\0' ? egg_name : "another egg");
    } else {
      snprintf(jogress_row, sizeof(jogress_row), "1 Jogress: no rule");
    }
  }

  // Both creatures, side by side on the left: this screen is about the pair, so the
  // main pet is drawn here too rather than only named.
  text(6, 20, "P2", CYAN);
  if (partner_active && partner.species != nullptr) {
    pet_sprite(partner.species, 8, 30, 1);
  }
  text(56, 20, "P1", CYAN);
  if (state.species != nullptr) {
    pet_sprite(state.species, 56, 30, 1);
  }

  const char* rows[5] = {
      jogress_row,
      can_mode_change ? "2 Mode change" : "2 Mode change: none",
      partner_active ? "3 Change partner" : "3 Set partner",
      partner_active ? "4 Switch pet" : "4 No partner",
      partner_active ? "5 Remove partner" : "5 -",
  };
  const int row_count = partner_active ? 5 : 4;
  for (int i = 0; i < row_count; ++i) {
    const int y = 22 + i * 15;
    if (i == static_cast<int>(state.cursor)) frame(96, y - 2, 138, 13, GREEN);
    const bool enabled = (i == 0 && jogress != nullptr) || (i == 1 && can_mode_change) ||
                         (i >= 2 && (i == 2 || partner_active));
    const std::uint16_t label_colour = !enabled ? DIM
        : (i == static_cast<int>(state.cursor) ? YELLOW : PALE);
    // Keep a clear gutter before the right edge of the selection frame. The
    // marquee clip is intentionally narrower than the frame: some display
    // backends render glyph overhang beyond the nominal font width.
    text_marquee(100, y, rows[i], label_colour, 120, TFT_BLACK,
                 i == static_cast<int>(state.cursor));
  }
  if (partner_active) {
    textf(8, 92, CYAN, "slot 2: %s", partner.species != nullptr ? partner.species : "-");
    textf(8, 102, DIM, "stage %u", static_cast<unsigned>(partner.stage));
  } else {
    text(8, 92, "no second pet yet", DIM);
  }
  footer("Enter run  Esc back");
}

// The Digitama picker. Sixteen eggs live in the database, each leading to its own
// Baby, so the choice is the line the player commits to. Names carry a " Digitama"
// suffix that would eat the row; what matters is which form hatches out.

// The egg picker as the original draws it: ONE card with lines of text, not a grid.
// The photo of the device shows the card as
//   选择数码蛋 / 数码蛋(兼容) / 1/1 / 孵化2秒 / 已解锁 / 未发现蛋数据库:兼容模式
//   <footer> ‹›选择 Enter确认 Esc返回
// i.e. title, name, counter, HATCH TIME, lock state, a note, and the pager keys. That
// is what this screen reproduces, in English.
void egg_select() {
  const std::size_t count = digiadv::egg_count();
  const char* full = count ? digiadv::egg_name_at(state.cursor % count) : nullptr;
  char counter[24];
  snprintf(counter, sizeof(counter), "%u/%u", static_cast<unsigned>(state.cursor + 1),
           static_cast<unsigned>(count));
  top("CHOOSE DIGITAMA", sprite.sd_available ? "SD" : "NO SD");

  char label[28];
  snprintf(label, sizeof(label), "%s", full != nullptr ? full : "Digitama");
  textf(6, 22, CYAN, "%s", label);
  textf(6, 36, PALE, "%s", counter);
  // The owner-selected 10-minute hatch time differs from the device's compatibility egg
  // string, which shows "孵化2秒", two seconds.
  char hatch_label[12];
  format_duration_label(hatch_label, sizeof(hatch_label),
                        digiadv::HatchConfig{}.hatch_ms / 1000u);
  textf(6, 50, PALE, "HATCH %s", hatch_label);
  const bool unlocked = egg_is_available(state.cursor % count);
  textf(6, 64, unlocked ? GREEN : YELLOW, unlocked ? "UNLOCKED" : "LOCKED");
  // The unlock condition and the trait bonus are two different facts and both are
  // useful on a locked egg: the bonus line used to replace the condition, which left
  // "LOCKED" with no visible reason.
  const char* hint = egg_unlock_hint(state.cursor % count);
  // The trait belongs to one egg (canon: it raises "the Digimon that hatches from
  // it"), so the bonus line is printed only on the egg that carries it. Showing it on
  // every card made a trait look like a profile-wide stat.
  const bool show_bonus = state.traited_egg_pending &&
      state.traited_egg_id < digiadv::egg_count() &&
      state.traited_egg_id == state.cursor % count;
  int info_y = 78;
  if (!unlocked && hint != nullptr) {
    text(6, info_y, hint, DIM);
    info_y += 14;
  }
  if (show_bonus) {
    textf(6, info_y, YELLOW, "POWER BONUS +%u",
          static_cast<unsigned>(state.traited_egg_bonus));
  }

  // The egg itself, large on the right, with the small idle animation the device shows:
  // a one-pixel side-to-side wobble and a one-pixel bob, on different periods so it
  // never looks like a metronome.
  // Owner: the egg is small and floats off to the side, with a visible animation. So the
  // bob gets real amplitude (0..3 px), the wobble stays one pixel, and the shadow under it
  // shrinks and fades as the egg rises — that reads as floating rather than a static icon.
  const std::uint32_t now = millis();
  const int phase = static_cast<int>((now / 240u) % 4);
  const int wobble = (phase == 1) ? 1 : (phase == 3 ? -1 : 0);
  const int bob = static_cast<int>((now / 200u) % 4u);
  const int lift = bob > 2 ? 4 - bob : bob;               // 0,1,2,3,2,1 ... smooth float
  // Owner: the egg must sit centred over its shadow and read bigger than a 32 px cell.
  // Scale 2 (64x64), horizontally centred on x=200, with the shadow centred under it and
  // shrinking as the egg rises.
  constexpr int kEggScale = 2;
  constexpr int kEggSize = 32 * kEggScale;
  constexpr int kEggCentre = 200;
  const int egg_x = kEggCentre - kEggSize / 2 + wobble;
  const int egg_y = 22 + lift;
  const int shadow_w = 40 - lift * 4;
  ui.fillRect(kEggCentre - shadow_w / 2, 104, shadow_w, 2, lift ? 0x2124 : DIM);
  const bool art = full != nullptr && draw_sd_sprite_scaled(full, egg_x, egg_y,
                                                            static_cast<int>((now / 500u) & 1u),
                                                            kEggScale);
  if (!art) {
    const char* pixels = digiadv::kOriginalLineSprites[0];
    for (int row = 0; row < 32; ++row) {
      for (int col = 0; col < 32; ++col) {
        const std::uint16_t colour = digiadv::original_line_color(pixels[row * 32 + col]);
        if (colour == 0) continue;
        ui.fillRect(egg_x + col * kEggScale, egg_y + row * kEggScale,
                    kEggScale, kEggScale, colour);
      }
    }
  }
  footer("arrows select  Enter confirm  Esc back");
}

void egg_unlock_screen() {
  std::size_t index = 0;
  while (index < digiadv::egg_count() && !(g_egg_notice_mask & (1u << index))) ++index;
  if (index >= digiadv::egg_count()) return;
  ui.fillScreen(TFT_BLACK);
  top("DIGITAMA UNLOCKED", "NEW EGG");
  text_center(120, 25, digiadv::egg_name_at(index), YELLOW);
  const char* hint = egg_unlock_hint(index);
  text_center(120, 42, "UNLOCK CONDITION", CYAN);
  text_center(120, 56, hint != nullptr ? hint : "", PALE);
  const bool art = draw_sd_sprite_scaled(digiadv::egg_name_at(index), 168, 46,
                                         static_cast<int>((millis() / 500u) & 1u), 2);
  if (!art) text(168, 48, "EGG", DIM);
  text_center(120, 116, "ENTER: CONTINUE", GREEN);
}

const digiadv::JogressRule* available_jogress();

void link_draw();   // defined with the link screen, below draw()
void settings() {
  top("SETTINGS", "");
  char sound_row[32];
  snprintf(sound_row, sizeof(sound_row), "Sound: %s / Enter", g_sound ? "on" : "off");
  char led_row[32];
  snprintf(led_row, sizeof(led_row), "LED: %s / Enter", g_led_enabled ? "on" : "off");
  char debug_row[24];
  snprintf(debug_row, sizeof(debug_row), "Debug: %s / Enter", g_debug ? "on" : "off");
  // The scene names are long ("Field Alt (Nightmare Soldiers)"), so the row cannot just
  // print them: it ran over the next line. The label stays put and the name scrolls in
  // the space that is left, which is what the fixed-width font needs.
  char bg_row[48];
  snprintf(bg_row, sizeof(bg_row), "%s%s", bg_name(g_bg_index),
           g_bg_loaded ? "" : " (no file)");
  const char* reset_row = g_reset_armed ? "Reset progress: confirm!" : "Reset progress / Enter";
  const char* rows[] = {sound_row, "Brightness / Enter", led_row, "Manual save / Enter",
                        "Save info / Enter", debug_row, "", reset_row};
  for (int i = 0; i < 8; ++i) {
    const bool selected = i == static_cast<int>(state.cursor);
    const int y = 18 + i * 11;
    if (i == 6) {
      constexpr int kNameX = 8 + 12 * 6;         // after "Background: "
      text(8, y, "Background: ", selected ? YELLOW : PALE);
      text_marquee_left(kNameX, y, 232 - kNameX, bg_row, selected ? YELLOW : PALE);
      continue;
    }
    textf(8, y, selected ? YELLOW : PALE, "%s", rows[i]);
  }
  footer("up/down select  Enter apply  Esc back");
}

// Backdrop chooser. Forty-two scenes do not fit a single cycling row: stepping through
// them with Enter was slow and gave no idea of where you were, so this lists six at a
// time like the catalogue. The highlight moves, Enter applies and stays, Esc leaves with
// whatever is already applied.
constexpr int kBackdropRows = 6;
void backdrops_screen() {
  char count[24];
  snprintf(count, sizeof(count), "%u/%u", static_cast<unsigned>(g_backdrop_cursor) + 1u,
           static_cast<unsigned>(kBgCount));
  top("BACKGROUND", count);
  std::size_t first = 0;
  if (g_backdrop_cursor >= kBackdropRows) first = g_backdrop_cursor - kBackdropRows + 1;
  for (int row = 0; row < kBackdropRows && first + row < static_cast<std::size_t>(kBgCount);
       ++row) {
    const int index = static_cast<int>(first) + row;
    const int y = 22 + row * 15;
    const bool selected = index == static_cast<int>(g_backdrop_cursor);
    const bool applied = index == static_cast<int>(g_bg_index);
    if (selected) frame(4, y - 2, 232, 14, GREEN);
    // Leave the right-hand column for the day/night mark; long names scroll rather than
    // run under it.
    text_marquee_left(10, y, 232 - 10 - 6 * 6, bd::kScenes[index].name,
                      selected ? YELLOW : PALE);
    const bd::Scene& scene = bd::kScenes[index];
    const char* mark = applied ? (g_bg_loaded ? "USED" : "MISSING") : "";
    if (scene.plain) {
      text_right(230, y, mark, applied ? (g_bg_loaded ? GREEN : RED) : DIM);
    } else {
      // Scenes split by day and night: say which file this scene will use.
      bool night_art = false;
      const char* suffix = bg_variant_suffix(scene, bg_night(), &night_art);
      text_right(230, y, applied ? mark : suffix, applied ? (g_bg_loaded ? GREEN : RED) : DIM);
    }
  }
  text(8, 112, g_bg_note[0] ? g_bg_note : "", RED);
  footer("arrows browse  Enter use  Esc back");
}

// The species catalogue. page_catalog() steps six rows, so the list shows six and
// keeps the cursor visible; Enter opens the reference sheet for the selected name.
void catalog() {
  const std::size_t total = digiadv::species_count();
  if (total == 0) return;
  char count[24];
  snprintf(count, sizeof(count), "%u/%u", static_cast<unsigned>(state.catalog_cursor + 1),
           static_cast<unsigned>(total));
  top("CATALOG", count);
  constexpr std::size_t kRows = 6;
  std::size_t first = 0;
  if (state.catalog_cursor >= kRows) first = state.catalog_cursor - kRows + 1;
  for (std::size_t row = 0; row < kRows && first + row < total; ++row) {
    const std::size_t index = first + row;
    const int y = 22 + static_cast<int>(row) * 15;
    const bool selected = index == state.catalog_cursor;
    if (selected) frame(4, y - 2, 232, 14, GREEN);
    // Met in battle but never raised: listed by name, dimmed, and its evolution
    // data stays locked until the player raises it.
    const bool owned = species_is_discovered(digiadv::kSpeciesCatalog[index].name);
    const bool met = owned || species_is_met(digiadv::kSpeciesCatalog[index].name);
    const char* row_name = met ? digiadv::kSpeciesCatalog[index].name : "???";
    textf(10, y, selected ? YELLOW : (owned ? PALE : DIM), "%s", row_name);
    // Roman numerals, not the raw index: the column is the evolution stage, and a
    // bare "3" in the corner read as a counter.
    char stage[8];
    if (std::strcmp(row_name, "???") == 0) {
      snprintf(stage, sizeof(stage), "?");
    } else {
      static const char* const kRoman[] = {"?", "I", "II", "III", "IV", "V", "VI", "VII"};
      const unsigned st = digiadv::kSpeciesCatalog[index].stage;
      snprintf(stage, sizeof(stage), "%s", st < sizeof(kRoman) / sizeof(kRoman[0]) ? kRoman[st] : "?");
    }
    text_right(230, y, stage, selected ? YELLOW : DIM);
  }
  footer("arrows browse  Enter details  Esc back");
}

// --- mini console (Tab) ----------------------------------------------------
//
// [OUR FEATURE] The original exposes its commands over the serial console, which
// needs a PC attached. This puts a small one on the device so a pet can be
// inspected and nudged in place: Tab opens it from any screen, Enter runs a line,
// Tab or Esc closes it. Nothing here changes how the game plays.
constexpr int kConsoleLines = 6;
constexpr int kConsoleCols = 40;
static bool g_console_open = false;
static char g_console_input[kConsoleCols + 1] = {0};
static int g_console_len = 0;
static char g_console_log[kConsoleLines][kConsoleCols + 1];
static int g_console_used = 0;

void console_add(const char* text) {
  if (text == nullptr) return;
  if (g_console_used == kConsoleLines) {
    for (int i = 1; i < kConsoleLines; ++i) {
      memcpy(g_console_log[i - 1], g_console_log[i], kConsoleCols + 1);
    }
    --g_console_used;
  }
  snprintf(g_console_log[g_console_used], kConsoleCols + 1, "%s", text);
  ++g_console_used;
}

void console_addf(const char* fmt, ...) {
  char line[kConsoleCols + 1];
  va_list args;
  va_start(args, fmt);
  vsnprintf(line, sizeof(line), fmt, args);
  va_end(args);
  console_add(line);
}

// The console, adapted to what this firmware can actually do.
//
// The original's vocabulary was recovered from the decompiled binary (help pages,
// debug, mon, save/saveinfo/record/health, confirm-by-typing). Its network and
// database commands have nothing behind them here, so they are gone, and the
// commands for our own features — eggs, forced evolution, the animation, jogress,
// mode change, backgrounds, sprite and sheet loading — take their place.
enum class Pending { None, Reset, SetSpecies, SetStage, Hatch };
static Pending g_pending = Pending::None;
static std::uint16_t g_pending_id = 0;
static char g_pending_text[40];
static std::size_t g_mon_page = 0;
static std::size_t g_egg_page = 0;

std::size_t species_total() {
  return sizeof(digiadv::kSpeciesCatalog) / sizeof(digiadv::kSpeciesCatalog[0]);
}

// Help pages, written as documentation rather than a command list: the original's
// terminal paginates its manual with help 2..5, and the content here is everything this
// firmware actually does, with the numbers it actually uses.
static int g_sd_mhz = 0;

void console_help(const char* arg) {
  if (arg == nullptr || arg[0] == '\0') {
    console_add("help 2 commands");
    console_add("help 3 evolution gates");
    console_add("help 4 lifecycle");
    console_add("help 5 battle");
    console_add("help 6 care and sleep");
    console_add("help evo this form");
    return;
  }
  if (strcmp(arg, "2") == 0) {
    console_add("debug on|off   mon  mon list");
    console_add("mon <id>   egg  egg <n>");
    console_add("evolve  anim  train <1-6>");
    console_add("battle [name]  feed  med  care");
    console_add("sleep  partner  jogress  mode");
    console_add("status health record saveinfo");
    console_add("ev reset  dp stress mistakes <n>");
    console_add("injuries <0..65535>");
    console_add("stage species bg clock sprite ref");
    console_add("save reset version clear close");
    return;
  }
  if (strcmp(arg, "3") == 0) {
    console_add("stage gate: time / trainings");
    console_add("           proficiency / mistake cap");
    for (std::uint8_t stage = 1; stage <= 5; ++stage) {
      const digiadv::GateInfo gate = digiadv::gate_info(stage);
      char duration[12];
      format_duration_label(duration, sizeof(duration), gate.seconds);
      if (gate.mistake_cap == 65535) {
        console_addf("%u>%u  %s  t%u p%u no-limit", static_cast<unsigned>(stage),
                     static_cast<unsigned>(stage + 1), duration, gate.trainings,
                     gate.proficiency);
      } else {
        console_addf("%u>%u  %s  t%u p%u m%u", static_cast<unsigned>(stage),
                     static_cast<unsigned>(stage + 1), duration, gate.trainings,
                     gate.proficiency, gate.mistake_cap);
      }
    }
    console_addf("clock stops while stress >= %u", digiadv::stress_gate_limit());
    return;
  }
  if (strcmp(arg, "4") == 0) {
    console_add("0 egg   1 baby   2 baby2");
    console_add("3 child 4 adult 5 perfect 6 ultimate");
    char hatch_duration[12];
    format_duration_label(hatch_duration, sizeof(hatch_duration),
                          digiadv::HatchConfig{}.hatch_ms / 1000u);
    console_addf("hatch %s, then form: %u", hatch_duration, static_cast<unsigned>(state.stage));
    console_addf("skill %u/%u", state.skill_charges,
                 digiadv::skill_charges_max(state.stage));
    console_add("skill charges refill when it wakes");
    return;
  }
  if (strcmp(arg, "5") == 0) {
    console_add("1 melee  2 defend  3 skill");
    console_add("melee uses MEL ATK vs MEL DEF");
    console_add("skill uses RNG ATK vs RNG DEF");
    console_add("defend deals nothing, doubles DEF");
    console_add("fight costs 5 energy; a win pays 5 DP");
    console_add("40 exchanges max, more HP wins");
    console_addf("wins %u / battles %u", state.wins, state.battles);
    return;
  }
  if (strcmp(arg, "6") == 0) {
    console_add("hunger death: 20 empties, full refill clears");
    console_add("injury death: 12 thru III, 20 IV+");
    console_add("continuous injury: 6h death");
    console_add("IV/V neglect: 5+ after timer, no evo");
    console_add("VI+ neglect: 5+ after 48h/form");
    console_add("final form: no evolution gate, neglect stays");
    console_add("sleep: no schedule; death timers pause");
    console_add("condition +1 per mistake, low-HP loss, or untreated injury hour (max 4)");
    console_add("effort hearts = (trainings+battles)/10");
    console_addf("hunger %u strength %u stress %u", state.hunger_hearts,
                 state.strength_hearts, state.stress);
    return;
  }
  if (strcmp(arg, "evo") == 0) {
    int shown = 0;
    bool jogress_edge = false;
    for (std::size_t i = 0; i < digiadv::evolution_rule_count(); ++i) {
      const digiadv::EvolutionRule& rule = digiadv::kEvolutionRules[i];
      if (state.species == nullptr) break;
      const char* a = rule.from;
      const char* b = state.species;
      while (*a != '\0' && *a == *b) { ++a; ++b; }
      if (*a != *b) continue;
      if (digiadv::evolution_requires_jogress(rule.from, rule.to)) {
        jogress_edge = true;
        continue;
      }
      if (shown >= 5) continue;
      // Print only the bounds the flags actually use, plus the stage gate every branch
      // inherits. Printing all fields read as "every condition is 0", which is exactly how
      // the source stores an unconditional Baby branch.
      char line[64];
      int n = snprintf(line, sizeof(line), "%s", rule.to);
      const struct { std::uint16_t bit, lo, hi; const char* tag; } fields[] = {
          {1u << 0, rule.care_min, rule.care_max, "care"},
          {1u << 1, rule.train_min, rule.train_max, "train"},
          {1u << 2, rule.battle_min, rule.battle_max, "battle"},
          {1u << 3, rule.disturb_min, rule.disturb_max, "disturb"},
          {1u << 4, rule.condition_min, rule.condition_max, "cond"},
          {1u << 5, rule.effort_min, rule.effort_max, "effort"},
      };
      bool any = false;
      for (const auto& f : fields) {
        if ((rule.flags & f.bit) == 0) continue;
        if (f.hi >= 999) {
          n += snprintf(line + n, sizeof(line) - n, " %s %u+", f.tag,
                        static_cast<unsigned>(f.lo));
        } else {
          n += snprintf(line + n, sizeof(line) - n, " %s %u-%u", f.tag,
                        static_cast<unsigned>(f.lo), static_cast<unsigned>(f.hi));
        }
        any = true;
      }
      if (rule.flags & (1u << 6)) {
        n += snprintf(line + n, sizeof(line) - n, " win %u%%",
                      static_cast<unsigned>(rule.win_ratio_min));
        any = true;
      }
      char online_requirement[40];
      if (format_link_evolution_requirement(online_requirement, sizeof(online_requirement), rule)) {
        n += snprintf(line + n, sizeof(line) - n, "%s", online_requirement);
        any = true;
      }
      if (format_slot_evolution_requirement(online_requirement, sizeof(online_requirement), rule)) {
        n += snprintf(line + n, sizeof(line) - n, "%s", online_requirement);
        any = true;
      }
      if (!any) snprintf(line + n, sizeof(line) - n, " (no extra conditions)");
      console_add(line);
      ++shown;
    }
    if (shown == 0) console_add("no solo edges from this form");
    if (jogress_edge) console_add("Jogress: Partner menu only");
    {
      const auto gate = digiadv::gate_info(state.stage);
      char duration[12];
      format_duration_label(duration, sizeof(duration), gate.seconds);
      console_addf("gate %s prof%u train%u", duration,
                   static_cast<unsigned>(gate.proficiency),
                   static_cast<unsigned>(gate.trainings));
    }
    console_add("natures: named, no known effect");
    return;
  }
  console_add("help 2 3 4 5 6 evo");
}

bool console_parse_bounded(const char* arg, long minimum, long maximum, long& value) {
  if (arg == nullptr || *arg == '\0') return false;
  char* end = nullptr;
  const long parsed = strtol(arg, &end, 10);
  if (end == arg || parsed < minimum || parsed > maximum) return false;
  while (*end == ' ') ++end;
  if (*end != '\0') return false;
  value = parsed;
  return true;
}

void console_restore() {
  state.hp = 100;
  state.energy = 100;
  state.hunger_hearts = 100;
  state.strength_hearts = 4;
  state.bond = 100;
  state.stress = 0;
  state.stress_acc_ms = 0;
  state.injured = false;
  state.injury_condition_awarded = false;
  state.injured_ms = 0;
  state.starving_ms = 0;
  state.hunger_timer_ms = 0;
  state.strength_timer_ms = 0;
  state.hunger_call = false;
  state.strength_call = false;
  state.hunger_call_ms = 0;
  state.strength_call_ms = 0;
  state.skill_charges = digiadv::skill_charges_max(state.stage);
  save_pets();
  console_add("fully restored");
}

void console_set_dp(const char* arg, bool add) {
  long amount = 0;
  if (!console_parse_bounded(arg, 0, 999, amount)) {
    console_add(add ? "dp add <0..999>" : "dp <0..999>");
    return;
  }
  const long result = add
      ? (static_cast<long>(state.dp) + amount > 999 ? 999
                                                    : static_cast<long>(state.dp) + amount)
      : amount;
  state.dp = static_cast<std::uint16_t>(result);
  save_pets();
  console_addf("dp=%ld", result);
}

void console_set_overfeed(const char* arg) {
  long value = 0;
  if (!console_parse_bounded(arg, 0, 255, value)) {
    console_add("overfeed <0..255>");
    return;
  }
  state.overfeed = static_cast<std::uint8_t>(value);
  save_pets();
  console_addf("overfeed=%ld", value);
}

void console_set_sleep_disturbances(const char* arg) {
  long value = 0;
  if (!console_parse_bounded(arg, 0, 65535, value)) {
    console_add("sleepdist <0..65535>");
    return;
  }
  state.sleep_disturbances = static_cast<std::uint16_t>(value);
  save_pets();
  console_addf("sleepdist=%ld", value);
}

void console_set_injuries(const char* arg) {
  long value = 0;
  if (!console_parse_bounded(arg, 0, 65535, value)) {
    console_add("injuries <0..65535>");
    return;
  }
  state.injuries = static_cast<std::uint16_t>(value);
  save_pets();
  console_addf("injuries=%ld", value);
}

void console_set_condition(const char* arg) {
  long requested = 0;
  if (!console_parse_bounded(arg, 0, 4, requested)) {
    console_add("condition <0..4>");
    return;
  }
  // Condition is derived from mistakes plus earned bonus hearts. Preserve the
  // existing mistake count when possible; reduce it only when needed to reach
  // the explicitly requested debug value.
  if (state.mistakes > static_cast<std::uint32_t>(requested)) {
    state.mistakes = static_cast<std::uint16_t>(requested);
  }
  const std::uint32_t mistake_hearts = state.mistakes > 4 ? 4 : state.mistakes;
  state.condition_bonus = static_cast<std::uint8_t>(
      static_cast<std::uint32_t>(requested) - mistake_hearts);
  save_pets();
  console_addf("condition=%u/4", static_cast<unsigned>(digiadv::condition_hearts(state)));
}

void console_set_effort(const char* arg) {
  long requested = 0;
  if (!console_parse_bounded(arg, 0, 4, requested)) {
    console_add("effort <0..4>");
    return;
  }
  const std::uint32_t total = static_cast<std::uint32_t>(requested) * 10u;
  const std::uint32_t trainings = state.training_actions < total
      ? state.training_actions : total;
  state.training_actions = static_cast<std::uint16_t>(trainings);
  state.battles_for_evolution = total - trainings;
  save_pets();
  console_addf("effort=%u/4", static_cast<unsigned>(digiadv::effort_hearts(state)));
}

void console_reset_ev() {
  constexpr std::size_t kEvResetItem = 7;
  for (std::size_t i = 0; i < 6; ++i) {
    state.ev[i] = 0;
    state.stat_pool[i] = 0;
  }
  state.last_ev_gain = 0;
  // Clear any stocked copy and re-arm the one-time shop entry. This command
  // does not refund DP or roll back battle stats already earned from EV.
  state.items[kEvResetItem] = 0;
  state.ev_reset_item_bought = false;
  // Deliberately NOT clearing this flag: a reset has happened to these stats, and a later
  // "why is my pet so strong" question has to be answerable from the save itself.
  state.ev_reset_item_used = true;
  save_pets();
  console_add("EV cleared; EV Reset available");
}

bool console_command(const char* line) {
  const char* arg = strchr(line, ' ');
  const std::size_t name_len = arg == nullptr ? strlen(line) : static_cast<std::size_t>(arg - line);
  while (arg != nullptr && *arg == ' ') ++arg;
  if (arg != nullptr && *arg == '\0') arg = nullptr;

  auto is = [&](const char* name) {
    return name_len == strlen(name) && strncmp(line, name, name_len) == 0;
  };

  // Destructive commands need the same line again, as the original demands.
  if (g_pending != Pending::None) {
    const bool same = strcmp(line, g_pending_text) == 0;
    const Pending what = g_pending;
    const std::uint16_t id = g_pending_id;
    g_pending = Pending::None;
    if (!same) { console_add("cancelled"); return true; }
    if (what == Pending::Reset) {
      reset_progress();
      console_add("progress reset");
    } else if (what == Pending::SetSpecies && id < species_total()) {
      digiadv::set_species(state, digiadv::kSpeciesCatalog[id].name);
      console_addf("set %s", state.species != nullptr ? state.species : "-");
      save_pets();
    } else if (what == Pending::SetStage) {
      state.stage = static_cast<std::uint8_t>(id);
      // A jump straight to Child or above brings half a Mood bar with it, the same way
      // a normal evolution does; otherwise the debug pet sat at Mood 0 and the gate
      // looked permanently shut.
      if (state.stage >= digiadv::kMoodGateFromStage &&
          state.bond < digiadv::kMoodCarryAfterEvolution) {
        state.bond = digiadv::kMoodCarryAfterEvolution;
        state.bond_decay_ms = 0;
      }
      console_addf("stage %u mood %u", static_cast<unsigned>(state.stage),
                   static_cast<unsigned>(state.bond));
    } else if (what == Pending::Hatch && id < digiadv::egg_count()) {
      const char* egg = digiadv::egg_name_at(id);
      if (digiadv::choose_egg(state, egg)) {
        digiadv::tick_hatch(state, 60000, digiadv::egg_hatch_target(egg));
        console_addf("hatched %s", state.species != nullptr ? state.species : "-");
        save_pets();
      } else {
        console_add("hatch failed");
      }
    }
    return true;
  }

  if (is("help")) { console_help(arg); return true; }
  if (is("restore")) {
    if (arg != nullptr) { console_add("restore"); return true; }
    console_restore();
    return true;
  }
  if (is("statsrebuild")) {
    // Bring a pet back to "stage base + what the pools paid for". Two-step, because it
    // throws away any stat the pools cannot explain and there is no undo.
    static bool armed = false;
    if (arg == nullptr || strcmp(arg, "confirm") != 0) {
      armed = true;
      console_add("statsrebuild confirm");
      return true;
    }
    if (!armed) {
      console_add("statsrebuild first");
      return true;
    }
    armed = false;
    const digiadv::BattleForm* form =
        state.species != nullptr ? digiadv::battle_form_by_name(state.species) : nullptr;
    if (form == nullptr) {
      console_add("no battle form");
      return true;
    }
    const unsigned power = form->power;
    const unsigned base[6] = {power / 2 + 1, power / 4, power / 5,
                              power / 5, power / 6, power / 8};
    for (int i = 0; i < 6; ++i) {
      const unsigned before = state.battle_stat[i];
      const unsigned after = base[i] + digiadv::stat_gain_for_pool(state.stat_pool[i]);
      const unsigned capped = after > 255u ? 255u : after;
      state.battle_stat[i] = static_cast<std::uint8_t>(capped);
      console_addf("stat %d: %u -> %u", i, before, capped);
      log_event("statsrebuild stat %d: %u -> %u (base %u pool %u)", i, before, capped,
                base[i], static_cast<unsigned>(state.stat_pool[i]));
    }
    save_pets();
    return true;
  }
  if (is("ev")) {
    if (arg != nullptr && strcmp(arg, "reset") == 0) console_reset_ev();
    else console_add("ev reset");
    return true;
  }
  // Hidden QA overrides: expose all egg/species records for a visual pass without
  // changing the profile's actual unlock bits. `test restore` always removes them.
  if (is("test")) {
    if (arg != nullptr && strcmp(arg, "eggs") == 0) {
      g_test_all_eggs = true;
      state.screen = LocalScreen::EggSelect;
      state.cursor = 0;
      console_add("TEST: all eggs visible; test restore to revert");
    } else if (arg != nullptr && strcmp(arg, "catalog") == 0) {
      g_test_all_species = true;
      ++g_seen_species_generation;
      state.screen = LocalScreen::Catalog;
      state.catalog_cursor = 0;
      console_add("TEST: full catalog visible; test restore to revert");
    } else if (arg != nullptr && strcmp(arg, "restore") == 0) {
      g_test_all_eggs = false;
      g_test_all_species = false;
      ++g_seen_species_generation;
      if (state.screen == LocalScreen::Reference) state.screen = g_ref_origin;
      console_add("TEST: profile unlocks restored");
    } else {
      console_add("test eggs | test catalog | test restore");
    }
    return true;
  }
  if (is("debug")) {
    if (arg != nullptr && strcmp(arg, "on") == 0) g_debug = true;
    else if (arg != nullptr && strcmp(arg, "off") == 0) g_debug = false;
    console_addf("debug %s (not saved)", g_debug ? "on" : "off");
    return true;
  }
  if (is("mon")) {
    if (arg == nullptr) {
      if (partner_active) { switch_pet(); console_add("switched pet"); }
      else console_add("no partner");
      return true;
    }
    if (strcmp(arg, "list") == 0) {
      const std::size_t total = species_total();
      for (int i = 0; i < 5 && g_mon_page < total; ++i, ++g_mon_page) {
        console_addf("%u %s", static_cast<unsigned>(g_mon_page + 1),
                     digiadv::kSpeciesCatalog[g_mon_page].name);
      }
      if (g_mon_page >= total) { g_mon_page = 0; console_add("end of list"); }
      return true;
    }
    const long id = strtol(arg, nullptr, 10);
    if (id < 1 || static_cast<std::size_t>(id) > species_total()) {
      console_add("mon <1..N> or mon list");
      return true;
    }
    g_pending_id = static_cast<std::uint16_t>(id - 1);
    snprintf(g_pending_text, sizeof(g_pending_text), "mon %ld", id);
    g_pending = Pending::SetSpecies;
    console_addf("type again: %s", g_pending_text);
    return true;
  }
  if (is("egg")) {
    const std::size_t total = digiadv::egg_count();
    if (arg == nullptr || strcmp(arg, "list") == 0) {
      for (int i = 0; i < 5 && g_egg_page < total; ++i, ++g_egg_page) {
        console_addf("%u %s", static_cast<unsigned>(g_egg_page + 1),
                     digiadv::egg_name_at(g_egg_page));
      }
      if (g_egg_page >= total) { g_egg_page = 0; console_add("end of list"); }
      return true;
    }
    const long id = strtol(arg, nullptr, 10);
    if (id < 1 || static_cast<std::size_t>(id) > total) {
      console_add("egg <1..15> or egg list");
      return true;
    }
    g_pending_id = static_cast<std::uint16_t>(id - 1);
    snprintf(g_pending_text, sizeof(g_pending_text), "egg %ld", id);
    g_pending = Pending::Hatch;
    console_addf("type again: %s", g_pending_text);
    return true;
  }
  if (is("evolve")) {
    if (state.stage == 0) {
      // On an egg, fast-forward the hatch clock instead of asking evolution rules
      // for a branch (Digitama has no evolution edge until it hatches).
      const char* hatch = digiadv::egg_hatch_target(state.species);
      if (hatch == nullptr) {
        console_add("choose an egg first");
      } else if (digiadv::tick_hatch(state, digiadv::HatchConfig{}.hatch_ms, hatch)) {
        console_addf("hatched %s", state.species != nullptr ? state.species : "-");
        save_pets();
      } else {
        console_add("hatch target unavailable");
      }
      return true;
    }
    // Fulfil the stage's own gate and let the model decide the branch, so this is a
    // fast-forward, not a bypass of the rules.
    const digiadv::GateInfo gate = digiadv::gate_info(state.stage);
    state.stage_timer_ms = gate.seconds * 1000u;
    if (state.proficiency < gate.proficiency) state.proficiency = gate.proficiency;
    if (state.training_actions < gate.trainings) state.training_actions = gate.trainings;
    if (gate.mistake_cap < 0xFFFF && state.mistakes > gate.mistake_cap) {
      state.mistakes = gate.mistake_cap;
    }
    const std::uint8_t before = state.stage;
    digiadv::tick_evolution(state, 0);
    if (state.stage != before) {
      console_addf("evolved %u>%u %s", static_cast<unsigned>(before),
                   static_cast<unsigned>(state.stage),
                   state.species != nullptr ? state.species : "-");
      save_pets();
    } else {
      console_add("no branch available");
    }
    return true;
  }
  if (is("anim")) {
    // Replays the evolution screen for the current form — the tool for comparing our
    // version against the original's on the device itself.
    g_evo.active = true;
    g_evo.start_ms = millis();
    snprintf(g_evo.from, sizeof(g_evo.from), "%s", state.species != nullptr ? state.species : "");
    snprintf(g_evo.to, sizeof(g_evo.to), "%s", state.species != nullptr ? state.species : "");
    g_evo.to_stage = state.stage;
    console_add("playing");
    return true;
  }
  if (is("train")) {
    const long mode = arg != nullptr ? strtol(arg, nullptr, 10) : 0;
    if (mode < 1 || mode > 6) { console_add("train <1..6>"); return true; }
    state.training_mode = static_cast<digiadv::TrainingMode>(mode - 1);
    digiadv::training_begin(state);
    if (state.training_blocked || state.training_finished) {
      if (state.energy == 0)
        console_add("blocked (out of stamina)");
      else
        console_add("training unavailable");
    } else {
      save_pets();
      console_addf("mode %ld started", mode);
    }
    return true;
  }
  if (is("battle")) {
    // battle_forced_enemy is a borrowed pointer, so the name is copied into a static
    // buffer that outlives the console line.
    static char forced[28];
    if (arg != nullptr) {
      snprintf(forced, sizeof(forced), "%s", arg);
      state.battle_forced_enemy = forced;
    } else {
      state.battle_forced_enemy = nullptr;
    }
    digiadv::battle_action(state);
    console_addf("battle %s", state.battle_active ? state.battle_enemy_name : "refused");
    return true;
  }
  if (is("feed")) {
    if (state.item_count == 0) state.item_count = 5;
    digiadv::feed(state);
    console_addf("fed, hunger %u", state.hunger_hearts);
    return true;
  }
  if (is("med")) {
    const bool ok = digiadv::use_item(state, 3);
    console_add(ok ? "medicine used" : "no medicine");
    return true;
  }
  if (is("care")) {
    // Hunger is 0..100 since save version 15; four was the old 0..4 heart scale and
    // left the pet one step from starving every time this command ran.
    state.hunger_hearts = 100;
    state.strength_hearts = 4;
    state.energy = 100;
    state.bond = 100;
    state.hunger_call = false;
    state.strength_call = false;
    console_add("hearts filled");
    return true;
  }
  if (is("sleep")) {
    digiadv::toggle_sleep(state);
    console_addf("%s", state.sleeping ? "asleep" : "awake");
    return true;
  }
  if (is("partner")) {
    console_addf("slot2 %s", partner_active ? "set" : "none");
    if (partner_active) {
      // Name, stage, the form's own power and the trained stats in one place: a report
      // like "slot one is much stronger" is answerable from a single line per pet.
      // Two lines per pet, because the console is about forty columns wide and a single
      // line was being cut off precisely where the numbers are. Each stat reads
      // value(+gain,pool); `!` marks a stat whose banked gain is larger than its own pool
      // could ever have paid for — the signature of a pool that was zeroed at some point
      // while the earned stats stayed.
      const auto describe = [](const char* tag, const digiadv::LocalState& pet) {
        const digiadv::BattleForm* form =
            pet.species != nullptr ? digiadv::battle_form_by_name(pet.species) : nullptr;
        const unsigned power = form != nullptr ? form->power : 0u;
        const unsigned base[6] = {power / 2 + 1, power / 4, power / 5,
                                  power / 5, power / 6, power / 8};
        char head[48];
        snprintf(head, sizeof(head), "%s %s s%u p%u T%u/%u%s", tag,
                 pet.species != nullptr ? pet.species : "-",
                 static_cast<unsigned>(pet.stage), power,
                 static_cast<unsigned>(pet.lifetime_training_actions),
                 static_cast<unsigned>(pet.training_actions),
                 pet.ev_reset_item_used ? " R" : "");
        console_add(head);
        char stats[56];
        int written = 0;
        const char* labels[6] = {"L", "A", "D", "rA", "rD", "S"};
        for (int i = 0; i < 6; ++i) {
          const unsigned gain = pet.battle_stat[i] > base[i] ? pet.battle_stat[i] - base[i] : 0u;
          // A session adds at most five to a pool and never more than five to the stat,
          // so a gain beyond the pool plus a small allowance cannot come from training.
          const bool suspicious = gain > static_cast<unsigned>(pet.stat_pool[i]) + 5u;
          written += snprintf(stats + written, sizeof(stats) - static_cast<std::size_t>(written),
                              "%s%s%u(+%u,%u)%s", i ? " " : "", labels[i],
                              static_cast<unsigned>(pet.battle_stat[i]), gain,
                              static_cast<unsigned>(pet.stat_pool[i]), suspicious ? "!" : "");
          if (written >= static_cast<int>(sizeof(stats)) - 12) break;
        }
        console_add(stats);
      };
      describe("P1", state);
      describe("P2", partner);
    }
    return true;
  }
  if (is("jogress")) {
    const digiadv::JogressRule* rule = available_jogress();
    if (rule == nullptr) { console_add("no rule for this pair"); return true; }
    console_addf("-> %s", rule->to);
    console_addf("kind %u", static_cast<unsigned>(rule->kind));
    return true;
  }
  if (is("mode")) {
    if (!digiadv::has_mode_change(state.species)) { console_add("no mode change"); return true; }
    const bool ok = digiadv::apply_mode_change(state, state.species, digiadv::kModeChanges,
                                               digiadv::mode_change_count());
    console_addf("mode %s", ok ? "applied" : "failed");
    return true;
  }
  if (is("dp")) {
    if (arg != nullptr && strncmp(arg, "add ", 4) == 0) {
      console_set_dp(arg + 4, true);
    } else {
      console_set_dp(arg, false);
    }
    return true;
  }
  if (is("dpadd")) { console_set_dp(arg, true); return true; }
  if (is("overfeed")) { console_set_overfeed(arg); return true; }
  if (is("sleepdist")) { console_set_sleep_disturbances(arg); return true; }
  if (is("injuries")) { console_set_injuries(arg); return true; }
  if (is("condition")) { console_set_condition(arg); return true; }
  if (is("effort")) { console_set_effort(arg); return true; }
  if (is("stress") || is("mistakes")) {
    const long value = arg != nullptr ? strtol(arg, nullptr, 10) : -1;
    if (value < 0 || value > 999) { console_add("value 0..999"); return true; }
    if (is("stress")) state.stress = static_cast<std::uint32_t>(value);
    else state.mistakes = static_cast<std::uint16_t>(value);
    console_addf("%s=%ld", is("stress") ? "stress" : "mistakes", value);
    return true;
  }
  if (is("species")) {
    if (arg == nullptr || !digiadv::set_species(state, arg)) { console_add("unknown species"); return true; }
    console_addf("species %s", state.species != nullptr ? state.species : "-");
    return true;
  }
  if (is("stage")) {
    const long value = arg != nullptr ? strtol(arg, nullptr, 10) : -1;
    if (value < 0 || value > 6) { console_add("stage 0..6"); return true; }
    g_pending_id = static_cast<std::uint16_t>(value);
    snprintf(g_pending_text, sizeof(g_pending_text), "stage %ld", value);
    g_pending = Pending::SetStage;
    console_addf("type again: %s", g_pending_text);
    return true;
  }
  if (is("bg")) {
    if (arg == nullptr || strcmp(arg, "list") == 0) {
      for (int i = 0; i < kBgCount; i += 2) {
        if (i + 1 < kBgCount) console_addf("%u %s | %u %s", static_cast<unsigned>(i),
                                           bg_name(i), static_cast<unsigned>(i + 1),
                                           bg_name(i + 1));
        else console_addf("%u %s", static_cast<unsigned>(i), bg_name(i));
      }
      console_addf("now: %s", bg_name(g_bg_index));
      return true;
    }
    int index = -1;
    char* end = nullptr;
    const long numeric = strtol(arg, &end, 10);
    if (end != arg && *end == '\0' && numeric >= 0 && numeric < kBgCount) {
      index = static_cast<int>(numeric);
    } else {
      for (int i = 0; i < kBgCount; ++i) {
        if (strcasecmp(arg, bd::kScenes[i].slug) == 0 ||
            strcasecmp(arg, bd::kScenes[i].name) == 0) index = i;
      }
    }
    if (index < 0) { console_add("bg <number|name> | bg list"); return true; }
    g_bg_index = static_cast<std::uint8_t>(index);
    console_add(bg_load(g_bg_index, bg_night()) ? "loaded"
                                                                       : "missing on card");
    save_settings();
    return true;
  }
  if (is("sprite")) {
    if (arg == nullptr) { console_add("sprite <name>"); return true; }
    const bool ok = digiadv_sd::load_frame(arg, 0, g_sd_sprite);
    console_addf("sprite %s %s", arg, ok ? "ok" : "missing");
    return true;
  }
  if (is("ref")) {
    if (arg == nullptr) { console_add("ref <name>"); return true; }
    const bool ok = open_reference(arg);
    console_addf("sheet %s %s", arg, ok ? (sprite.sd_available ? "loaded" : "built-in") : "failed");
    return true;
  }
  if (is("clock")) {
    const long hour = arg != nullptr ? strtol(arg, nullptr, 10) : -1;
    if (hour < 0 || hour > 23) { console_add("clock 0..23"); return true; }
    state.clock_seconds = static_cast<std::uint32_t>(hour) * 3600u;
    state.clock_remainder_ms = 0;
    console_addf("clock %02ld:00", hour);
    return true;
  }
  if (is("sd")) {
    // A real self-test, because "pictures do not load" has four different causes and
    // guessing between them on the device is what wastes an evening.
    console_addf("card %s @%dMHz", sprite.sd_available ? "ok" : "absent", g_sd_mhz);
    if (!sprite.sd_available) {
      console_add("no card: FAT16/FAT32 only");
      console_add("(exFAT cards will not mount)");
      return true;
    }
    int bins = 0;
    char first[28] = {0};
    File dir = SD.open("/DigiADV/sprites");
    if (!dir) {
      console_add("missing /DigiADV/sprites");
    } else {
      for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        const char* name = entry.name();
        const std::size_t len = name ? strlen(name) : 0;
        if (len > 4 && strcmp(name + len - 4, ".bin") == 0) {
          if (bins == 0 && name) snprintf(first, sizeof(first), "%s", name);
          ++bins;
        }
      }
      dir.close();
      console_addf("%d .bin files", bins);
      if (bins > 0) console_addf("first %s", first);
    }
    console_addf("bg %s  sk %u/%u", g_bg_loaded ? "ok" : "missing",
                 state.skill_charges, digiadv::skill_charges_max(state.stage));
    if (state.species != nullptr) {
      const bool ok = digiadv_sd::load_frame(state.species, 0, g_sd_sprite);
      console_addf("load %s: %s", state.species, ok ? "ok" : "fail");
    }
    return true;
  }
  if (is("save")) { save_pets(); console_add("saved"); return true; }
  if (is("saveinfo")) {
    console_addf("slot %u  %u bytes  v%u", static_cast<unsigned>(active_slot + 1),
                 static_cast<unsigned>(digiadv::kSaveSize),
                 static_cast<unsigned>(digiadv::kSaveVersion));
    console_addf("partner %s", partner_active ? "set" : "none");
    return true;
  }
  if (is("record")) {
    const std::uint32_t age = state.clock_seconds > state.hatched_clock_seconds
                                  ? state.clock_seconds - state.hatched_clock_seconds : 0;
    console_addf("age %u d %u h", age / 86400u, (age / 3600u) % 24u);
    console_addf("stage %u %s", static_cast<unsigned>(state.stage),
                 state.species != nullptr ? state.species : "-");
    console_addf("mistakes %u", state.mistakes);
    console_addf("battles %u wins %u", state.battles, state.wins);
    return true;
  }
  if (is("health")) {
    console_addf("hunger %u strength %u", state.hunger_hearts, state.strength_hearts);
    console_addf("energy %u stress %u", state.energy, state.stress);
    console_addf("injured %d sleeping %d", state.injured ? 1 : 0, state.sleeping ? 1 : 0);
    console_addf("dp %u", state.dp);
    console_addf("skill %u/%u", state.skill_charges, digiadv::skill_charges_max(state.stage));
    return true;
  }
  if (is("status")) {
    console_addf("stage %u %s", static_cast<unsigned>(state.stage),
                 state.species != nullptr ? state.species : "-");
    console_addf("hunger %u strength %u energy %u", state.hunger_hearts,
                 state.strength_hearts, state.energy);
    console_addf("dp %u", state.dp);
    console_addf("stress %u mistakes %u train %u", state.stress, state.mistakes,
                 state.training_actions);
    console_addf("clock %02u:%02u %s", static_cast<unsigned>((state.clock_seconds / 3600u) % 24u),
                 static_cast<unsigned>((state.clock_seconds / 60u) % 60u),
                 state.sleeping ? "asleep" : "awake");
    return true;
  }
  if (is("reset")) {
    snprintf(g_pending_text, sizeof(g_pending_text), "reset");
    g_pending = Pending::Reset;
    console_add("type again: reset");
    return true;
  }
  if (is("version")) { console_addf("digiadv-0.1 %s", board_name()); return true; }
  if (is("clear")) { g_console_used = 0; return true; }
  if (is("close")) { g_console_open = false; return true; }
  console_add("unknown, try help");
  return true;
}

void console_key(int k) {
  if (k == 27) { g_console_open = false; return; }
  if (k == '\n' || k == ' ') {
    if (k == ' ') {                              // space is a character, not Enter
      if (g_console_len < kConsoleCols) g_console_input[g_console_len++] = ' ';
      g_console_input[g_console_len] = '\0';
      return;
    }
    g_console_input[g_console_len] = '\0';
    console_addf("> %s", g_console_input);
    if (g_console_len > 0) console_command(g_console_input);
    g_console_len = 0;
    g_console_input[0] = '\0';
    return;
  }
  if (k == 8 || k == 127) {
    if (g_console_len > 0) g_console_input[--g_console_len] = '\0';
    return;
  }
  if (k >= 32 && k < 127 && g_console_len < kConsoleCols) {
    g_console_input[g_console_len++] = static_cast<char>(k);
    g_console_input[g_console_len] = '\0';
  }
}

void console_draw() {
  ui.fillScreen(TFT_BLACK);
  text(4, 2, "CONSOLE", CYAN);
  text_right(232, 2, "Tab closes", DIM);
  ui.drawFastHLine(4, 14, 232, DIM);
  for (int i = 0; i < g_console_used; ++i) {
    text(4, 18 + i * 12, g_console_log[i], PALE);
  }
  char line[kConsoleCols + 5];   // "> " + input + caret + NUL
  const bool caret = (millis() / 400u) % 2u == 0;
  snprintf(line, sizeof(line), "> %s%s", g_console_input, caret ? "_" : " ");
  text(4, 116, line, YELLOW);
}

// Browsable species list: six rows, the cursor visible, Enter opens the sheet. This
// function was lost when a slice removed a neighbouring screen; it is restored here.
void registry() {
  const std::size_t total = digiadv::species_count();
  if (total == 0) return;
  char count[24];
  snprintf(count, sizeof(count), "%u/%u", static_cast<unsigned>(state.catalog_cursor + 1),
           static_cast<unsigned>(total));
  top("DIGIMON REGISTRY", count);
  constexpr std::size_t kRows = 6;
  std::size_t first = 0;
  if (state.catalog_cursor >= kRows) first = state.catalog_cursor - kRows + 1;
  for (std::size_t row = 0; row < kRows && first + row < total; ++row) {
    const std::size_t index = first + row;
    const int y = 22 + static_cast<int>(row) * 15;
    const bool selected = index == state.catalog_cursor;
    if (selected) frame(4, y - 2, 232, 14, GREEN);
    // Met in battle but never raised: listed by name, dimmed, and its evolution
    // data stays locked until the player raises it.
    const bool owned = species_is_discovered(digiadv::kSpeciesCatalog[index].name);
    const bool met = owned || species_is_met(digiadv::kSpeciesCatalog[index].name);
    const char* row_name = met ? digiadv::kSpeciesCatalog[index].name : "???";
    textf(10, y, selected ? YELLOW : (owned ? PALE : DIM), "%s", row_name);
    // Roman numerals, not the raw index: the column is the evolution stage, and a
    // bare "3" in the corner read as a counter.
    char stage[8];
    if (std::strcmp(row_name, "???") == 0) {
      snprintf(stage, sizeof(stage), "?");
    } else {
      static const char* const kRoman[] = {"?", "I", "II", "III", "IV", "V", "VI", "VII"};
      const unsigned st = digiadv::kSpeciesCatalog[index].stage;
      snprintf(stage, sizeof(stage), "%s", st < sizeof(kRoman) / sizeof(kRoman[0]) ? kRoman[st] : "?");
    }
    text_right(230, y, stage, selected ? YELLOW : DIM);
  }
  footer("arrows browse  Enter details  Esc back");
}

void draw() {
  if (g_display_off) {
    if (!adv_indication_active()) return;
    ui.fillScreen(TFT_BLACK);
    ui.pushSprite(0, 0);
    return;
  }
  if (millis() < g_unlock_notice_until) {
    ui.fillScreen(TFT_BLACK);
    text_center(120, 42, g_keys_locked ? "KEYS LOCKED" : "KEYS UNLOCKED", YELLOW);
    text_center(120, 62, g_keys_locked ? "CTRL+L TO UNLOCK" : "CTRL+L TO LOCK", PALE);
    ui.pushSprite(0, 0);
    return;
  }
  if (g_console_open) { console_draw(); ui.pushSprite(0, 0); return; }
  tick_list_repeat();
  if (g_evo.active && g_evo.started) { evo_screen(); ui.pushSprite(0, 0); return; }
  update_egg_unlocks();
  if (g_egg_notice_mask != 0) {
    egg_unlock_screen();
    ui.pushSprite(0, 0);
    return;
  }
  const std::uint32_t frame_start_us = micros();
  switch (state.screen) { case LocalScreen::Home: home(); break; case LocalScreen::Care: care(); break; case LocalScreen::StatusPage: status(); break; case LocalScreen::TrainingMenu: training_menu(); break; case LocalScreen::TrainingGame: training_game(); break; case LocalScreen::BattleMenu: battle_menu(); break; case LocalScreen::BattleGame: battle_game(); break; case LocalScreen::Bag: bag(false); break; case LocalScreen::Shop: bag(true); break; case LocalScreen::Wifi: wifi(); break; case LocalScreen::Settings: settings(); break; case LocalScreen::Registry: registry(); break; case LocalScreen::Catalog: catalog(); break; case LocalScreen::Reference: reference(); break; case LocalScreen::Help: help_screen(); break; case LocalScreen::Link: link_draw(); break; case LocalScreen::EggSelect: egg_select(); break; case LocalScreen::Partner: partner_screen(); break; case LocalScreen::Library: library_menu(); break; case LocalScreen::Guide: guide_screen(); break; case LocalScreen::Backdrops: backdrops_screen(); break; } ui.pushSprite(0, 0); g_frame_us_sum += micros() - frame_start_us; if (++g_frame_count >= 100) { const std::uint32_t now = millis(); if (g_frame_log_ms == 0 || now - g_frame_log_ms >= 60000u) { g_frame_log_ms = now == 0 ? 1u : now; const std::uint32_t avg = g_frame_us_sum / g_frame_count; ESP_LOGI("digiadv", "frame avg %u us over %u draws (%u fps)", static_cast<unsigned>(avg), static_cast<unsigned>(g_frame_count), static_cast<unsigned>(avg ? 1000000ull / avg : 0)); } g_frame_us_sum = 0; g_frame_count = 0; } }

// Waking a sleeping pet is a sleep disturbance, and the original counts it
// separately from care mistakes. It applies to feeding, training and battling.
// --- link battles ----------------------------------------------------------
//
// Two ways to fight another person, one protocol (reconstructed/digiadv_link.h):
// ESP-NOW for the device in the same room, a relay for a fight at a distance.
// Only the transport differs; the battle itself is identical.
//
// Keys: the online battle uses the same three numbered commands as local combat.
// Normal attacks use a private deterministic combo counter, so no rank selector is
// exposed on the screen.

constexpr std::uint8_t kLinkChannel = 1;
constexpr std::uint32_t kLinkPeriodMs = 50;

struct LinkNetConfig {
  char ssid[33] = {0};
  char password[64] = {0};
  char relay[24] = {0};      // dotted quad, with an optional :port
  std::uint16_t relay_port = 50051;
  // Shared secret the relay demands before it introduces two players. Stored in
  // NVS like the Wi-Fi password and never drawn in clear.
  char token[33] = {0};
};

LinkNetConfig g_net;

struct LinkTransportImpl : digiadv::LinkTransport {
  bool local = true;
  bool tcp_server = false;
  bool send(const std::uint8_t* data, std::size_t len) override {
    return local ? cardputer_test::espnow_send(data, len)
                 : cardputer_test::tcp_send(data, len);
  }
  std::size_t poll(std::uint8_t* out, std::size_t cap) override {
    return local ? cardputer_test::espnow_poll(out, cap)
                 : cardputer_test::tcp_poll(out, cap);
  }
  bool connected() const override {
    if (local) return true;
    if (!cardputer_test::wifi_joined()) return false;
    return tcp_server ? (cardputer_test::tcp_listening() || cardputer_test::tcp_connected())
                      : cardputer_test::tcp_connected();
  }
};

struct LinkUi {
  int phase = 0;          // 0 menu, 1 waiting, 2 fight, 3 result, 4 typing, 5 setup, 6 scan, 7 AP list
  int cursor = 0;
  int setup_cursor = 0;
  int field = 0;          // which text field is being edited
  int field_return_phase = 0;
  bool connect_after_field = false;
  bool local = true;
  bool lan = false;
  bool host = true;
  digiadv::LinkSession session;
  LinkTransportImpl transport;
  bool applied = false;   // the result has been written to the pet
  bool energy_charged = false;
  std::uint32_t last_tick_ms = 0;
  char buffer[64] = {0};
  int buffer_len = 0;
  char message[40] = {0};
} link_ui;

constexpr std::size_t kLinkScanCapacity = 16;
cardputer_test::WifiAccessPoint g_link_scan[kLinkScanCapacity]{};
std::size_t g_link_scan_count = 0;

struct LinkBattleVisual {
  std::uint16_t shown_exchanges = 0;
  std::uint32_t exchange_started_ms = 0;
  std::uint16_t host_hp_before = 0;
  std::uint16_t guest_hp_before = 0;
  std::uint16_t host_damage = 0;
  std::uint16_t guest_damage = 0;
  bool host_missed = false;
  bool guest_missed = false;
  std::uint32_t action_deadline_ms = 0;
  bool animating = false;
  bool guest_action_skipped = false;
  digiadv::BattleCommand host_action = digiadv::BattleCommand::Melee;
  digiadv::BattleCommand guest_action = digiadv::BattleCommand::Melee;
} link_battle_visual;

void link_load_config() {
  Preferences prefs;
  if (!prefs.begin("linkcfg", true)) return;
  prefs.getString("ssid", g_net.ssid, sizeof(g_net.ssid));
  prefs.getString("pass", g_net.password, sizeof(g_net.password));
  prefs.getString("relay", g_net.relay, sizeof(g_net.relay));
  prefs.getString("token", g_net.token, sizeof(g_net.token));
  g_net.relay_port = static_cast<std::uint16_t>(prefs.getUShort("port", 50051));
  prefs.end();
}

void link_save_config() {
  Preferences prefs;
  if (!prefs.begin("linkcfg", false)) return;
  prefs.putString("ssid", g_net.ssid);
  prefs.putString("pass", g_net.password);
  prefs.putString("relay", g_net.relay);
  prefs.putString("token", g_net.token);
  prefs.putUShort("port", g_net.relay_port);
  prefs.end();
}

// "10.0.0.5" or "10.0.0.5:50051" -> address and port.
bool link_parse_relay(const char* text, char* ip, std::size_t cap, std::uint16_t* port) {
  if (text == nullptr || text[0] == '\0') return false;
  int dots = 0;
  std::size_t i = 0;
  for (; text[i] != '\0' && text[i] != ':' && i + 1 < cap; ++i) {
    if (text[i] == '.') ++dots;
    ip[i] = text[i];
  }
  ip[i] = '\0';
  if (dots != 3) return false;
  *port = 50051;
  if (text[i] == ':') *port = static_cast<std::uint16_t>(atoi(text + i + 1));
  return *port != 0;
}

const char* link_field_name(int field) {
  switch (field) {
    case 0: return "SSID";
    case 1: return "PASSWORD";
    case 2: return "RELAY IP";
    default: return "TOKEN";
  }
}

const char* link_field_value(int field) {
  switch (field) {
    case 0: return g_net.ssid;
    case 1: return g_net.password;
    case 2: return g_net.relay;
    default: return g_net.token;
  }
}

void link_open_field(int field, int return_phase = 0, bool connect_after_save = false) {
  link_ui.field = field;
  link_ui.field_return_phase = return_phase;
  link_ui.connect_after_field = connect_after_save;
  link_ui.phase = 4;
  const char* value = link_field_value(field);
  link_ui.buffer_len = 0;
  for (int i = 0; value[i] != '\0' && i < static_cast<int>(sizeof(link_ui.buffer)) - 1; ++i) {
    link_ui.buffer[i] = value[i];
    link_ui.buffer_len = i + 1;
  }
  link_ui.buffer[link_ui.buffer_len] = '\0';
}

bool link_connect_configured_wifi() {
  if (g_net.ssid[0] == '\0') {
    link_ui.phase = 5;
    snprintf(link_ui.message, sizeof(link_ui.message), "set SSID first");
    return false;
  }
  link_ui.phase = 5;
  snprintf(link_ui.message, sizeof(link_ui.message), "connecting to Wi-Fi...");
  draw();
  const bool connected = cardputer_test::wifi_join(
      g_net.ssid, g_net.password, 15000);
  if (connected) {
    snprintf(link_ui.message, sizeof(link_ui.message), "Wi-Fi connected");
    link_save_config();
  } else {
    snprintf(link_ui.message, sizeof(link_ui.message), "join failed; check password");
  }
  return connected;
}

void link_scan_wifi() {
  link_ui.phase = 6;
  link_ui.message[0] = '\0';
  draw();
  g_link_scan_count = 0;
  if (cardputer_test::wifi_scan(g_link_scan, kLinkScanCapacity, &g_link_scan_count)) {
    link_ui.phase = 7;
    link_ui.cursor = 0;
    snprintf(link_ui.message, sizeof(link_ui.message), "%u networks found",
             static_cast<unsigned>(g_link_scan_count));
  } else {
    link_ui.phase = 5;
    snprintf(link_ui.message, sizeof(link_ui.message), "scan failed; try again");
  }
}

void link_connect_selected_ap() {
  if (link_ui.cursor < 0 ||
      static_cast<std::size_t>(link_ui.cursor) >= g_link_scan_count) return;
  const cardputer_test::WifiAccessPoint& ap = g_link_scan[link_ui.cursor];
  snprintf(g_net.ssid, sizeof(g_net.ssid), "%.32s", ap.ssid);
  if (!ap.secured) g_net.password[0] = '\0';
  link_save_config();
  if (ap.secured && g_net.password[0] == '\0') {
    snprintf(link_ui.message, sizeof(link_ui.message), "enter network password");
    link_open_field(1, 7, true);
    return;
  }
  (void)link_connect_configured_wifi();
}

void link_commit_field() {
  switch (link_ui.field) {
    case 0:
      snprintf(g_net.ssid, sizeof(g_net.ssid), "%.32s", link_ui.buffer);
      break;
    case 1:
      snprintf(g_net.password, sizeof(g_net.password), "%.63s", link_ui.buffer);
      break;
    case 2: {
      char ip[24];
      std::uint16_t port = 50051;
      if (link_parse_relay(link_ui.buffer, ip, sizeof(ip), &port)) {
        snprintf(g_net.relay, sizeof(g_net.relay), "%.23s", link_ui.buffer);
        g_net.relay_port = port;
      } else {
        snprintf(link_ui.message, sizeof(link_ui.message), "bad address, need a.b.c.d");
      }
      break;
    }
    default:
      snprintf(g_net.token, sizeof(g_net.token), "%.32s", link_ui.buffer);
      break;
  }
  link_save_config();
  const int return_phase = link_ui.field_return_phase;
  const bool connect_after = link_ui.connect_after_field;
  link_ui.field_return_phase = 0;
  link_ui.connect_after_field = false;
  link_ui.phase = return_phase;
  if (connect_after) (void)link_connect_configured_wifi();
}

void link_shutdown() {
  cardputer_test::espnow_stop();
  cardputer_test::tcp_stop();
  // Wi-Fi is a persistent device connection, not owned by the battle screen.
  // Keep the station associated when leaving the link menu so the Home badge
  // reflects the saved network connection instead of being forced OFF.
  link_ui.transport.local = true;
  link_ui.transport.tcp_server = false;
}

void link_close() {
  link_shutdown();
  link_ui.phase = 0;
  link_ui.message[0] = '\0';
  state.screen = LocalScreen::BattleMenu;
}

// Records the outcome once, the first time the result screen is shown.
void link_apply_result() {
  if (link_ui.applied) return;
  link_ui.applied = true;
  if (link_ui.session.state != digiadv::LinkState::Done) return;

  if (const auto* form = digiadv::battle_form_by_name(state.species)) {
    state.hp = digiadv::battle_hp_to_percent(link_ui.session.result.my_hp_left,
        digiadv::battle_max_hp(*form, state.battle_stat[0]));
  }
  // A finished link battle opens the version slots and counts the battle. Injury
  // follows the same rule as a local fight: the published chances (25% after a win,
  // 50% after a loss) at the owner's half rate, and the injury counts toward the
  // per-form limit exactly like a device battle.
  digiadv::record_link_result(state, link_ui.session.result.won);
  digiadv::record_battle(state, link_ui.session.result.won);
  const digiadv::BattleConfig injury_config;
  digiadv::apply_battle_injury(state, link_ui.session.result.won
                                          ? injury_config.injury_chance_win
                                          : injury_config.injury_chance_loss);
  save_pets();
  log_event("link %s in %u", link_ui.session.result.won ? "win" : "loss",
            static_cast<unsigned>(link_ui.session.result.exchanges));
}

bool link_begin(bool local, bool host, bool lan = false) {
  link_ui.message[0] = '\0';
  if (state.energy == 0) {
    snprintf(link_ui.message, sizeof(link_ui.message), "need 5 energy to fight");
    return false;
  }
  if (state.injured) {
    snprintf(link_ui.message, sizeof(link_ui.message), "injured; use medicine first");
    return false;
  }
  if (state.hp == 0) {
    snprintf(link_ui.message, sizeof(link_ui.message), "HP empty; use HP Potion");
    return false;
  }
  const digiadv::BattleForm* mine = state.species ? digiadv::battle_form_by_name(state.species)
                                                  : nullptr;
  if (mine == nullptr) {
    snprintf(link_ui.message, sizeof(link_ui.message), "no pet");
    return false;
  }
  // Carry the pet's remaining care-screen HP into the species-specific battle scale.
  digiadv::LinkSnapshot snapshot;
  const auto max_hp = digiadv::battle_max_hp(*mine, state.battle_stat[0]);
  const std::uint16_t current_hp = digiadv::battle_hp_from_percent(state.hp, max_hp);
  // What the pet actually fights with: the trained values plus the permanent potion
  // bonuses, the same numbers the local battle loads. They travel to the other device so
  // it can resolve damage and hit chance from the real pet, not from its form.
  std::uint8_t fight_stats[6];
  for (std::size_t i = 0; i < 6; ++i) fight_stats[i] = state.battle_stat[i];
  const auto add_bonus = [&](std::size_t index, std::uint16_t bonus) {
    const unsigned sum = static_cast<unsigned>(fight_stats[index]) + bonus;
    fight_stats[index] = static_cast<std::uint8_t>(sum > 255u ? 255u : sum);
  };
  add_bonus(1, state.perm_attack);
  add_bonus(2, state.perm_defense);
  if (!digiadv::link_snapshot_for(*mine, current_hp, &snapshot, state.battle_stat[0],
                                 fight_stats, state.trait_power)) {
    snprintf(link_ui.message, sizeof(link_ui.message), "%s cannot fight", mine->name);
    return false;
  }

  // The original Cardputer has less headroom than the ADV. Only guard a cold
  // radio start: when Wi-Fi is already connected, reusing it avoids both this
  // false rejection and the allocations of tearing down/reinitializing Wi-Fi.
  const bool reuse_wifi = !local && cardputer_test::wifi_joined();
  constexpr std::uint32_t kLinkMinHeap = 40 * 1024;
  if (!reuse_wifi && static_cast<std::uint32_t>(ESP.getFreeHeap()) < kLinkMinHeap) {
    snprintf(link_ui.message, sizeof(link_ui.message), "not enough free memory");
    return false;
  }

  if (local) {
    if (!cardputer_test::espnow_start(kLinkChannel)) {
      snprintf(link_ui.message, sizeof(link_ui.message), "radio failed");
      return false;
    }
  } else {
    if (g_net.ssid[0] == '\0') {
      snprintf(link_ui.message, sizeof(link_ui.message), "set the Wi-Fi network first");
      return false;
    }
    if (!reuse_wifi && !cardputer_test::wifi_join(g_net.ssid, g_net.password, 15000)) {
      snprintf(link_ui.message, sizeof(link_ui.message), "Wi-Fi join failed");
      return false;
    }
    link_ui.transport.tcp_server = lan && host;
    if (lan && host) {
      if (!cardputer_test::tcp_listen(50051)) {
        snprintf(link_ui.message, sizeof(link_ui.message), "LAN listen failed");
        cardputer_test::wifi_leave();
        return false;
      }
    } else {
      char ip[24];
      std::uint16_t port = 50051;
      if (!link_parse_relay(g_net.relay, ip, sizeof(ip), &port)) {
        snprintf(link_ui.message, sizeof(link_ui.message), "set the peer/relay IP first");
        cardputer_test::wifi_leave();
        return false;
      }
      if (!cardputer_test::tcp_start(ip, port, 5000)) {
        snprintf(link_ui.message, sizeof(link_ui.message), lan ? "host unreachable" : "relay unreachable");
        cardputer_test::wifi_leave();
        return false;
      }
    }
    // Internet relay authentication is consumed by the relay. Direct LAN peers
    // speak the battle protocol directly and do not use this auth preamble.
    if (!lan && g_net.token[0] != '\0') {
      std::uint8_t payload[4];
      const std::uint32_t hash = digiadv::link_token_hash(g_net.token);
      payload[0] = static_cast<std::uint8_t>(hash & 0xFF);
      payload[1] = static_cast<std::uint8_t>((hash >> 8) & 0xFF);
      payload[2] = static_cast<std::uint8_t>((hash >> 16) & 0xFF);
      payload[3] = static_cast<std::uint8_t>((hash >> 24) & 0xFF);
      std::uint8_t frame[digiadv::kLinkMaxFrame];
      const std::size_t len = digiadv::link_encode(frame, sizeof(frame), digiadv::kLinkAuth, 0,
                                                   payload, sizeof(payload));
      if (len == 0 || !cardputer_test::tcp_send(frame, len)) {
        snprintf(link_ui.message, sizeof(link_ui.message), "relay auth failed");
        cardputer_test::tcp_stop();
        cardputer_test::wifi_leave();
        return false;
      }
    }
  }

  link_ui.local = local;
  link_ui.lan = lan;
  link_ui.host = host;
  link_ui.transport.local = local;
  link_ui.transport.tcp_server = !local && lan && host;
  link_ui.applied = false;
  link_ui.energy_charged = false;
  link_ui.phase = 1;
  link_battle_visual = LinkBattleVisual{};
  state.battle_started_below_half_hp = state.hp < 50;
  digiadv::link_start(link_ui.session, host ? digiadv::LinkRole::Host : digiadv::LinkRole::Guest,
                      snapshot, esp_random());
  state.screen = LocalScreen::Link;
  return true;
}

void link_draw() {
  using digiadv::LinkState;
  const digiadv::LinkSession& session = link_ui.session;

  if (link_ui.phase == 0) {
    top_with_slot("LINK BATTLE", cardputer_test::wifi_joined() ? "Wi-Fi ON" : "Wi-Fi OFF",
                  active_slot);
    const char* items[] = {"Host / ad-hoc", "Join / ad-hoc", "Host / LAN",
                           "Join / LAN", "Host / relay", "Join / relay",
                           "Connection settings"};
    for (int i = 0; i < 7; ++i) {
      const int y = 17 + i * 12;
      if (i == link_ui.cursor) frame(6, y - 1, 228, 11, GREEN);
      textf(12, y, i == link_ui.cursor ? YELLOW : PALE, "%d %s", i + 1, items[i]);
    }
    text(12, 104, "1-2 nearby  3-4 LAN  5-6 relay", DIM);
    if (link_ui.message[0]) text(12, 111, link_ui.message, YELLOW);
    footer("W/S select  Enter open  Esc back");
    return;
  }

  if (link_ui.phase == 5) {
    top("CONNECTION SETUP", "Wi-Fi");
    const char* items[] = {"Scan and connect", "Enter SSID manually",
                           "Set Wi-Fi password", "Connect saved network",
                           "Relay IP / port", "Relay shared token"};
    for (int i = 0; i < 6; ++i) {
      const int y = 20 + i * 13;
      if (i == link_ui.setup_cursor) frame(6, y - 1, 228, 11, GREEN);
      textf(12, y, i == link_ui.setup_cursor ? YELLOW : PALE, "%d %s", i + 1, items[i]);
    }
    textf(8, 101, DIM, "SSID: %.28s", g_net.ssid[0] ? g_net.ssid : "not set");
    if (link_ui.message[0]) text(8, 111, link_ui.message, YELLOW);
    footer("W/S select  Enter open  Esc back");
    return;
  }

  if (link_ui.phase == 6) {
    top("WI-FI SCAN", "SCANNING");
    text(12, 48, "Scanning nearby networks...", YELLOW);
    text(12, 66, "This can take a few seconds.", DIM);
    footer("Scanning");
    return;
  }

  if (link_ui.phase == 7) {
    top("WI-FI NETWORKS", "SCAN");
    if (g_link_scan_count == 0) {
      text(12, 45, "No networks found.", YELLOW);
      text(12, 62, "Try scanning again.", DIM);
    }
    const std::size_t first = link_ui.cursor >= 6
        ? static_cast<std::size_t>(link_ui.cursor - 6) : 0;
    for (std::size_t row = 0; row < 7 && first + row < g_link_scan_count; ++row) {
      const std::size_t i = first + row;
      const int y = 20 + static_cast<int>(row) * 13;
      if (static_cast<int>(i) == link_ui.cursor) frame(6, y - 1, 228, 11, GREEN);
      char label[21] = {0};
      for (std::size_t j = 0; j < sizeof(label) - 1 && g_link_scan[i].ssid[j] != '\0'; ++j) {
        const unsigned char ch = static_cast<unsigned char>(g_link_scan[i].ssid[j]);
        label[j] = ch >= 32 && ch <= 126 ? static_cast<char>(ch) : '?';
      }
      const bool selected = g_net.ssid[0] != '\0' &&
                            strcmp(g_net.ssid, g_link_scan[i].ssid) == 0;
      textf(12, y, static_cast<int>(i) == link_ui.cursor ? YELLOW : PALE,
            "%u%s %-20.20s %ddBm %s",
            static_cast<unsigned>(i + 1), selected ? "*" : " ", label,
            static_cast<int>(g_link_scan[i].rssi),
            g_link_scan[i].secured ? "LOCK" : "OPEN");
    }
    if (g_link_scan_count > 7)
      textf(8, 111, DIM, "%u/%u networks", static_cast<unsigned>(link_ui.cursor + 1),
            static_cast<unsigned>(g_link_scan_count));
    else if (link_ui.message[0]) text(8, 111, link_ui.message, DIM);
    footer("W/S select  Enter connect  Esc back");
    return;
  }

  if (link_ui.phase == 4) {
    top("LINK SETUP", link_field_name(link_ui.field));
    const char* hint = link_ui.field == 0 ? "Network name (SSID)" :
        link_ui.field == 1 ? "Password for this network" :
        link_ui.field == 2 ? "Relay/host IP, optional :port" :
                             "Shared token required by relay";
    text(8, 30, hint, DIM);
    frame(8, 46, 224, 16, GREEN);
    // Show the Wi-Fi password while editing so special characters such as @
    // can be checked on-device. Keep the shared relay token masked.
    if (link_ui.field == 3) {
      char masked[34];
      const int shown = link_ui.buffer_len < 33 ? link_ui.buffer_len : 33;
      for (int i = 0; i < shown; ++i) masked[i] = '*';
      masked[shown] = '\0';
      text(12, 50, masked, PALE);
    } else {
      // Keep the end of long fields visible as the cursor advances.
      constexpr int kVisibleChars = 33;
      const int start = link_ui.buffer_len > kVisibleChars
          ? link_ui.buffer_len - kVisibleChars : 0;
      text(12, 50, link_ui.buffer + start, PALE);
    }
    textf(8, 70, DIM, "%d characters", link_ui.buffer_len);
    footer("Enter save  Esc cancel");
    return;
  }

  if (link_ui.phase == 1) {
    top("LINK", link_ui.local ? "AD-HOC" : (link_ui.lan ? "LAN" : "INTERNET"));
    text(8, 26, link_ui.host ? "Hosting, waiting for a peer" : "Looking for a host", YELLOW);
    char detail[40];
    if (link_ui.local) {
      cardputer_test::espnow_peer_text(detail, sizeof(detail));
      textf(8, 44, DIM, "channel %u", static_cast<unsigned>(kLinkChannel));
      textf(8, 56, PALE, "peer %s", detail);
    } else if (link_ui.lan && link_ui.host) {
      if (cardputer_test::wifi_local_ip(detail, sizeof(detail)))
        textf(8, 44, DIM, "LAN IP %s", detail);
      else
        text(8, 44, "LAN IP unavailable", DIM);
      text(8, 56, "listening on port 50051", PALE);
    } else if (link_ui.lan) {
      textf(8, 44, DIM, "host %s", g_net.relay);
      textf(8, 56, PALE, "LAN %s", cardputer_test::tcp_connected() ? "connected" : "connecting");
    } else {
      textf(8, 44, DIM, "relay %s", g_net.relay);
      textf(8, 56, PALE, "%s", cardputer_test::tcp_connected() ? "relay connected" : "no relay");
    }
    if (link_ui.message[0]) text(8, 72, link_ui.message, YELLOW);
    textf(8, 88, DIM, "state %s", digiadv::link_state_name(session.state));
    footer("Esc cancel");
    return;
  }

  if (link_ui.phase == 2) {
    const bool i_am_host = session.role == digiadv::LinkRole::Host;
    const bool host_left = i_am_host;
    const std::uint16_t my_max = session.mine.max_hp ? session.mine.max_hp : 1;
    const std::uint16_t peer_max = session.peer.max_hp ? session.peer.max_hp : 1;
    top_with_slot("LINK FIGHT", i_am_host ? "HOST" : "JOIN", active_slot);
    const char* my_name = digiadv::kBattleForms[session.mine.form_index].name;
    const char* peer_name = session.peer_known
                                ? digiadv::kBattleForms[session.peer.form_index].name : "?";
    // One half each, so a long species name cannot print over its neighbour.
    text_marquee(8, 19, 108, my_name, CYAN, false);
    text_marquee(124, 19, 108, peer_name, CYAN, true);

    std::uint16_t host_hp = session.battle.player_hp;
    std::uint16_t guest_hp = session.battle.enemy_hp;
    const std::uint32_t now_ms = millis();
    const std::uint32_t elapsed = link_battle_visual.animating
        ? now_ms - link_battle_visual.exchange_started_ms : 0u;
    if (link_battle_visual.animating) {
      host_hp = link_battle_visual.host_hp_before;
      guest_hp = link_battle_visual.guest_hp_before;
      // A skill lands when its projectile arrives, a melee swing when the pet gets
      // there, and the bar drops on that same frame. The local fight already timed it
      // per command; the link fight used the melee moment for everything, so a skill
      // took HP away before the orb had even crossed the screen.
      const std::uint32_t host_impact = link_battle_visual.host_action ==
              digiadv::BattleCommand::Skill ? kBattleSkillImpactMs : kBattleImpactMs;
      const std::uint32_t guest_impact = link_battle_visual.guest_action ==
              digiadv::BattleCommand::Skill ? kBattleSkillImpactMs : kBattleImpactMs;
      if (elapsed >= host_impact) {
        guest_hp = guest_hp > link_battle_visual.host_damage
            ? static_cast<std::uint16_t>(guest_hp - link_battle_visual.host_damage) : 0;
      }
      if (elapsed >= kBattleTurnMs + guest_impact) {
        host_hp = host_hp > link_battle_visual.guest_damage
            ? static_cast<std::uint16_t>(host_hp - link_battle_visual.guest_damage) : 0;
      }
    }
    const std::uint16_t my_hp = host_left ? host_hp : guest_hp;
    const std::uint16_t peer_hp = host_left ? guest_hp : host_hp;
    bar(8, 27, 104, my_hp * 100 / my_max);
    textf(8, 36, PALE, "%u/%u", my_hp, my_max);
    bar(128, 27, 104, peer_hp * 100 / peer_max);
    // Flush with the right edge, under the right-aligned name: at x=172 the reading
    // floated in the middle of the half.
    textf_right(232, 36, PALE, "%u/%u", peer_hp, peer_max);

    int my_x = 36;
    int peer_x = 172;
    bool show_impact = false;
    bool show_skill_impact = false;
    bool show_shield = false;
    bool show_miss = false;
    bool show_fireball = false;
    bool fireball_moving_left = false;
    int impact_x = 120;
    int fireball_x = 120;
    std::uint16_t fireball_colour = YELLOW;
    if (link_battle_visual.animating) {
      const bool host_turn = elapsed < kBattleTurnMs;
      const bool local_turn = host_turn == host_left;
      const bool defeated_guest_turn = !host_turn && link_battle_visual.guest_action_skipped;
      const digiadv::BattleCommand attacker_action = host_turn
          ? link_battle_visual.host_action : link_battle_visual.guest_action;
      const digiadv::BattleCommand defender_action = host_turn
          ? link_battle_visual.guest_action : link_battle_visual.host_action;
      const bool attacker_missed = host_turn ? link_battle_visual.host_missed
                                             : link_battle_visual.guest_missed;
      const std::uint32_t turn_ms = host_turn ? elapsed : elapsed - kBattleTurnMs;
      // Same approach/hold/return shape as the local fight, so a link battle does
      // not snap the attacker back to its corner either.
      const auto lunge = [](std::uint32_t t) {
        if (t < kBattleApproachMs) return static_cast<int>(42u * t / kBattleApproachMs);
        if (t < kBattleActionMs) return 42;
        const std::uint32_t back = t - kBattleActionMs;
        if (back >= kBattleReturnMs) return 0;
        return 42 - static_cast<int>(42u * back / kBattleReturnMs);
      };
      if (!defeated_guest_turn) {
        if (attacker_action == digiadv::BattleCommand::Melee) {
          const int offset = lunge(turn_ms);
          if (local_turn) my_x += offset;
          else peer_x -= offset;
        } else if (attacker_action == digiadv::BattleCommand::Skill &&
                   turn_ms < kBattleActionMs) {
          // Same window as the local fight's projectile: the whole action, not a third of
          // it. At 12 fps a 330 ms window was two frames, so a peer cast could pass
          // unseen while the local one (which uses kBattleActionMs) always showed.
          const int start_x = local_turn ? my_x + 34 : peer_x - 4;
          const int end_x = local_turn ? peer_x + 5 : my_x + 24;
          const std::uint32_t travel_ms = turn_ms < kBattleSkillImpactMs
              ? turn_ms : kBattleSkillImpactMs;
          fireball_x = start_x + static_cast<int>((end_x - start_x) *
                                                  static_cast<int>(travel_ms) /
                                                  static_cast<int>(kBattleSkillImpactMs));
          const auto& attacker_form = host_turn
              ? digiadv::kBattleForms[host_left ? session.mine.form_index : session.peer.form_index]
              : digiadv::kBattleForms[host_left ? session.peer.form_index : session.mine.form_index];
          fireball_colour = battle_attribute_colour(attacker_form.attribute);
          show_fireball = true;
          fireball_moving_left = !local_turn;
          // The opponent's cast was invisible in this game: the local fight lifts the CPU
          // pet for a moment and sparkles, and a link cast had nothing at all.
          if (!local_turn && turn_ms < kBattleApproachMs) {
            peer_x -= ((turn_ms / 90u) & 1u) ? 2 : 0;
          }
        }
        const std::uint32_t impact_ms = attacker_action == digiadv::BattleCommand::Skill
            ? kBattleSkillImpactMs : kBattleImpactMs;
        const int target_x = local_turn ? peer_x + 16 : my_x + 16;
        impact_x = target_x;
        // The hit window opens when the blow lands and closes with the action, so nothing
        // lingers through the reading pause. A miss, once announced, keeps the feedback
        // row for the rest of the turn instead of flipping back to the action caption.
        if (attacker_missed && turn_ms >= impact_ms) show_miss = true;
        if (turn_ms >= impact_ms && turn_ms < kBattleActionMs) {
          if (defender_action == digiadv::BattleCommand::Defend && !attacker_missed) {
            show_shield = true;
          } else if (attacker_missed) {
            // The word on the feedback row is the whole signal.
          } else {
            const std::uint16_t damage = host_turn ? link_battle_visual.host_damage
                                                   : link_battle_visual.guest_damage;
            if (damage > 0) {
              const int shake = ((turn_ms / 30u) & 1u) ? 3 : -3;
              if (local_turn) peer_x += shake;
              else my_x += shake;
              impact_x = target_x + shake;
              if (attacker_action == digiadv::BattleCommand::Skill) show_skill_impact = true;
              else show_impact = true;
            }
          }
        }
      }
    }
    const int sprite_frame_id = sprite_frame();
    const char* my_sprite = digiadv::kBattleForms[session.mine.form_index].name;
    if (!draw_sd_sprite(my_sprite, my_x, 49, sprite_frame_id, true))
      original_line_sprite_at_stage(line_stage_for_species(my_sprite), my_x, 49, 1, true);
    if (!draw_sd_sprite(peer_name, peer_x, 49, sprite_frame_id, false))
      original_line_sprite_at_stage(line_stage_for_species(peer_name), peer_x, 49);
    if (show_fireball)
      draw_battle_fireball(fireball_x, 65, fireball_colour, fireball_moving_left);
    if (show_shield) draw_battle_shield(impact_x, 65);
    if (show_impact) draw_battle_impact(impact_x, 65);
    if (show_skill_impact) draw_battle_skill_splash(impact_x, 65, fireball_colour);
    // Its own row under the action caption and above the pets, as in the local fight:
    // drawn over a sprite the word was unreadable and looked like a hit marker.
    // Same single feedback row as the local fight; a miss takes it and the caption waits.
    if (show_miss) text_center(120, 41, "MISS", YELLOW);

    ui.drawFastHLine(8, 81, 224, DIM);
    if (link_battle_visual.animating) {
      const bool host_turn = elapsed < kBattleTurnMs;
      const bool local_turn = host_turn == host_left;
      const auto action = host_turn ? link_battle_visual.host_action
                                    : link_battle_visual.guest_action;
      // Same rule and the same place as the local fight: the opponent's action only,
      // centred under the bars; nothing for a defeated foe and nothing about the miss.
      if (!show_miss && !local_turn && !link_battle_visual.guest_action_skipped) {
        const char* what = action == digiadv::BattleCommand::Defend ? "DEFEND"
            : action == digiadv::BattleCommand::Skill ? "SKILL" : "ATTACK";
        char caption[24];
        snprintf(caption, sizeof(caption), "FOE %s", what);
        // Its own row between the HP readings and the fighters: at 33 it shared a line
        // with those readings and looked glued to them.
        text_center(120, 41, caption, PALE);
      }
    } else if (session.skip_request_pending) {
      text(8, 84, "NO RESPONSE - SKIP REQUESTED", YELLOW);
    } else if (session.my_action_ready) {
      if (static_cast<std::uint8_t>(session.my_action) == digiadv::kLinkActionSkipped) {
        text(8, 84, "YOUR TURN SKIPPED - WAITING", YELLOW);
      } else {
        const std::uint32_t spent = now_ms - session.last_send_ms;
        const std::uint32_t remaining = spent >= session.config.turn_timeout_ms
            ? 0u : (session.config.turn_timeout_ms - spent + 999u) / 1000u;
        textf(8, 84, DIM, "WAITING FOR OPPONENT: %lus",
              static_cast<unsigned long>(remaining));
      }
    } else {
      const std::uint32_t remaining = link_battle_visual.action_deadline_ms == 0 ||
              time_reached(now_ms, link_battle_visual.action_deadline_ms)
          ? 0u : (link_battle_visual.action_deadline_ms - now_ms + 999u) / 1000u;
      textf(8, 84, PALE, "CHOOSE YOUR MOVE: %lus",
            static_cast<unsigned long>(remaining));
    }
    if (link_ui.message[0]) text(8, 96, link_ui.message, YELLOW);
    else textf(8, 96, DIM, "ROUND %u", static_cast<unsigned>(session.exchange_no + 1));
    textf(8, 106, DIM, "1 ATTACK  2 DEFENSE  3 SKILL %u/%u",
          static_cast<unsigned>(state.skill_charges),
          static_cast<unsigned>(digiadv::skill_charges_max(state.stage)));
    footer("Esc quit");
    return;
  }

  // Result.
  top_with_slot("LINK RESULT", session.role == digiadv::LinkRole::Host ? "HOST" : "JOIN",
                active_slot);
  if (session.state == digiadv::LinkState::Done) {
    text(8, 30, session.result.won ? "YOU WIN" : "YOU LOSE",
         session.result.won ? GREEN : YELLOW);
    textf(8, 52, PALE, "exchanges %u", static_cast<unsigned>(session.result.exchanges));
    textf(8, 64, PALE, "your HP %u   peer HP %u", session.result.my_hp_left,
          session.result.peer_hp_left);
    if (state.injured) text(8, 80, "your pet was injured", YELLOW);
  } else if (session.result.fail_reason == digiadv::kLinkFailDisconnected ||
             session.result.fail_reason == digiadv::kLinkFailAborted) {
    text(8, 30, "DRAW", YELLOW);
    text(8, 52, session.result.fail_reason == digiadv::kLinkFailDisconnected
                    ? "connection lost" : "battle cancelled", PALE);
    text(8, 64, "battle not counted", DIM);
  } else {
    text(8, 30, "LINK FAILED", YELLOW);
    textf(8, 52, PALE, "%s", digiadv::link_fail_reason_name(session.result.fail_reason));
    textf(8, 64, DIM, "no result was recorded");
  }
  footer("Enter back");
}

void link_key(char k) {
  using digiadv::LinkState;

  if (link_ui.phase == 4) {
    if (k == '\n') {
      link_commit_field();
    } else if (k == 27) {
      link_ui.phase = link_ui.field_return_phase;
      link_ui.field_return_phase = 0;
      link_ui.connect_after_field = false;
    } else if (k == 8) {
      if (link_ui.buffer_len > 0) {
        link_ui.buffer[--link_ui.buffer_len] = '\0';
      }
    } else if (k >= 32 && k < 127 && link_ui.buffer_len <
               (link_ui.field == 1 ? 63 : link_ui.field == 2 ? 23 : 32)) {
      link_ui.buffer[link_ui.buffer_len++] = k;
      link_ui.buffer[link_ui.buffer_len] = '\0';
    }
    draw();
    return;
  }

  if (link_ui.phase == 5) {
    if (k == 27) {
      link_ui.phase = 0;
      link_ui.cursor = 6;
    } else if (k == 'w' && link_ui.setup_cursor > 0) {
      --link_ui.setup_cursor;
    } else if (k == 's' && link_ui.setup_cursor < 5) {
      ++link_ui.setup_cursor;
    } else if (k >= '1' && k <= '6') {
      link_ui.setup_cursor = k - '1';
    } else if (k == '\n' || k == ' ') {
      switch (link_ui.setup_cursor) {
        case 0: link_scan_wifi(); break;
        case 1: link_open_field(0, 5); break;
        case 2: link_open_field(1, 5); break;
        case 3: (void)link_connect_configured_wifi(); break;
        case 4: link_open_field(2, 5); break;
        default: link_open_field(3, 5); break;
      }
    }
    draw();
    return;
  }

  if (link_ui.phase == 7) {
    const int first = link_ui.cursor >= 6 ? link_ui.cursor - 6 : 0;
    if (k == 27) {
      link_ui.phase = 5;
      link_ui.setup_cursor = 0;
    } else if (k == 'w' && link_ui.cursor > 0) {
      --link_ui.cursor;
    } else if (k == 's' && static_cast<std::size_t>(link_ui.cursor + 1) < g_link_scan_count) {
      ++link_ui.cursor;
    } else if (k >= '1' && k <= '7' &&
               static_cast<std::size_t>(first + k - '1') < g_link_scan_count) {
      link_ui.cursor = first + k - '1';
    } else if ((k == '\n' || k == ' ') && g_link_scan_count != 0) {
      link_connect_selected_ap();
    }
    draw();
    return;
  }

  if (link_ui.phase == 3) {
    if (k == '\n' || k == ' ') link_close();
    draw();
    return;
  }

  if (link_ui.phase == 2) {
    if (k == 27) {
      digiadv::link_abort(link_ui.session, link_ui.transport);
      link_apply_result();
      link_ui.phase = 3;
    } else if (!link_battle_visual.animating && k >= '1' && k <= '3' &&
               (link_battle_visual.action_deadline_ms == 0 ||
                time_before(millis(), link_battle_visual.action_deadline_ms))) {
      const auto action = static_cast<digiadv::BattleCommand>(k - '1');
      if (action != digiadv::BattleCommand::Skill || state.skill_charges > 0) {
        if (digiadv::link_set_action(link_ui.session, action)) {
          if (action == digiadv::BattleCommand::Skill) --state.skill_charges;
          link_battle_visual.action_deadline_ms = 0;
          link_ui.message[0] = '\0';
        }
      } else {
        snprintf(link_ui.message, sizeof(link_ui.message), "NO SKILL CHARGES");
      }
    }
    draw();
    return;
  }

  if (link_ui.phase == 1) {
    if (k == 27) {
      digiadv::link_abort(link_ui.session, link_ui.transport);
      link_close();
    }
    draw();
    return;
  }

  // Menu.
  if (k == 'w' && link_ui.cursor > 0) --link_ui.cursor;
  else if (k == 's' && link_ui.cursor < 6) ++link_ui.cursor;
  else if (k >= '1' && k <= '7') link_ui.cursor = k - '1';
  else if (k == 27) link_close();
  else if (k == '\n' || k == ' ') {
    switch (link_ui.cursor) {
      case 0: link_begin(true, true); break;
      case 1: link_begin(true, false); break;
      case 2: link_begin(false, true, true); break;
      case 3: link_begin(false, false, true); break;
      case 4: link_begin(false, true, false); break;
      case 5: link_begin(false, false, false); break;
      default: link_ui.phase = 5; link_ui.setup_cursor = 0; break;
    }
  }
  draw();
}

void link_tick() {
  if (state.screen != LocalScreen::Link) return;
  const bool settling_result = link_ui.phase == 3 &&
      link_ui.session.state == digiadv::LinkState::Done;
  if (link_ui.phase != 1 && link_ui.phase != 2 && !settling_result) return;
  const std::uint32_t now = millis();
  const std::uint32_t tick_period = settling_result ? 250u :
      (link_ui.phase == 2 && link_battle_visual.animating ? 30u : kLinkPeriodMs);
  if (now - link_ui.last_tick_ms < tick_period) return;
  link_ui.last_tick_ms = now;

  digiadv::link_tick(link_ui.session, link_ui.transport, now);
  if (link_ui.phase == 1 && link_ui.session.state == digiadv::LinkState::Battle) {
    if (!link_ui.energy_charged) {
      state.energy = state.energy > digiadv::BattleConfig{}.energy_cost
          ? static_cast<std::uint8_t>(state.energy - digiadv::BattleConfig{}.energy_cost) : 0;
      link_ui.energy_charged = true;
      save_pets();
    }
    link_ui.phase = 2;
    link_battle_visual.action_deadline_ms = now + link_ui.session.config.turn_timeout_ms;
  }
  if (link_ui.phase == 2 &&
      link_ui.session.battle.exchanges != link_battle_visual.shown_exchanges) {
    const auto& battle = link_ui.session.battle;
    link_battle_visual.shown_exchanges = battle.exchanges;
    link_battle_visual.exchange_started_ms = now;
    link_battle_visual.host_hp_before = battle.last_player_hp_before;
    link_battle_visual.guest_hp_before = battle.last_enemy_hp_before;
    link_battle_visual.host_damage = battle.last_player_damage;
    link_battle_visual.guest_damage = battle.last_enemy_damage;
    // The canonical battle puts the host on the "player" side on BOTH devices
    // (digiadv_link.cpp, begin_canonical_battle), so these are not remapped by role.
    // Remapping them swapped host and guest on the joining card, which captioned a
    // landed hit as MISS whenever the guest's own swing had missed in the same
    // exchange -- the damage was right, the word was not.
    link_battle_visual.host_missed = battle.last_player_missed;
    link_battle_visual.guest_missed = battle.last_enemy_missed;
    link_battle_visual.guest_action_skipped = battle.last_enemy_action_skipped;
    link_battle_visual.host_action = link_ui.session.role == digiadv::LinkRole::Host
        ? link_ui.session.my_action : link_ui.session.peer_action;
    link_battle_visual.guest_action = link_ui.session.role == digiadv::LinkRole::Host
        ? link_ui.session.peer_action : link_ui.session.my_action;
    // One line per exchange, so "the opponent's skill did not animate" can be answered
    // from the card: it says what each side was recorded as doing.
    {
      const auto describe = [](digiadv::BattleCommand command, bool missed) {
        const char* action = command == digiadv::BattleCommand::Defend ? "defend"
            : command == digiadv::BattleCommand::Skill ? "skill" : "attack";
        return missed ? (command == digiadv::BattleCommand::Skill ? "skill-miss"
                                       : command == digiadv::BattleCommand::Defend ? "defend"
                                                                                  : "attack-miss")
                      : action;
      };
      log_event("link exchange %u: host %s, guest %s%s",
                static_cast<unsigned>(battle.exchanges),
                describe(link_battle_visual.host_action, link_battle_visual.host_missed),
                describe(link_battle_visual.guest_action, link_battle_visual.guest_missed),
                link_battle_visual.guest_action_skipped ? " (guest skipped)" : "");
    }
    link_battle_visual.animating = true;
    link_battle_visual.action_deadline_ms = 0;
  }
  if (link_battle_visual.animating &&
      now - link_battle_visual.exchange_started_ms >= kBattleExchangeMs) {
    link_battle_visual.animating = false;
    link_battle_visual.action_deadline_ms = now + link_ui.session.config.turn_timeout_ms;
  }
  if (link_ui.phase == 2 && !link_battle_visual.animating &&
      !link_ui.session.my_action_ready && link_battle_visual.action_deadline_ms != 0 &&
      time_reached(now, link_battle_visual.action_deadline_ms)) {
    digiadv::link_skip_action(link_ui.session);
    link_battle_visual.action_deadline_ms = 0;
  }
  if (digiadv::link_finished(link_ui.session) && !link_battle_visual.animating) {
    link_apply_result();
    link_ui.phase = 3;
    if (link_ui.session.state == digiadv::LinkState::Failed) link_shutdown();
  }
  draw();
}

void key(char k) {
  if (g_evo.active && g_evo.started) {
    if (millis() - g_evo.start_ms >= kEvoRunMs &&
        (k == '\n' || k == ' ' || k == 27)) {
      const bool was_death = g_evo.death;
      g_evo.active = false;
      g_evo.started = false;
      g_evo.death = false;
      if (was_death && g_evo.from_partner) {
        // The second slot died: the active pet needs nothing, the empty slot is picked
        // again from Library -> Partner.
        state.screen = LocalScreen::Home;
        set_message("P2 DIED: PICK A NEW DIGITAMA", 8000);
        save_pets();
      } else if (was_death) {
        state.cursor = state.origin_egg_id < digiadv::egg_count()
            ? state.origin_egg_id : 0;
        state.screen = LocalScreen::EggSelect;
        save_pets();
      } else {
        set_message("DATABASE UPDATED: EVOLUTION COMPLETE", 6000);
      }
      // A second evolution was waiting behind this window: play it now, in the
      // same frame the first one is dismissed.
      if (evo_play_next_queued()) {
        g_evo.started = false;
        state.screen = LocalScreen::Home;
      }
      draw();
    }
    return;                                  // finish animation, then await acknowledgement
  }
  // The console is an overlay: it must see every key before any screen handler, or a
  // screen that also uses Enter/Space swallows them. The Home strip's sleep icon did
  // exactly that, so Enter and Space stopped reaching the console input.
  if (k == '\t') {
    g_console_open = !g_console_open;
    if (g_console_open) console_add("type help");
    draw();
    return;
  }
  if (g_console_open) {
    console_key(k);
    draw();
    return;
  }
  if (state.screen == LocalScreen::Guide) {
    if (k == 27) {
      if (g_guide_detail) {
        g_guide_detail = false;
        g_guide_scroll = 0;
      } else {
        state.screen = LocalScreen::Library;
        state.cursor = 2;
      }
    } else if (k == '\n' || k == ' ') {
      g_guide_detail = !g_guide_detail;
      g_guide_scroll = 0;
    } else if (!g_guide_detail && (k == 'w' || k == 's')) {
      digiadv::move_cursor(state, k == 'w' ? -1 : 1, kGuideTopicCount);
    } else if (g_guide_detail && (k == 'w' || k == 's')) {
      const GuideTopic& topic = kGuideTopics[state.cursor % kGuideTopicCount];
      int line_count = 0;
      for (const char* row : topic.lines) if (row != nullptr && *row != '\0') ++line_count;
      const int max_scroll = line_count > kGuideVisibleLines ? line_count - kGuideVisibleLines : 0;
      g_guide_scroll += k == 'w' ? -1 : 1;
      if (g_guide_scroll < 0) g_guide_scroll = 0;
      if (g_guide_scroll > max_scroll) g_guide_scroll = max_scroll;
    } else if (g_guide_detail && (k == 'a' || k == 'd')) {
      digiadv::move_cursor(state, k == 'a' ? -1 : 1, kGuideTopicCount);
      g_guide_scroll = 0;
    }
    draw();
    return;
  }
  // In the training menu P swaps the active pet in place. Handle it before
  // generic menu navigation so it cannot open the partner-management screen.
  if (state.screen == LocalScreen::TrainingMenu && (k == 'p' || k == 'P')) {
    if (partner_active) {
      switch_pet();
      save_pets();
    }
    draw();
    return;
  }
  if (g_egg_notice_mask != 0) {
    if (k == '\n' || k == ' ' || k == 27) {
      std::size_t index = 0;
      while (index < digiadv::egg_count() && !(g_egg_notice_mask & (1u << index))) ++index;
      if (index < digiadv::egg_count())
        g_egg_notice_mask &= static_cast<std::uint16_t>(~(1u << index));
      save_egg_unlocks();
      beep();
    }
    draw();
    return;
  }
  // Esc on Home is deliberately inert. In particular, it must not fall through
  // into any setup/back-navigation path when the primary save is unresolved.
  if (k == 27 && state.screen == LocalScreen::Home) {
    draw();
    return;
  }
  if ((k == 'i' || k == 'I') && state.screen == LocalScreen::TrainingGame &&
      state.training_mode == TrainingMode::Agility) {
    digiadv::go_back(state);
    draw();
    return;
  }
  if (state.screen == LocalScreen::BattleGame && state.battle_intro) {
    if (k == 27) cancel_local_battle();
    else if (k == '\n' || k == ' ') state.battle_intro = false;
    draw();
    return;
  }
  if (state.screen == LocalScreen::BattleGame && k == 27 &&
      state.battle_active && !state.battle_result_pending) {
    cancel_local_battle();
    draw();
    return;
  }
  if (state.screen == LocalScreen::BattleGame && state.battle_result_pending &&
      !g_battle_visual.animating) {
    if (k == '\n' || k == ' ' || k == 27) {
      state.battle_result_pending = false;
      state.screen = LocalScreen::BattleMenu;
    }
    draw();
    return;
  }
  if (state.screen == LocalScreen::BattleGame && g_battle_visual.animating) {
    draw();
    return;
  }
  // Reset confirmation lasts only while the player stays on that row. This also
  // prevents a stale first Enter from confirming after leaving and returning.
  if (state.screen == LocalScreen::Settings && g_reset_armed &&
      k != '\n' && k != ' ') {
    g_reset_armed = false;
  }
  if (state.screen == LocalScreen::Partner) {
    const std::size_t partner_rows = partner_active ? 5u : 4u;
    if (k == 'w' || k == 'a') {
      digiadv::move_cursor(state, -1, partner_rows);
    } else if (k == 's' || k == 'd') {
      digiadv::move_cursor(state, 1, partner_rows);
    } else if (k >= '1' && k <= '5') {
      state.cursor = static_cast<std::size_t>(k - '1');
    } else if (k == '\n' || k == ' ') {
      switch (state.cursor) {
        case 0: {
          // Jogress only fires when a rule actually matches both pets, and the
          // screen has already said which form it produces.
          const digiadv::JogressRule* rule = available_jogress();
          if (rule != nullptr && rule->to != nullptr) {
            const digiadv::BattleForm* target = digiadv::battle_form_by_name(rule->to);
            const digiadv::BattleForm* mate = digiadv::battle_form_by_name(partner.species);
            if (target != nullptr && mate != nullptr) {
              log_event("jogress %s pools %u,%u,%u,%u,%u,%u stats %u,%u,%u,%u,%u,%u",
                        rule->to,
                        static_cast<unsigned>(state.stat_pool[0]), static_cast<unsigned>(state.stat_pool[1]),
                        static_cast<unsigned>(state.stat_pool[2]), static_cast<unsigned>(state.stat_pool[3]),
                        static_cast<unsigned>(state.stat_pool[4]), static_cast<unsigned>(state.stat_pool[5]),
                        static_cast<unsigned>(state.battle_stat[0]), static_cast<unsigned>(state.battle_stat[1]),
                        static_cast<unsigned>(state.battle_stat[2]), static_cast<unsigned>(state.battle_stat[3]),
                        static_cast<unsigned>(state.battle_stat[4]), static_cast<unsigned>(state.battle_stat[5]));
              digiadv::apply_jogress(state, state.species, rule->to, target->stage,
                                     mate->attribute, static_cast<std::uint8_t>(mate->stage),
                                     mate->name, digiadv::kJogressRules, digiadv::jogress_rule_count(),
                                     digiadv::egg_mask_for(state.origin_egg_id));
              digiadv::set_species(state, rule->to);
              log_event("jogress done pools %u,%u,%u,%u,%u,%u stats %u,%u,%u,%u,%u,%u",
                        static_cast<unsigned>(state.stat_pool[0]), static_cast<unsigned>(state.stat_pool[1]),
                        static_cast<unsigned>(state.stat_pool[2]), static_cast<unsigned>(state.stat_pool[3]),
                        static_cast<unsigned>(state.stat_pool[4]), static_cast<unsigned>(state.stat_pool[5]),
                        static_cast<unsigned>(state.battle_stat[0]), static_cast<unsigned>(state.battle_stat[1]),
                        static_cast<unsigned>(state.battle_stat[2]), static_cast<unsigned>(state.battle_stat[3]),
                        static_cast<unsigned>(state.battle_stat[4]), static_cast<unsigned>(state.battle_stat[5]));
              beep_twice();
              save_pets();
              state.screen = LocalScreen::Home;
            }
          }
          break;
        }
        case 1: {
          if (digiadv::apply_mode_change(state, state.species, digiadv::kModeChanges,
                                         digiadv::mode_change_count())) {
            log_event("mode change %s", state.species ? state.species : "-");
            beep_twice();
            save_pets();
            state.screen = LocalScreen::Home;
          }
          break;
        }
        case 2:
          // Same choice as the first pet: a Digitama. The catalogue would let a
          // fully evolved form be picked, which the main pet can never do.
          g_pick_partner = true;
          state.cursor = 0;
          state.screen = LocalScreen::EggSelect;
          break;
        case 3:
          if (partner_active) {
            switch_pet();
            state.screen = LocalScreen::Home;
          }
          break;
        case 4:
          // Clearing the partner returns the app to a single-pet setup; nothing else
          // depends on slot 2 existing.
          if (partner_active) {
            partner_active = false;
            partner = digiadv::LocalState{};
            save_pets();
            log_event("partner cleared");
            beep();
            state.cursor = 0;
          }
          break;
      }
    } else if (k == 27) {
      digiadv::go_back(state);
    }
    draw();
    return;
  }
  if (state.screen == LocalScreen::EggSelect) {
    // Cancel first: it must work even on an empty grid, and it has to take the player back
    // to the screen the pick started from rather than skipping the whole menu chain.
    if (k == 27) {
      if (g_pick_partner) {
        g_pick_partner = false;
        state.cursor = 0;
        state.screen = LocalScreen::Partner;
        draw();
        return;
      }
      if (state.species != nullptr) {
        state.screen = LocalScreen::Home;
        draw();
        return;
      }
      return;                      // first pet: an egg must be chosen
    }
    const std::size_t count = digiadv::egg_count();
    if (count == 0) return;
    // Cards are laid out three across, so left/right step one and up/down step a row.
    constexpr int kColumns = 3;
    if (k == 'a') {
      digiadv::move_cursor(state, -1, count);
    } else if (k == 'd') {
      digiadv::move_cursor(state, 1, count);
    } else if (k == 'w') {
      digiadv::move_cursor(state, -kColumns, count);
    } else if (k == 's') {
      digiadv::move_cursor(state, kColumns, count);
    } else if (k == '\n' || k == ' ') {
      const char* egg = digiadv::egg_name_at(state.cursor);
      if (!egg_is_available(state.cursor % count)) {
        beep();
      } else if (g_pick_partner) {
        // Second pet: the same Digitama the player picked for the first one, and it
        // hatches from its own egg rather than arriving fully grown.
        if (set_partner(egg)) {
          log_event("partner egg %s", egg != nullptr ? egg : "-");
          beep();
          save_pets();
          g_pick_partner = false;
          state.screen = LocalScreen::Partner;
          state.cursor = 0;
        }
      } else if (digiadv::choose_egg(state, egg)) {
        g_primary_pet_record_present = true;
        log_event("egg %s", egg != nullptr ? egg : "-");
        beep();
        save_pets();
        state.screen = LocalScreen::Home;
      }
    }
    draw();
    return;
  }
  if (state.screen == LocalScreen::Link) { link_key(k); return; }
  // The backdrop chooser owns its keys: up/down move the highlight, Enter applies the
  // scene and stays (the art is behind this list, so redrawing it is the confirmation),
  // Esc goes back to settings.
  if (state.screen == LocalScreen::Backdrops) {
    if (k == 'w' || k == 's' || k == 'W' || k == 'S') {
      const int step = (k == 'w' || k == 'W') ? -1 : 1;
      int next = static_cast<int>(g_backdrop_cursor) + step;
      if (next < 0) next = 0;
      if (next >= kBgCount) next = kBgCount - 1;
      g_backdrop_cursor = static_cast<std::uint8_t>(next);
      beep();
      draw();
      return;
    }
    if (k == '\n' || k == ' ') {
      g_bg_index = g_backdrop_cursor;
      const bool loaded = bg_load(g_bg_index, bg_night());
      if (loaded) log_event("background %s", bg_name(g_bg_index));
      save_settings();
      beep();
      draw();
      return;
    }
    if (k == 27) {
      state.screen = LocalScreen::Settings;
      state.cursor = 6;
      draw();
      return;
    }
    return;
  }
  // Only this home icon is allowed to wake a sleeping pet; menu navigation and
  // ordinary confirmations leave its sleep state alone.
  if ((k == '\n' || k == ' ') && state.screen == LocalScreen::Home && state.home_icon == 4) {
    beep();
    // `state` is the active pet; the partner keeps its own sleep state. Do not
    // mirror this toggle to both slots or one pet's lights-out would wake the other.
    const bool was_sleeping = state.sleeping;
    digiadv::toggle_sleep(state);
    if (!was_sleeping && !state.sleeping) {
      // Nothing to recover: say so instead of silently doing nothing.
      set_message("NOT TIRED", 900);
      beep();
      draw();
      return;
    }
    log_event(state.sleeping ? "lights off" : "lights on");
    save_pets();
    draw();
    return;
  }
  // Battle: 1 melee, 2 defend, 3 ranged skill, Enter confirms.
  if (state.screen == LocalScreen::BattleGame && k >= '1' && k <= '3') {
    g_battle_command = static_cast<digiadv::BattleCommand>(k - '1');
    draw();
    return;
  }

  // In Care and Bag, the physical S key opens Shop; B opens Bag from Care. The keyboard
  // adapter sends S as a distinct event, while the HID Down arrow remains 's'.
  // P opens the partner screen from the menus where the owner asked for it. It no
  // longer lives inside the battle menu: a partner is a roster choice, not a battle.
  // C cleans the floor, as the device's own help says ("C 帮我清洁").
  if (k == 'c' || k == 'C') {
    if (state.screen == LocalScreen::TrainingGame &&
        state.training_mode == TrainingMode::Agility) {
      float ax = 0.0f, ay = 0.0f, az = 0.0f;
      if (M5.Imu.isEnabled() && M5.Imu.getAccel(&ax, &ay, &az)) {
        g_agility_tilt_zero = ax;
        g_agility_tilt_calibrated = true;
        set_message("TILT CALIBRATED", 1000);
      } else {
        set_message("IMU OFF - USE A/D", 1200);
      }
    } else if (state.screen != LocalScreen::Home) {
      set_message("CLEAN FROM HOME", 1000);
    } else if (g_dirt_cleaning) {
      // Ignore key-repeat while one sweep animation is running.
    } else if (dirt_total() > 0) {
      g_dirt_cleaning = true;
      g_dirt_clean_start_ms = millis();
      last_dirt_animation_ms = g_dirt_clean_start_ms;
    } else {
      set_message("ALREADY CLEAN", 1000);
    }
    draw();
    return;
  }
  if (k == 'p' && state.screen == LocalScreen::StatusPage) {
    if (partner_active) {
      g_status_view_partner = !g_status_view_partner;   // P1 <-> P2 info only
      beep();
    }
    draw();
    return;
  }
  if (k == 'p' && (state.screen == LocalScreen::TrainingMenu ||
                   state.screen == LocalScreen::BattleMenu)) {
    g_partner_origin = state.screen;
    state.cursor = 0;
    state.screen = LocalScreen::Partner;
    draw();
    return;
  }
  const bool from_care = state.screen == LocalScreen::Care;
  const bool open_bag = from_care && k == 'b';
  const bool open_shop = k == 'S' &&
      (from_care || state.screen == LocalScreen::Bag);
  if (open_bag || open_shop) {
    if (open_shop) {
      g_shop_origin = state.screen;
      g_shop_origin_item = state.bag_item;
      g_shop_quantity = 1;
    } else {
      g_bag_tab = 0;
    }
    state.bag_item = 0;
    state.cursor = 0;
    state.screen = open_bag ? LocalScreen::Bag : LocalScreen::Shop;
    draw();
    return;
  }

  // Up/down needs the same per-screen dispatch as left/right. Care was the only
  // screen routed here, so the Registry and the catalogue fell through to the shared
  // cursor and never moved their list — which is what the owner hit next.
  if (k == 'w' || k == 's') {
    const int step = (k == 'w') ? -1 : 1;
    switch (state.screen) {
      case LocalScreen::StatusPage:
        // Up/down scrolls the current page: the full-word labels no longer fit
        // one screen. Left/right turns the page.
        if (state.status_page == 2) {
          if (step < 0) {
            if (g_evo_card_scroll > 0) --g_evo_card_scroll;
          } else if (g_evo_card_scroll < kEvoMaxScroll) {
            ++g_evo_card_scroll;   // status() clamps to the final row
          }
        } else {
          int& scroll = g_status_scroll[state.status_page < 3 ? state.status_page : 0];
          scroll += step;
          if (scroll < 0) scroll = 0;
          // Same rule as the hold-to-scroll path: the page clamps to its own row count,
          // this only guards the buffer. A fixed 24 hid the RECORD values.
          if (scroll > 39) scroll = 39;
        }
        draw();
        return;
      case LocalScreen::Care:
        digiadv::move_care_item(state, step * 2);   // a row of the 2x3 grid
        draw();
        return;
      case LocalScreen::Bag:
        bag_move_selection(step);
        draw();
        return;
      case LocalScreen::Shop:
        digiadv::move_bag_item_count(state, step, cursor_count(state));
        g_shop_quantity = 1;
        draw();
        return;
      case LocalScreen::TrainingMenu: {
        const unsigned mode = static_cast<unsigned>(state.cursor) % 6u;
        const unsigned column = mode % 2u;
        const unsigned row = (mode / 2u + static_cast<unsigned>(step + 3)) % 3u;
        state.cursor = static_cast<std::uint8_t>(row * 2u + column);
        draw();
        return;
      }
      case LocalScreen::TrainingGame:
        // Resist's catcher moves vertically. Route physical W/S and HID up/down
        // (which the keyboard adapter maps to these characters) to its lanes.
        if (state.training_mode == TrainingMode::Resist) {
          digiadv::training_move(state, step);
          draw();
        }
        return;
      case LocalScreen::Registry:
      case LocalScreen::Catalog:
        digiadv::move_catalog(state, step);
        draw();
        return;
      case LocalScreen::Reference:
        // The sheet only ever scrolled with left/right, and even that branch was
        // nested under a screen it can never be, so up/down did nothing here.
        if (step < 0) {
          if (g_ref_scroll > 0) --g_ref_scroll;
        } else if (g_ref_scroll + 1 < g_ref_lines) {
          ++g_ref_scroll;
        }
        draw();
        return;
      case LocalScreen::Help:
        g_help_page = static_cast<std::uint8_t>(
            (g_help_page + kHelpPages + (step < 0 ? kHelpPages - 1 : 1)) % kHelpPages);
        draw();
        return;
      default:
        break;
    }
  }

  // Left/right must do whatever up/down does on that screen. The screens do not
  // share one cursor: status pages live in status_page, the care selection in
  // care_item, the species list in catalog_cursor. Driving the shared `cursor`
  // here moved nothing visible — which is exactly what the owner reported.
  if (k == 'a' || k == 'd') {
    const int dir = (k == 'a') ? -1 : 1;
    switch (state.screen) {
      case LocalScreen::StatusPage:
        // Left/right turns the page; up/down scrolls it.
        g_evo_card_scroll = 0;
        digiadv::page_status(state, dir);
        draw();
        return;
      case LocalScreen::Care:
        digiadv::move_care_item(state, dir);
        draw();
        return;
      case LocalScreen::Registry:
      case LocalScreen::Catalog:
        digiadv::move_catalog(state, dir);
        draw();
        return;
      case LocalScreen::Reference: {
        // Page through the wrapped sheet without leaving a partial last page.
        const int last = g_ref_lines > kRefRows ? g_ref_lines - kRefRows : 0;
        g_ref_scroll += dir * kRefRows;
        if (g_ref_scroll < 0) g_ref_scroll = 0;
        if (g_ref_scroll > last) g_ref_scroll = last;
        draw();
        return;
      }
      case LocalScreen::Help:
        g_help_page = static_cast<std::uint8_t>(
            (g_help_page + kHelpPages + dir) % kHelpPages);
        draw();
        return;
      case LocalScreen::Settings:
      case LocalScreen::Wifi:
        digiadv::move_cursor(state, dir, cursor_count(state));
        draw();
        return;
      case LocalScreen::TrainingMenu:
        state.cursor = static_cast<std::uint8_t>(
            (static_cast<unsigned>(state.cursor) / 2u) * 2u +
            ((static_cast<unsigned>(state.cursor) % 2u + 1u) % 2u));
        draw();
        return;
      case LocalScreen::Bag:
        bag_change_tab(dir);
        draw();
        return;
      case LocalScreen::Shop:
        if (state.bag_item != 7) {
          g_shop_quantity = static_cast<std::uint8_t>(
              dir < 0 ? (g_shop_quantity > 1 ? g_shop_quantity - 1 : 1)
                      : (g_shop_quantity < 99 ? g_shop_quantity + 1 : 99));
        } else {
          g_shop_quantity = 1;
        }
        draw();
        return;
      default:
        break;   // other screens already handle a/d below
    }
  } if (k == '\n' || k == ' ') {
    if (state.screen == LocalScreen::BattleMenu && state.cursor <= 1 &&
        state.energy == 0) {
      g_message = "NEED 10 ENERGY TO FIGHT";
      g_message_until = millis() + 1800;
      draw();
      return;
    }
    if (state.screen == LocalScreen::BattleMenu && state.hp == 0 && state.cursor <= 1) {
      g_message = "HP 0 - USE HP POTION";
      g_message_until = millis() + 1800; draw(); return;
    }
    if (state.screen == LocalScreen::BattleMenu && state.stage <= 2 && state.cursor <= 1) {
      g_message = state.stage == 0 ? "EGG CANNOT BATTLE" : "BABY CANNOT BATTLE";
      g_message_until = millis() + 1500; draw(); return;
    }
    beep(); } if (k == '\t') { if (state.screen == LocalScreen::Help) state.screen = g_help_origin; else { g_help_origin = state.screen; state.screen = LocalScreen::Help; } draw(); return; } if (k == 27) { if (state.screen == LocalScreen::Reference) { state.screen = g_ref_origin; draw(); return; } if (state.screen == LocalScreen::Partner) { state.screen = g_partner_origin; state.cursor = 0; draw(); return; } if (state.screen == LocalScreen::Help) { state.screen = g_help_origin; draw(); return; } if (state.screen == LocalScreen::Shop) { state.screen = g_shop_origin; if (g_shop_origin == LocalScreen::Bag) state.bag_item = g_shop_origin_item; draw(); return; } digiadv::go_back(state); draw(); return; } if (k == 'w') { if (state.screen == LocalScreen::StatusPage) if (state.status_page == 4) { if (g_evo_card_scroll > 0) --g_evo_card_scroll; } else if (state.screen == LocalScreen::Reference) { if (g_ref_scroll > 0) --g_ref_scroll; } else digiadv::page_status(state, -1); else if (state.screen == LocalScreen::Catalog) digiadv::move_catalog(state, -1); else if (state.screen != LocalScreen::Home && state.screen != LocalScreen::TrainingGame) digiadv::move_cursor(state, -1, cursor_count(state)); } else if (k == 's') { if (state.screen == LocalScreen::StatusPage) if (state.status_page == 4) { ++g_evo_card_scroll; } else if (state.screen == LocalScreen::Reference) { if (g_ref_scroll + 7 < g_ref_lines) ++g_ref_scroll; } else digiadv::page_status(state, 1); else if (state.screen == LocalScreen::Catalog) digiadv::move_catalog(state, 1); else if (state.screen != LocalScreen::Home && state.screen != LocalScreen::TrainingGame) digiadv::move_cursor(state, 1, cursor_count(state)); } else if (k == 'a') { if (state.screen == LocalScreen::Catalog) if (state.screen == LocalScreen::Help) { g_help_page = (g_help_page + kHelpPages - 1) % kHelpPages; } else if (state.screen == LocalScreen::Reference) { g_ref_scroll -= 7; if (g_ref_scroll < 0) g_ref_scroll = 0; } else digiadv::page_catalog(state, -1); else if (state.screen == LocalScreen::Home) digiadv::move_home_icon(state, -1); else if (state.screen == LocalScreen::Care) digiadv::move_care_item(state, -1); else if (state.screen == LocalScreen::Bag || state.screen == LocalScreen::Shop) digiadv::move_bag_item_count(state, -1, cursor_count(state)); else if (state.screen == LocalScreen::TrainingGame) digiadv::training_move(state, -1); else if (state.screen == LocalScreen::TrainingMenu || state.screen == LocalScreen::BattleMenu) digiadv::move_cursor(state, -1, cursor_count(state)); } else if (k == 'd') { if (state.screen == LocalScreen::Catalog) if (state.screen == LocalScreen::Help) { g_help_page = (g_help_page + 1) % kHelpPages; } else if (state.screen == LocalScreen::Reference) { g_ref_scroll += 7; if (g_ref_scroll + 7 >= g_ref_lines) g_ref_scroll = g_ref_lines > 7 ? g_ref_lines - 7 : 0; } else digiadv::page_catalog(state, 1); else if (state.screen == LocalScreen::Home) digiadv::move_home_icon(state, 1); else if (state.screen == LocalScreen::Care) digiadv::move_care_item(state, 1); else if (state.screen == LocalScreen::Bag || state.screen == LocalScreen::Shop) digiadv::move_bag_item_count(state, 1, cursor_count(state)); else if (state.screen == LocalScreen::TrainingGame) digiadv::training_move(state, 1); else if (state.screen == LocalScreen::TrainingMenu || state.screen == LocalScreen::BattleMenu) digiadv::move_cursor(state, 1, cursor_count(state)); } else if (k == 'm') {
    // Mode Change is a device action. Four species in the database have a Mode
    // form (Erlangmon, Nezhamon, Ravmon, Takutoumon, all stage 6 -> 7) and all
    // four are obtainable, so this works whenever the active pet is one of them.
    if (state.species) {
      digiadv::apply_mode_change(state, state.species, digiadv::kModeChanges,
                                 digiadv::mode_change_count());
      save_pets();
    }
    draw();
  } else if (k == 'p') {
    switch_pet();
    draw();
  } else if (k == 'j') {
    // Jogress needs the partner from the second slot; both pets stay intact.
    const digiadv::JogressRule* rule = available_jogress();
    if (rule && rule->to) {
      const digiadv::BattleForm* target = digiadv::battle_form_by_name(rule->to);
      if (target) {
        const digiadv::BattleForm* mate = digiadv::battle_form_by_name(partner.species);
        // The owner reported the Shooting pool dropping to zero across a Jogress.
        // Record both counters either side of the change so the next report can be
        // settled from the log instead of guessed at.
        log_event("jogress %s pools %u,%u,%u,%u,%u,%u stats %u,%u,%u,%u,%u,%u",
                  rule->to,
                  static_cast<unsigned>(state.stat_pool[0]), static_cast<unsigned>(state.stat_pool[1]),
                  static_cast<unsigned>(state.stat_pool[2]), static_cast<unsigned>(state.stat_pool[3]),
                  static_cast<unsigned>(state.stat_pool[4]), static_cast<unsigned>(state.stat_pool[5]),
                  static_cast<unsigned>(state.battle_stat[0]), static_cast<unsigned>(state.battle_stat[1]),
                  static_cast<unsigned>(state.battle_stat[2]), static_cast<unsigned>(state.battle_stat[3]),
                  static_cast<unsigned>(state.battle_stat[4]), static_cast<unsigned>(state.battle_stat[5]));
        digiadv::apply_jogress(state, state.species, rule->to, target->stage,
                               mate->attribute, static_cast<std::uint8_t>(mate->stage),
                               mate->name, digiadv::kJogressRules, digiadv::jogress_rule_count(),
                               digiadv::egg_mask_for(state.origin_egg_id));
        digiadv::set_species(state, rule->to);
        log_event("jogress done pools %u,%u,%u,%u,%u,%u stats %u,%u,%u,%u,%u,%u",
                  static_cast<unsigned>(state.stat_pool[0]), static_cast<unsigned>(state.stat_pool[1]),
                  static_cast<unsigned>(state.stat_pool[2]), static_cast<unsigned>(state.stat_pool[3]),
                  static_cast<unsigned>(state.stat_pool[4]), static_cast<unsigned>(state.stat_pool[5]),
                  static_cast<unsigned>(state.battle_stat[0]), static_cast<unsigned>(state.battle_stat[1]),
                  static_cast<unsigned>(state.battle_stat[2]), static_cast<unsigned>(state.battle_stat[3]),
                  static_cast<unsigned>(state.battle_stat[4]), static_cast<unsigned>(state.battle_stat[5]));
      }
    }
    draw();
  } else if (k == '\n' || k == ' ') { if (state.screen == LocalScreen::Settings && state.cursor != 7) { g_reset_armed = false; } if (state.screen == LocalScreen::Settings && state.cursor == 0) {
      g_sound = !g_sound;
      beep();
      save_pets();
    } else if (state.screen == LocalScreen::Settings && state.cursor == 1) {
      g_display_brightness = static_cast<std::uint8_t>(g_display_brightness == 255 ? 160 : (g_display_brightness == 160 ? 80 : 255));
      apply_display_brightness();
    } else if (state.screen == LocalScreen::Settings && state.cursor == 2) {
      g_led_enabled = !g_led_enabled;
      if (!g_led_enabled) {
        g_led_event = LedEvent::None;
        if (M5.Led.isEnabled()) M5.Led.setAllColor(0, 0, 0);
      }
      g_led_last_color = -1;
      save_settings();
      apply_display_brightness();
    } else if (state.screen == LocalScreen::Settings && state.cursor == 3) { save_pets(); } else if (state.screen == LocalScreen::Settings && state.cursor == 4) { save_info(); } else if (state.screen == LocalScreen::Settings && state.cursor == 7) { if (!g_reset_armed) { g_reset_armed = true; log_event("reset armed"); } else { reset_progress(); }
    } else if (state.screen == LocalScreen::Settings && state.cursor == 6) { state.screen = LocalScreen::Backdrops; g_backdrop_cursor = g_bg_index; draw(); } else if (state.screen == LocalScreen::Settings && state.cursor == 5) { g_debug = !g_debug; if (g_debug) debug_dump(); } else if (state.screen == LocalScreen::Home) {
      // A Digitama has nothing to eat, train or fight with yet. The model refuses
      // these actions anyway; saying so is better than a screen that ignores Enter.
      // Care and training stay shut for an egg. The battle menu does NOT: it also
      // holds the partner screen and the settings, and blocking it made the partner
      // impossible to choose at all.
      // Icon 1 is feed, 2 training, 3 battle. Feeding is always open; training and battle
      // wait until the pet is past Baby, and the egg cannot be fed at all.
      const bool egg_any = state.stage == 0 && state.home_icon >= 1 && state.home_icon <= 3;
      const bool baby_battle = state.stage >= 1 && state.stage <= 2 && state.home_icon == 3;
      if (egg_any || baby_battle) {
        set_message(state.stage == 0 ? "EGG: not yet" : "BABY: battle later", 1200);
        beep();
      } else {
        digiadv::select_home_icon(state);
      }
    } else if (state.screen == LocalScreen::Registry) {
      // The Registry is its own list now, so Enter opens the sheet for the selected
      // form. Sending the player into the catalogue was a leftover from when the
      // Registry was a static card with nothing to select.
      const char* picked = digiadv::kSpeciesCatalog[state.catalog_cursor].name;
      g_ref_origin = LocalScreen::Registry;
      if (open_reference(picked)) state.screen = LocalScreen::Reference;
    } else if (state.screen == LocalScreen::Library) {
      if (state.cursor == 0) {
        state.cursor = 0;
        state.screen = LocalScreen::Catalog;
      } else if (state.cursor == 1) {
        g_partner_origin = LocalScreen::Library;
        state.cursor = 0;
        state.screen = LocalScreen::Partner;
      } else {
        state.cursor = 0;
        g_guide_detail = false;
        state.screen = LocalScreen::Guide;
      }
    } else if (state.screen == LocalScreen::Catalog) { const char* picked = digiadv::kSpeciesCatalog[state.catalog_cursor].name; g_ref_origin = LocalScreen::Catalog; if (open_reference(picked)) state.screen = LocalScreen::Reference; } else if (state.screen == LocalScreen::BattleMenu && state.cursor == 1) { link_ui.phase = 0; link_ui.cursor = 0; state.screen = LocalScreen::Link; } else if (state.screen == LocalScreen::BattleMenu) { if (state.cursor == 0 && state.stage > 2 && state.hp > 0 && !state.injured && state.energy > 0 && !state.battle_active) { const std::uint32_t entropy = esp_random(); state.rng_state = entropy ? entropy : 0x2545F491u; } digiadv::select_current(state); } else if (state.screen == LocalScreen::Care) { const auto before = state.care_actions; digiadv::select_current(state); if (state.care_actions != before) { beep_twice(); save_pets(); } } else if (state.screen == LocalScreen::TrainingMenu) { digiadv::select_current(state); if (state.screen == LocalScreen::TrainingGame) { state.training_ready = true; g_agility_tilt_calibrated = false; g_agility_last_tilt_step_ms = 0; save_pets(); } } else if (state.screen == LocalScreen::BattleMenu || state.screen == LocalScreen::Wifi || state.screen == LocalScreen::Shop || state.screen == LocalScreen::Bag) { if (state.screen == LocalScreen::Shop) { if (digiadv::shop_buy(state, state.bag_item, g_shop_quantity)) { log_event("buy %u %s", static_cast<unsigned>(g_shop_quantity), digiadv::kItems[state.bag_item].name); beep_twice(); save_pets(); } } else if (state.screen == LocalScreen::Bag) { if (digiadv::use_item(state, state.bag_item)) { log_event("use %s", digiadv::kItems[state.bag_item].name); beep_twice(); save_pets(); } } else digiadv::select_current(state); } else if (state.screen == LocalScreen::TrainingGame) { if (state.training_finished) { const auto energy_before = state.energy; digiadv::training_begin(state); state.training_ready = true; if (state.energy != energy_before) save_pets(); } else digiadv::training_action(state, millis()); } else if (state.screen == LocalScreen::BattleGame) {
      if (g_battle_command == digiadv::BattleCommand::Skill && state.skill_charges == 0) {
        set_message("NO SKILL CHARGES - REST TO REFILL", 1500);
      } else {
        const bool battle_was_active = state.battle_active;
        if (!battle_was_active) capture_battle_rollback(state);
        digiadv::battle_action(state, g_battle_command);
        if (!battle_was_active && !state.battle_active) g_battle_rollback.valid = false;
        if (battle_was_active && !state.battle_active) {
          save_pets();
          g_battle_rollback.valid = false;
        }
      }
    } } draw(); }
void keyboard() { const auto s = M5Cardputer.Keyboard.keysState();
  const bool key_event = M5Cardputer.Keyboard.isChange() && M5Cardputer.Keyboard.isPressed();
  const bool link_text_entry = state.screen == LocalScreen::Link && link_ui.phase == 4;
  // Use the Cardputer's printed directional keys directly, without Fn.
  // The installed component exposes their base/shift characters rather than
  // arrow HID usages: ; = up, , = left, . = down, / = right.
  const bool arrow_up = M5Cardputer.Keyboard.isKeyPressed(';') || M5Cardputer.Keyboard.isKeyPressed(':');
  const bool arrow_left = M5Cardputer.Keyboard.isKeyPressed(',') || M5Cardputer.Keyboard.isKeyPressed('<');
  const bool arrow_down = M5Cardputer.Keyboard.isKeyPressed('.') || M5Cardputer.Keyboard.isKeyPressed('>');
  const bool arrow_right = M5Cardputer.Keyboard.isKeyPressed('/') || M5Cardputer.Keyboard.isKeyPressed('?');
  if (key_event) {
    g_last_key_activity_ms = millis();
    // Keep event alerts visible until the owner acknowledges one with any key.
    acknowledge_event_led();
    if (g_display_off) set_display_off(false);
    bool ctrl_l = false;
    if (s.ctrl) {
      for (const auto c : s.word) if (c == 'L' || c == 'l') ctrl_l = true;
    }
    if (ctrl_l) {
      g_keys_locked = !g_keys_locked;
      g_unlock_notice_until = millis() + 2000;
      draw();
      return;
    }
    if (g_keys_locked) {
      g_unlock_notice_until = millis() + 2000;
      draw();
      return;
    }
  }
  const bool enter_pressed = s.enter && !enter_down;
  const bool space_pressed = s.space && !space_down;
  const bool space_released = space_down && !s.space;
  const bool strength_active = state.screen == LocalScreen::TrainingGame &&
      state.training_mode == TrainingMode::Strength && !state.training_finished;
  const bool defense_active = state.screen == LocalScreen::TrainingGame &&
      state.training_mode == TrainingMode::Defense && !state.training_finished;

  // Strength is a hold-and-release action. Enter was already polled as a held
  // state, but Space only reached the press-event path; detect its edges directly
  // so a release is not lost when another key is held at the same time.
  if (strength_active && enter_down && !s.enter) {
    digiadv::training_release(state, millis());
    draw();
  }
  if (strength_active && space_pressed) {
    digiadv::training_action(state, millis());
    draw();
  }
  if (strength_active && space_released) {
    digiadv::training_release(state, millis());
    draw();
  }
  // Defense is a one-press timing action. Read Space's stable state edge directly,
  // instead of relying on keysState().word's transient character event.
  if (defense_active && space_pressed) {
    digiadv::training_action(state, millis());
    draw();
  }
  enter_down = s.enter;
  space_down = s.space;

  // Agility steering is a held velocity: poll stable key state every loop,
  // including neutral, so release stops immediately. Fn+comma/period are the
  // printed left/down arrows; Fn+slash is the printed right arrow. A/D remain
  // alternate steering keys.
  if (state.screen == LocalScreen::TrainingGame &&
      state.training_mode == TrainingMode::Agility && !state.training_finished) {
    bool left_held = arrow_left || M5Cardputer.Keyboard.isKeyPressed('a') ||
                     M5Cardputer.Keyboard.isKeyPressed('A');
    bool right_held = arrow_right || M5Cardputer.Keyboard.isKeyPressed('d') ||
                      M5Cardputer.Keyboard.isKeyPressed('D');
    const int direction = left_held == right_held ? 0 : (left_held ? -1 : 1);
    const bool changed = direction != g_agility_keyboard_direction;
    g_agility_keyboard_direction = direction;
    digiadv::training_move(state, direction);
    if (changed) {
      g_agility_last_keyboard_step_ms = millis();
      draw();
    }
  } else {
    g_agility_last_keyboard_step_ms = 0;
    g_agility_keyboard_direction = 0;
  }

  if (!key_event) return;
  // Direction legends share physical keys with punctuation needed in network
  // fields (IP separators, port colon, and SSID/password symbols). In the text
  // editor, preserve the character stream instead of translating it to WASD.
  if (!link_text_entry) {
    if (arrow_up) key('w');
    else if (arrow_down) key('s');
    else if (arrow_left) key('a');
    else if (arrow_right) key('d');
  }
  for (const auto k : s.hid_keys) {
    if (k == kHidEscape) key(27);
    else if (k == kHidBackspace) key(8);
    else if (k == 0x2b) key('\t');
  }
  for (const auto k : s.word) {
    if (k == '`' || k == '~') key(27);
    else if (k == ';' || k == ':' || k == ',' || k == '<' ||
             k == '.' || k == '>' || k == '/' || k == '?') {
      if (link_text_entry) key(k);
    }
    else if ((k == 's' || k == 'S') && (state.screen == LocalScreen::Care || state.screen == LocalScreen::Bag)) key('S');
    else if (k == ' ' && state.screen == LocalScreen::TrainingGame &&
             (state.training_mode == TrainingMode::Strength ||
              state.training_mode == TrainingMode::Defense) && !state.training_finished) {
      // The stable press edge above handled this, including the ready-screen transition.
    } else key(k);
  }
  if (s.enter && enter_pressed) key('\n');
}
}  // namespace

extern "C" void app_main() { printf("\n[BOOT] app_main enter\n"); fflush(stdout);
  initArduino();
  printf("[BOOT] arduino init done\n"); fflush(stdout);
  auto cfg = M5.config(); M5Cardputer.begin(cfg, true);
  if (M5.Led.isEnabled()) {
    M5.Led.setBrightness(255);
    M5.Led.setAllColor(0, 0, 0);
    ESP_LOGI("digiadv", "RGB LED ready (count=%u, board=%s)",
             static_cast<unsigned>(M5.Led.getCount()), board_name());
  } else {
    ESP_LOGW("digiadv", "RGB LED unavailable (board=%s)", board_name());
  }
  printf("[BOOT] M5 begin done\n"); fflush(stdout);
  digiadv::g_model_log_training = log_training_award;  // awards land in the SD log
  // A save whose stat outgrew its own pool is recorded where it can be read later,
  // instead of only being visible in the console while somebody is looking.
  digiadv::g_model_stat_note = [](std::uint8_t stat, unsigned value, unsigned base, unsigned pool) {
    static const char* kNames[6] = {"LIFE", "MEL ATK", "MEL DEF", "RNG ATK", "RNG DEF", "SPEED"};
    log_event("save: %s %u exceeds base %u + pool %u", stat < 6 ? kNames[stat] : "?",
              value, base, pool);
  };
  M5Cardputer.Display.setRotation(0); apply_display_brightness();
  g_last_key_activity_ms = millis();
  printf("[BOOT] display on\n"); fflush(stdout);
  ui.createSprite(M5Cardputer.Display.width(), M5Cardputer.Display.height());
  printf("[BOOT] canvas ready\n"); fflush(stdout);  // Give the model its own line as the last-resort evolution target.
  digiadv::set_evolution_fallback(digiadv::kOriginalLineNames, 7);
  board_report();
  const SdPins sd = sd_pins();
  ESP_LOGI("digiadv", "sd sck=%d miso=%d mosi=%d cs=%d", sd.sck, sd.miso, sd.mosi, sd.cs);
  SPI.begin(sd.sck, sd.miso, sd.mosi, sd.cs);
  // Two speeds: cards that dislike 25 MHz are common enough that a failed mount
  // must not leave the app without sprites. A second attempt at 10 MHz costs
  // nothing when the first one works.
  sprite.sd_available = SD.begin(sd.cs, SPI, 25000000);
  int sd_mhz = sprite.sd_available ? 25 : 0;
  if (!sprite.sd_available) {
    SD.end();
    sprite.sd_available = SD.begin(sd.cs, SPI, 10000000);
    if (sprite.sd_available) sd_mhz = 10;
    ESP_LOGI("digiadv", "sd retry at 10 MHz -> %s", sprite.sd_available ? "ok" : "failed");
  }
  g_sd_mhz = sd_mhz;
  // The SD log is the only place a player can read which firmware is running, and a
  // build mismatch has already been mistaken for an unfixed bug. Fingerprint plus save
  // version identify the image exactly.
  // Two short lines instead of one long one: a log body is capped at 64 bytes and a
  // truncated stamp is worse than none, because it looks like a different build.
  log_event("boot fp=0x%08lX save=%u eggs=%u",
            static_cast<unsigned long>(digiadv::kExpectedBuildFingerprint),
            static_cast<unsigned>(digiadv::kSaveVersion),
            static_cast<unsigned>(digiadv::egg_count()));
  log_event("build %s %s", __DATE__, __TIME__);

  ESP_LOGI("digiadv", "sd mount at 25 MHz -> %s", sprite.sd_available ? "ok" : "failed");
  // One-time card inventory: "pictures do not load" is nearly always a path or layout
  // problem, and reading it off the log beats guessing from the screen.
  if (sprite.sd_available) {
    const char* dirs[] = {"/DigiADV", "/DigiADV/sprites"};
    for (const char* dir : dirs) {
      File d = SD.open(dir);
      int files = 0, shown = 0;
      if (!d) {
        ESP_LOGW("digiadv", "sd: %s missing", dir);
        continue;
      }
      for (File e = d.openNextFile(); e && shown < 4; e = d.openNextFile()) {
        ESP_LOGI("digiadv", "sd: %s/%s%s", dir, e.name(), e.isDirectory() ? "/" : "");
        ++shown;
        ++files;
      }
      d.close();
      ESP_LOGI("digiadv", "sd: %s -> %s (%d+ entries)", dir, files ? "ok" : "empty", files);
    }
  }
  // Backgrounds: a reader that trusts only the magic still loads a stale file with a
  // different layout and paints noise, so the size is checked too. Report what the card
  // holds for the selected scene only; forty-two scenes would flood the log.
  if (sprite.sd_available) {
    const bd::Scene& scene = bd::kScenes[g_bg_index % kBgCount];
    char bp[72];
    snprintf(bp, sizeof(bp), "/DigiADV/backgrounds/%s.bin", scene.slug);
    File bf = SD.open(bp, FILE_READ);
    if (!bf) {
      ESP_LOGW("digiadv", "bgchk %s: missing", scene.slug);
    } else {
      std::uint8_t hdr[16] = {0};
      bf.read(hdr, sizeof(hdr));
      const std::size_t total = bf.size();
      bf.close();
      ESP_LOGI("digiadv", "bgchk %s: size=%u magic=%c%c%c%c w=%u h=%u",
               scene.slug, static_cast<unsigned>(total), hdr[0], hdr[1], hdr[2], hdr[3],
               static_cast<unsigned>(hdr[6] | (hdr[7] << 8)),
               static_cast<unsigned>(hdr[8] | (hdr[9] << 8)));
    }
  }
  load_pets();
  // Cosmetic randomness must vary across reboots without advancing gameplay RNG.
  state.pet_walk_rng = esp_random();
  partner.pet_walk_rng = esp_random();
  // The saved background index is applied after the card is mounted and after the
  // save is read, so the choice survives a reboot.
  bool bg_ok = false;
  for (int attempt = 0; attempt < 3 && !bg_ok; ++attempt) {
    bg_ok = bg_load(g_bg_index, bg_night());
    if (!bg_ok) delay(150);
  }
  if (bg_ok) {
    ESP_LOGI("digiadv", "background %s", bg_name(g_bg_index));
  }
  link_load_config();
  draw();
  // Bring-up aid: the boot report is repeated a few times in the first minute,
  // because the USB console only receives what a host is attached to hear, and on
  // this chip a plain serial open can knock the board back into download mode — so
  // the window has to survive a late attach. Four lines, then silence.
  static std::uint8_t boot_reports = 0;
  static std::uint32_t next_report_ms = 3000;
  while (true) { M5Cardputer.update(); keyboard(); update_display_idle(); link_tick(); tick_event_led(); tick_alert_beeps();
    // A pet with no form and no egg chosen needs a Digitama: this is the first
    // boot and every death.
    if (!g_evo.active && state.stage == 0 && state.species == nullptr &&
        state.screen != LocalScreen::EggSelect) {
      state.cursor = state.origin_egg_id < digiadv::egg_count()
          ? state.origin_egg_id : 0;
      state.screen = LocalScreen::EggSelect;
      draw();
    }
    // A run in progress must not be cut, but any other screen can give way to the
    // sequence: otherwise an evolution that landed in a menu stayed invisible until the
    // player happened to walk back to Home.
    const bool session_screen = state.screen == LocalScreen::BattleGame ||
        state.screen == LocalScreen::TrainingGame || state.screen == LocalScreen::Link;
    if (g_evo.active && !g_evo.started && !session_screen) {
      if (state.screen != LocalScreen::Home) state.screen = LocalScreen::Home;
      g_evo.started = true;
      g_evo.start_ms = millis();
      draw();
    }
    if (g_evo.active && g_evo.started) {
      draw();
      delay(16);
      continue;
    }
    if (boot_reports < 4 && millis() >= next_report_ms) {
      ESP_LOGI("digiadv", "partner=%s active=%d", partner.species ? partner.species : "-",
               partner_active ? 1 : 0);
      ESP_LOGI("digiadv", "board=%s flash=%uMB psram=%uMB heap=%u sd=%s", board_name(),
               static_cast<unsigned>(ESP.getFlashChipSize() / (1024 * 1024)),
               static_cast<unsigned>(ESP.getPsramSize() / (1024 * 1024)),
               static_cast<unsigned>(ESP.getFreeHeap()), sprite.sd_available ? "ok" : "absent");
      ++boot_reports;
      next_report_ms = millis() + (boot_reports == 1 ? 6000u
                                   : boot_reports == 2 ? 12000u : 25000u);
    }
      // The stage clock must run on every screen: the device ages the pet while
      // the training menu is open too (observed on the 育成状态 page).
      if (!state.paused && millis() - last_evo_ms >= kFramePeriodMs) {
        const auto evo_dt = static_cast<std::uint32_t>(millis() - last_evo_ms);
        last_evo_ms = millis();
        // Death rules are documented on the device help page. Injury limits use
        // the owner-set threshold: 12 through Stage III, then 20 from Stage IV.
        // The egg follows the Pendulum trait conditions.
        constexpr auto kEggProduct = digiadv::EggProduct::PendulumColor;
        const auto cause = digiadv::death_cause(state, kEggProduct);
        if (cause != digiadv::DeathCause::None) {
          char dying_species[28] = {0};
          const auto dying_stage = state.stage;
          // Old saves and console-built pets have no recorded lineage; resolve the egg
          // from the species so the death screen forms the Digitama actually chosen
          // instead of the generic built-in egg.
          std::uint8_t dying_egg_id = state.origin_egg_id;
          if (dying_egg_id >= digiadv::egg_count()) dying_egg_id = digiadv::egg_id_for_species(state.species);
          const char* cause_name = cause == digiadv::DeathCause::Injuries ? "injuries" :
              cause == digiadv::DeathCause::StarvationCount ? "starvation-count" :
              cause == digiadv::DeathCause::InjuredTooLong ? "injured-too-long" :
              cause == digiadv::DeathCause::Neglect ? "neglect" : "unknown";
          if (state.species) snprintf(dying_species, sizeof(dying_species), "%s", state.species);
          const char* egg_name = dying_egg_id < digiadv::egg_count()
              ? digiadv::egg_name_at(dying_egg_id) : "unknown";
          led_event(LedEvent::Death);
          log_event("death cause=%s stage=%u species=%s injuries=%u starve_ms=%lu injured_ms=%lu hearts=%u/%u egg=%s sd=%u",
                    cause_name, static_cast<unsigned>(dying_stage),
                    dying_species[0] ? dying_species : "-",
                    static_cast<unsigned>(state.injuries),
                    static_cast<unsigned long>(state.starving_ms),
                    static_cast<unsigned long>(state.injured_ms),
                    state.hunger_hearts, state.strength_hearts, egg_name,
                    sprite.sd_available ? 1u : 0u);
          // Why a trait was not granted is impossible to read after the fact without
          // these numbers: the canon needs 48 hours in the final form and a 60% ratio.
          const std::uint32_t form_hours = state.stage_timer_ms / 3600000u;
          const std::uint32_t ratio = digiadv::win_ratio_permille(state);
          digiadv::dye_and_reset(state, kEggProduct);
          log_event("trait stage=%u hours=%lu ratio=%lu pending=%u egg=%u bonus=%u",
                    static_cast<unsigned>(dying_stage),
                    static_cast<unsigned long>(form_hours),
                    static_cast<unsigned long>(ratio),
                    state.traited_egg_pending ? 1u : 0u,
                    static_cast<unsigned>(state.traited_egg_id),
                    static_cast<unsigned>(state.traited_egg_bonus));
          beep_forced();          // death beeps even with sound off
          state.screen = LocalScreen::Home;
          state.cursor = 0;
          evo_enqueue(dying_species, "", 0, true, dying_egg_id);
          save_pets();          // new egg and trait are durable before the animation
        }
        static std::uint32_t last_debug_ms = 0;
        if (g_debug && millis() - last_debug_ms >= 2000u) {
          last_debug_ms = millis();
          debug_dump();
        }
        static std::uint32_t last_lifetime_ms = 0;
        if (millis() - last_lifetime_ms >= 1000u) {
          last_lifetime_ms = millis();
          update_lifetime_achievements();
        }
        static std::uint32_t last_save_ms = 0;
        if (millis() - last_save_ms >= 30000u) {
          last_save_ms = millis();
          save_pets();
        }
        // Real CPU battles are live (digiadv_battle.cpp), so the Digivice ratio
        // gate is enabled: stage V now needs 15 battles in the current form and
        // a win ratio that is rolled as a chance, exactly as the guide states.
        // The device's own help table has no battle column, so this is the one
        // place where the canonical rule augments it, by owner decision.
        constexpr auto kWinRatio = digiadv::WinRatioModel::Digivice;
        // Evolution now changes the form, so it has to be noticed: capture the
        // species before the tick and start the sequence when it moved.
        char species_before[28] = {0};
        if (state.species != nullptr) {
          snprintf(species_before, sizeof(species_before), "%s", state.species);
        }
        digiadv::tick_evolution(state, evo_dt, kWinRatio,
                                digiadv::evolution_min_battles(state.stage, kWinRatio));
        if (state.species != nullptr && strcmp(species_before, state.species) != 0) {
          evo_enqueue(species_before, state.species, state.stage);
          led_event(LedEvent::Evolution);
          log_event("evolved %s -> %s", species_before, state.species);
          save_pets();
          beep_forced_twice();
          if (g_evo.active) { draw(); continue; }
        }
        // An egg hatches on its own clock; without this the pet would stay an
        // egg forever after a death.
        // The chosen Digitama decides what hatches; a fixed name here was why every
        // egg produced the same Baby.
        // The second pet hatches on its own clock; without this it would sit as an
        // egg forever, because only the active pet was ticked.
        if (partner_active && partner.stage == 0 && partner.species != nullptr) {
          char partner_hatch_from[28] = {0};
          snprintf(partner_hatch_from, sizeof(partner_hatch_from), "%s", partner.species);
          if (digiadv::tick_hatch(partner, evo_dt, digiadv::egg_hatch_target(partner.species))) {
            log_event("partner hatched %s", partner.species);
            evo_enqueue(partner_hatch_from, partner.species, partner.stage, false, 0xFF, true);
            led_event(LedEvent::Evolution);
            static char hatch_notice[40];
            snprintf(hatch_notice, sizeof(hatch_notice), "P2 HATCHED: %s", partner.species);
            set_message(hatch_notice, 6000);
            beep_forced_twice();
            save_pets();
          }
        }
        if (state.stage == 0) {
          char hatch_from[28] = {0};
          if (state.species != nullptr) {
            snprintf(hatch_from, sizeof(hatch_from), "%s", state.species);
          }
          if (digiadv::tick_hatch(state, evo_dt, digiadv::egg_hatch_target(state.species))) {
            led_event(LedEvent::Evolution);
            log_event("hatched %s", state.species ? state.species : "-");
            // The egg -> Baby change is an evolution as far as the screen is
            // concerned: without this the hatch happened silently.
            if (state.species != nullptr) {
              evo_enqueue(hatch_from[0] != '\0' ? hatch_from : state.species,
                          state.species, state.stage);
              beep_forced_twice();
              save_pets();
              if (g_evo.active) { draw(); continue; }
            }
          }
        }
        // Needs decay on the same clock. The call light and the care mistakes it
        // produces both live here, so neglecting the pet now has consequences.
        const bool was_calling = digiadv::needs_calling(state);
        const auto energy_before_needs_tick = state.energy;
        const auto partner_energy_before_needs_tick = partner.energy;
        digiadv::tick_needs(state, evo_dt);
        digiadv::tick_sleep(state, evo_dt);
        digiadv::tick_death_clock(state, evo_dt);
        // Status is a mostly static page, but energy can change here without any
        // input event (passive drain or sleep recovery). Redraw as soon as the
        // displayed value changes instead of relying on an unrelated screen event.
        if (!was_calling && digiadv::needs_calling(state)) { beep(); led_event(LedEvent::Need); }  // alarm
        // Stamina ran out — by decay, by a training session or by a battle: the model
        // has already laid the pet down, and the blue light says why. It follows the
        // state rather than the single transition, so it is still there for whoever
        // looks at the device after the pet has dozed off; sleep restoring the first
        // point a minute later used to clear it before anyone saw it.
        if (stamina_exhausted()) {
          if (g_led_event != LedEvent::Tired) {
            led_event(LedEvent::Tired);
            log_event("stamina empty: sleeping=%d, led=%d", state.sleeping ? 1 : 0,
                      M5.Led.isEnabled() ? 1 : 0);
          }
        } else if (g_led_event == LedEvent::Tired) {
          g_led_event = LedEvent::None;
        }
        // Anyone met in the arena joins the catalogue; its evolution data stays
        // locked until the player raises it (or evolves into it).
        if (state.battle_active && state.battle_enemy_name[0] != '\0' &&
            mark_species_met(state.battle_enemy_name))
          save_egg_unlocks();
        if (link_ui.phase == 2 && link_ui.session.peer_known &&
            mark_species_met(digiadv::kBattleForms[link_ui.session.peer.form_index].name))
          save_egg_unlocks();
        // Out of stamina: the fight or the run that spent it finishes first, then the
        // pet is taken home (where it is already asleep). Nothing is cut mid-session.
        if (state.energy == 0 && !g_evo.active) {
          const bool session_running = state.screen == LocalScreen::BattleGame ||
              state.screen == LocalScreen::TrainingGame;
          if (!session_running && state.screen != LocalScreen::Home) {
            state.screen = LocalScreen::Home;
            log_event("stamina empty: back home to sleep");
            draw();
          }
        }
        if (partner_active) {
          // Everything the active pet can report has to be reported for the second one
          // too: a call light nobody sees is a care mistake nobody can prevent, and an
          // exhausted pet that falls asleep silently looks like a bug.
          const bool partner_was_calling = digiadv::needs_calling(partner);
          const std::uint8_t partner_energy_before = partner.energy;
          digiadv::tick_needs(partner, evo_dt);
          digiadv::tick_sleep(partner, evo_dt);
          digiadv::tick_death_clock(partner, evo_dt);
          if (!partner_was_calling && digiadv::needs_calling(partner)) {
            beep();
            led_event(LedEvent::Need);
            set_message("P2 NEEDS CARE", 6000);
            log_event("partner calling");
          }
          if (partner_energy_before > 0 && partner.energy == 0) {
            led_event(LedEvent::Tired);
            set_message("P2 IS TIRED: RESTING", 6000);
            log_event("partner stamina empty");
          }
          // The second pet dies on its own clock as well. Without this check it was
          // immortal: its health clocks ran, but nothing ever asked whether it died.
          const auto partner_cause = digiadv::death_cause(partner, kEggProduct);
          if (partner_cause != digiadv::DeathCause::None) {
            char partner_species[28] = {0};
            if (partner.species != nullptr)
              snprintf(partner_species, sizeof(partner_species), "%s", partner.species);
            std::uint8_t partner_egg = partner.origin_egg_id;
            if (partner_egg >= digiadv::egg_count())
              partner_egg = digiadv::egg_id_for_species(partner.species);
            const char* cause_name = partner_cause == digiadv::DeathCause::Injuries ? "injuries" :
                partner_cause == digiadv::DeathCause::StarvationCount ? "starvation-count" :
                partner_cause == digiadv::DeathCause::InjuredTooLong ? "injured-too-long" : "unknown";
            const std::uint32_t form_hours = partner.stage_timer_ms / 3600000u;
            const std::uint32_t ratio = digiadv::win_ratio_permille(partner);
            log_event("partner death cause=%s stage=%u species=%s hours=%lu ratio=%lu",
                      cause_name, static_cast<unsigned>(partner.stage),
                      partner_species[0] ? partner_species : "-",
                      static_cast<unsigned long>(form_hours),
                      static_cast<unsigned long>(ratio));
            digiadv::dye_and_reset(partner, kEggProduct);
            log_event("partner trait pending=%u egg=%u bonus=%u",
                      partner.traited_egg_pending ? 1u : 0u,
                      static_cast<unsigned>(partner.traited_egg_id),
                      static_cast<unsigned>(partner.traited_egg_bonus));
            evo_enqueue(partner_species, "", 0, true, partner_egg, true);
            led_event(LedEvent::Death);
            beep_forced();
            set_message("P2 DIED: DIGITAMA FORMED", 8000);
            // The slot is emptied instead of silently holding a pet with no form; a new
            // partner Digitama is picked from Library -> Partner.
            partner_active = false;
            save_pets();
            if (g_evo.active) { draw(); continue; }
          }
        }
        const bool status_energy_changed = g_status_view_partner && partner_active
            ? partner.energy != partner_energy_before_needs_tick
            : state.energy != energy_before_needs_tick;
        if (state.screen == LocalScreen::StatusPage && status_energy_changed)
          draw();
        // The partner ages on the same clock, otherwise it could never reach a
        // stage a Jogress requires.
        if (partner_active) {
          char partner_before[28] = {0};
          if (partner.species != nullptr)
            snprintf(partner_before, sizeof(partner_before), "%s", partner.species);
          digiadv::tick_evolution(partner, evo_dt, kWinRatio,
                                  digiadv::evolution_min_battles(partner.stage, kWinRatio));
          // The second pet evolves on the same clock; without this its change was
          // silent, and when both aged at once only one animation was ever seen.
          if (partner.species != nullptr && partner_before[0] != '\0' &&
              strcmp(partner_before, partner.species) != 0) {
            evo_enqueue(partner_before, partner.species, partner.stage, false, 0xFF, true);
            log_event("partner evolved %s -> %s", partner_before, partner.species);
            // The animation is full screen and only starts from Home, so the second pet
            // could change form while the player was elsewhere and look like nothing
            // happened. The LED fires either way, and a toast survives the wait.
            led_event(LedEvent::Evolution);
            // set_message stores the pointer, so the text has to outlive this frame.
            static char notice[40];
            snprintf(notice, sizeof(notice), "P2 EVOLVED: %s", partner.species);
            set_message(notice, 6000);
            save_pets();
            beep_forced_twice();
            if (!g_evo.started) { draw(); continue; }
          }
        }
      }
      // Smooth action effects use a short frame interval; otherwise retain the
      // light idle-sprite cadence used by the original battle view.
      const std::uint32_t battle_frame_ms = g_battle_visual.animating ? 30u : 600u;
      if (!state.paused && state.screen == LocalScreen::BattleGame &&
          millis() - last_battle_ms >= battle_frame_ms) {
        last_battle_ms = millis();
        draw();
      }
      if (!state.paused && state.screen == LocalScreen::Home && millis() - last_home_ms >= kHomePeriodMs) { last_home_ms = millis();
          const std::uint32_t now_ms = millis();
          if (g_dirt_cleaning && now_ms - g_dirt_clean_start_ms >= kDirtCleanMs) {
            g_dirt_cleaning = false;
            g_dirt[0] = 0;
            g_dirt[1] = 0;
            g_dirt_next_ms[0] = 0;
            g_dirt_next_ms[1] = 0;
            save_dirt();
            log_event("cleaned");
            set_message("ENVIRONMENT CLEANED", 1500);
            beep();
          }
          // The owner supplied an original-device capture: add the reconstructed
          // pile immediately at its final pose; no spawn animation is used.
          // Each pet soils its own half on its own clock. A sleeping pet does not soil,
          // but it no longer stops the other one either.
          for (int slot = 0; slot < 2; ++slot) {
            if (slot == 1 && !partner_active) break;
            digiadv::LocalState& pet = slot == 0 ? state : partner;
            if (g_dirt_cleaning || pet.stage == 0 || g_dirt[slot] >= kDirtMax) continue;
            const std::uint32_t jitter =
                ((now_ms + static_cast<std::uint32_t>(slot) * 7919u) * 1103515245u + 12345u) >> 8;
            const std::uint32_t wait = kDirtMinMs + jitter % (kDirtMaxMs - kDirtMinMs);
            if (g_dirt_next_ms[slot] == 0) g_dirt_next_ms[slot] = now_ms + wait;
            else if (!pet.sleeping && time_reached(now_ms, g_dirt_next_ms[slot])) {
              ++g_dirt[slot];
              save_dirt();
              log_event("droppings slot=%d count=%u", slot,
                        static_cast<unsigned>(g_dirt[slot]));
              if (slot == 1) {
                // The whole point of the split: a mess in the second half has to be
                // noticeable while the first pet is the one on screen. The floor has
                // its own violet indication (LedEvent::None + dirt), so the amber
                // hunger blink must not be borrowed for it.
                set_message("P2 MESSED THE FLOOR", 4000);
              }
              // Filling a half is one care mistake for its owner, not one per later event.
              if (g_dirt[slot] >= kDirtMax) {
                if (pet.mistakes < 255) ++pet.mistakes;
                save_pets();
                log_event("dirty floor slot=%d: care mistake %u", slot,
                          static_cast<unsigned>(pet.mistakes));
                set_message(slot == 0 ? "DIRTY FLOOR: -1 CONDITION"
                                      : "P2 DIRTY FLOOR: -1 CONDITION", 2500);
              }
              g_dirt_next_ms[slot] = now_ms + wait;
            }
          }
          if (partner_active) {
            digiadv::tick_home(state, kHomePeriodMs, 8 * 1000, 64 * 1000);
            digiadv::tick_home(partner, kHomePeriodMs, 136 * 1000, 184 * 1000);
          } else {
            digiadv::tick_home(state, kHomePeriodMs);
          }
          if (sprite.sd_available) cardputer_test::next_frame(sprite);
          draw();
        }
    else if (!state.paused && state.screen == LocalScreen::TrainingGame &&
             millis() - last_training_ms >= kTrainingPeriodMs) {
      const auto now = millis();
      const auto elapsed = now - last_training_ms;
      last_training_ms = now;
      const bool was_settled = state.training_settled;
      digiadv::training_update(state, elapsed);
      // Settlement updates battle_stat and the EV pool. Persist at the exact
      // transition; the result screen's SAVED label means settled, not merely
      // visible in RAM.
      if (!was_settled && state.training_settled) save_pets();
      draw();
    }
    else if (!state.paused && millis() - last_frame_ms >= kFramePeriodMs) { last_frame_ms = millis(); draw(); }
    if (g_dirt_cleaning && state.screen == LocalScreen::Home &&
        millis() - last_dirt_animation_ms >= kDirtAnimationFrameMs) {
      last_dirt_animation_ms = millis();
      draw();
    }
    // Keep the training clock anchored while outside the mini-game (or paused),
    // so entering/resuming doesn't inherit a stale multi-second delta.
    if (state.screen != LocalScreen::TrainingGame || state.paused) last_training_ms = millis();
delay(5); } }
