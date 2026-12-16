#pragma once
#include <array>
#include <optional>
#include <string_view>
namespace apache::configuration {
enum class terrain_rendering {
  automatic,
  classic,
  enhanced
};
inline constexpr std::array<std::string_view, 3> terrain_names{"auto", "classic", "enhanced"};
struct resolution {
  unsigned int width{640};
  unsigned int height{480};
};
struct graphics {
  std::optional<resolution> fixed_resolution;
  double field_of_view{90};
  double lod_distance_multiplier{6};
  terrain_rendering terrain{terrain_rendering::automatic};
};
std::optional<resolution> parse_resolution(std::string_view text);
double parse_field_of_view(std::string_view text);
double parse_lod_distance_multiplier(std::string_view text);
terrain_rendering parse_terrain_rendering(std::string_view text);
} // namespace apache::configuration
