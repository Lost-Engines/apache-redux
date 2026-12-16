#pragma once
#include <stdexcept>
#include "configuration/graphics.h"
#include "render/landscape.h"

namespace apache::frontend {
// The preferences preview, briefing map and flight use the same presets.
inline void apply_visual_detail(render::landscape_options &options, unsigned int const level, configuration::graphics const &graphics) {
  if(level > 9) {
    throw std::runtime_error{"Visual detail must be between 0 and 9"};
  }
  if(graphics.terrain == configuration::terrain_rendering::automatic) {
    options.distance = level < 7 ? 1 : (level - 6) * 2 + 1;
    options.terrain_detail = level < 2 ? 0 : level < 5 ? 1 : level == 5 ? 2 : 3;
  } else {
    // The original scanner disables textures at short range. Both explicit
    // choices use maximum range so the selected renderer stays active.
    options.distance = 7;
    options.terrain_detail = graphics.terrain == configuration::terrain_rendering::classic ? 2 : 3;
  }
  options.far_object_depth = level == 0 ? 0x200000 : 0x400000;
  options.models.textures = level >= 3;
  options.models.gouraud = level >= 6;
  options.models.lod_distance_multiplier = graphics.lod_distance_multiplier;
  options.sky.cloud_flags = level == 0 ? 0 : level < 4 ? 2 : 10;
}
} // namespace apache::frontend
