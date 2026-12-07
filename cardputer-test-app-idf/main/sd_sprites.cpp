#include "sd_sprites.h"

#include <SD.h>

#include <cstdio>
#include <cstring>

namespace digiadv_sd {
namespace {

constexpr const char* kRoot = "/DigiADV/sprites/";

bool is_alnum_lower(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); }

}  // namespace

bool slug_for(const char* species, char* out, int out_size) {
  if (!species || !out || out_size < 2) return false;
  int written = 0;
  bool pending_dash = false;
  for (const char* p = species; *p; ++p) {
    char c = *p;
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    if (is_alnum_lower(c)) {
      if (pending_dash && written > 0) {
        if (written + 1 >= out_size) return false;
        out[written++] = '-';
      }
      pending_dash = false;
      if (written + 1 >= out_size) return false;
      out[written++] = c;
    } else {
      // Every run of separators collapses into a single dash, and a leading run
      // must not produce one.
      pending_dash = written > 0;
    }
  }
  out[written] = '\0';
  return written > 0;
}

bool path_for(const char* species, char* out, int out_size) {
  char slug[64];
  if (!slug_for(species, slug, sizeof(slug))) return false;
  const int needed = std::snprintf(out, out_size, "%s%s.bin", kRoot, slug);
  return needed > 0 && needed < out_size;
}

bool load_frame(const char* species, int frame, std::uint16_t* buffer) {
  if (!buffer) return false;
  if (frame < 0 || frame >= kFrameCount) return false;
  // A missing asset used to be retried on every frame — hundreds of VFS errors a second,
  // which both floods the log and wastes the CPU the animation needs. One failure per
  // species is remembered until the species changes.
  static char failed_species[40] = {0};
  if (species != nullptr && strcmp(failed_species, species) == 0) return false;
  char path[96];
  if (!path_for(species, path, sizeof(path))) return false;

  File file = SD.open(path, FILE_READ);
  if (!file) {
    if (species != nullptr) {
      std::snprintf(failed_species, sizeof(failed_species), "%s", species);
    }
    return false;
  }
  const std::size_t size = file.size();
  if (size < kFrameBytes) {
    file.close();
    if (species != nullptr) {
      std::snprintf(failed_species, sizeof(failed_species), "%s", species);
    }
    return false;
  }
  // Not every asset has two frames: 25 of them (the whole built-in line included)
  // are a single 32x32 frame. Asking for frame 1 used to fail, and the caller fell
  // back to drawing the species NAME — so the pet flickered between its art and a
  // line of text. A one-frame asset repeats its only frame instead.
  int use = frame;
  if (size < static_cast<std::size_t>((frame + 1) * kFrameBytes)) use = 0;
  if (!file.seek(use * kFrameBytes)) {
    file.close();
    return false;
  }
  const std::size_t read = file.read(reinterpret_cast<std::uint8_t*>(buffer), kFrameBytes);
  file.close();
  return read == static_cast<std::size_t>(kFrameBytes);
}

}  // namespace digiadv_sd
