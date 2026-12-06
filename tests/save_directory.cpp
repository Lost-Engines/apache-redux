#include <chrono>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include "configuration/save_directory.h"

namespace {
void require(bool value, char const *message) {
  if(!value) throw std::runtime_error{message};
}
struct temporary_directory {
  std::filesystem::path path{std::filesystem::temp_directory_path() / ("apache-save-path-tests-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()))};
  temporary_directory() {
    if(!std::filesystem::create_directory(path)) throw std::runtime_error{"Cannot create test directory"};
  }
  ~temporary_directory() {
    std::error_code ignored;
    std::filesystem::remove_all(path, ignored);
  }
};
void rejects(std::filesystem::path const &data, std::filesystem::path const &save) {
  bool rejected{false};
  try { apache::configuration::validate_save_directory(data, save); }
  catch(std::runtime_error const &error) {
    rejected = std::string_view{error.what()} == "Save directory must be outside the original game data";
  }
  require(rejected, "Save path inside original game data was accepted");
}
}
int main() try {
  temporary_directory directory;
  auto const game{directory.path / "GameData"};
  std::filesystem::create_directories(game / "existing");
  rejects(game, game);
  rejects(game, game / "saves");
  rejects(game, game / "existing" / "nested" / "saves");
  rejects(game, game / "existing" / ".." / "saves");
  apache::configuration::validate_save_directory(game, directory.path / "new-saves");
  require(!std::filesystem::exists(directory.path / "new-saves"), "Validation created a save directory");
  apache::configuration::validate_save_directory(game, directory.path);
  apache::configuration::validate_save_directory(game, directory.path / "GameData-backup" / "saves");
  apache::configuration::validate_save_directory(game, game / ".." / "new-saves");
  auto const relative_game{game.lexically_relative(std::filesystem::current_path())};
  if(!relative_game.empty()) {
    rejects(relative_game, relative_game / "saves");
    apache::configuration::validate_save_directory(relative_game, relative_game / ".." / "new-saves");
  }
  std::error_code symlink_error;
  std::filesystem::create_directory_symlink(game, directory.path / "data-alias", symlink_error);
  if(!symlink_error) {
    rejects(game, directory.path / "data-alias" / "saves");
    rejects(directory.path / "data-alias", game / "saves");
  }
#ifdef _WIN32
  // The original startup guard rejected these because lexically_relative
  // cannot express a path on another Windows drive (issue #8).
  apache::configuration::validate_save_directory("D:/Games/ApacheRedux/data", "C:/Users/Player/AppData/Local/apache-redux");
  apache::configuration::validate_save_directory("C:/Games/ApacheRedux/data", "D:/ApacheSaves");
  rejects(game, directory.path / "GAMEDATA" / "saves");
  require(!std::filesystem::exists(directory.path / "GAMEDATA" / "saves"), "Containment check created a rejected save directory");
#endif
  std::cout << "Save directory containment checks passed\n";
  return 0;
} catch(std::exception const &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
