#include "save_directory.h"
#include <stdexcept>

namespace apache::configuration {
void validate_save_directory(std::filesystem::path const &game, std::filesystem::path const &saves) {
  auto const original{std::filesystem::weakly_canonical(std::filesystem::absolute(game))};
  auto candidate{std::filesystem::weakly_canonical(std::filesystem::absolute(saves))};
  for(;;) {
    std::error_code error;
    // Filesystem identity handles Windows case differences and drive aliases.
    // Nonexistent save directories are checked through their existing parents.
    if(candidate == original || std::filesystem::equivalent(candidate, original, error)) {
      throw std::runtime_error{"Save directory must be outside the original game data"};
    }
    auto const parent{candidate.parent_path()};
    if(parent == candidate) break;
    candidate = parent;
  }
}
} // namespace apache::configuration
