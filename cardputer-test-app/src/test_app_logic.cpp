#include "test_app_logic.h"

namespace cardputer_test {

void next_species(AppState& state) {
  state.species_index = static_cast<std::uint8_t>((state.species_index + 1) % sequence_count());
  state.frame_index = 0;
}

void previous_species(AppState& state) {
  state.species_index = static_cast<std::uint8_t>(
      (state.species_index + sequence_count() - 1) % sequence_count());
  state.frame_index = 0;
}

void next_frame(AppState& state) {
  const auto count = kSequences[state.species_index].frame_count;
  state.frame_index = static_cast<std::uint8_t>((state.frame_index + 1) % count);
}

void toggle_pause(AppState& state) { state.paused = !state.paused; }

}  // namespace cardputer_test

#ifdef TEST_APP_HOST
#include <cassert>
#include <iostream>

int main() {
  using namespace cardputer_test;
  AppState state;
  assert(sequence_count() == 5);
  assert(state.species_index == 0 && state.frame_index == 0);
  for (int i = 0; i < 10; ++i) next_frame(state);
  assert(state.frame_index == 0);
  next_species(state);
  assert(state.species_index == 1 && state.frame_index == 0);
  previous_species(state);
  assert(state.species_index == 0);
  toggle_pause(state);
  assert(state.paused);
  std::cout << "cardputer-test-app logic: PASS\n";
}
#endif

