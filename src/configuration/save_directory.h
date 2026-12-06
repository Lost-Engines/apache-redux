#pragma once
#include <filesystem>

namespace apache::configuration {
// Reject saves in the original data tree, including filesystem aliases.
void validate_save_directory(std::filesystem::path const &game, std::filesystem::path const &saves);
} // namespace apache::configuration
