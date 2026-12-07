#pragma once

#include <cstdint>

namespace digiadv_sd {

// Sprites on the SD card are 2 frames of 32x32 RGB565 little-endian, 4096 bytes.
constexpr int kSpriteSize = 32;
constexpr int kFrameBytes = kSpriteSize * kSpriteSize * 2;
constexpr int kFrameCount = 2;
constexpr std::uint16_t kTransparentKey = 0xF81F;

// Derives the file name the way tools/build_sd_sprites.py does: lowercase, every
// run of non-alphanumerics becomes one dash, no trailing dash. The firmware and
// the build script must agree, so this is the only place that knows the rule.
// Returns false when the name does not fit or would produce an empty slug.
bool slug_for(const char* species, char* out, int out_size);

// Path used on the card, i.e. /DigiADV/sprites/<slug>.bin
bool path_for(const char* species, char* out, int out_size);

// Reads one frame into a caller buffer of kSpriteSize*kSpriteSize words.
// Returns false when the SD is absent, the file is missing, or it is too short.
bool load_frame(const char* species, int frame, std::uint16_t* buffer);

}  // namespace digiadv_sd
