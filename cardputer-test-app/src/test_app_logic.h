#pragma once

#include <cstdint>

namespace cardputer_test {

struct SpriteSequence {
  const char* name;
  const char* frame_directory;
  std::uint8_t frame_count;
};

struct AppState {
  std::uint8_t species_index = 0;
  std::uint8_t frame_index = 0;
  bool sd_available = false;
  bool paused = false;
};

constexpr SpriteSequence kSequences[] = {
    {"Agumon", "/DigiADV/test/agumon", 10},
    {"Greymon", "/DigiADV/test/greymon", 9},
    {"MetalGreymon", "/DigiADV/test/metal-greymon-virus", 8},
    {"BlitzGreymon", "/DigiADV/test/blitz-greymon", 11},
    {"Omegamon Alter-S", "/DigiADV/test/omegamon-alter-s", 10},
};

constexpr std::uint8_t sequence_count() {
  return static_cast<std::uint8_t>(sizeof(kSequences) / sizeof(kSequences[0]));
}

void next_species(AppState& state);
void previous_species(AppState& state);
void next_frame(AppState& state);
void toggle_pause(AppState& state);

}  // namespace cardputer_test

