#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <vector>
#include "frontend/menu.h"
#include "resources/installation.h"

namespace {
namespace frontend = apache::frontend;
namespace resources = apache::resources;

void require(bool const condition, char const *message) {
  if(!condition) throw std::runtime_error{message};
}

void pictures(frontend::menu &menu) {
  apache::render::framebuffer frame{640, 480};
  auto const draw{[&]{
    menu.render(frame);
    return frame.image.pixels;
  }};
  int checked{0};
  int calls{0};
  auto const objects{menu.objects()};
  for(auto &button : objects) {
    if(button.type != 9 || button.picture.empty()) continue;
    auto const *parent{&objects[static_cast<size_t>(button.parent)]};
    bool const quick{parent == &menu.named("_quick_start_options")};
    while(parent->parent != 0) parent = &objects[static_cast<size_t>(parent->parent)];
    menu.show(parent->globals.front());
    menu.toggle_quick(quick);
    menu.activated = [&](frontend::widget &object, int){
      require(&object == &button, "Release redirected to another button");
      ++calls;
      return true;
    };
    auto const idle{draw()};
    int const x{(button.area.left + button.area.right) / 2};
    int const y{(button.area.top + button.area.bottom) / 2};
    menu.move(x, y);
    require(draw() == idle, "Hover depressed a picture button");
    menu.button(true, 1);
    menu.button(false, 1);
    require(draw() == idle && calls == checked, "Right click activated a picture button");
    menu.button(true);
    auto const held{draw()};
    require(held != idle && calls == checked, "Press did not display the button before activation");
    menu.move(0, 0);
    require(draw() == held, "Dragging away lost the press");
    menu.button(false);
    require(draw() == idle && calls == checked, "Release outside did not cancel");
    menu.move(x, y);
    menu.button(true);
    menu.move(0, 0);
    menu.move(x, y);
    menu.button(false);
    ++checked;
    require(draw() == idle && calls == checked, "Release inside did not fire exactly once");
  }
  require(checked == 24, "Missing picture button coverage");
  menu.activated = {};
}

void selection(frontend::menu &menu) {
  apache::render::framebuffer frame{640, 480};
  menu.show("_preferences_screen");
  auto &speech{menu.named("_preferences_sound_speech_button")};
  auto &arcade{menu.named("_preferences_arcade_button")};
  auto &realistic{menu.named("_preferences_realistic_button")};
  auto &resolution{menu.named("_preferences_visual_640_button")};
  speech.on = arcade.on = false;
  realistic.on = resolution.on = true;
  menu.render(frame);
  auto const idle{frame.image.pixels};
  for(auto *choice : {&speech, &arcade}) {
    menu.move(choice->area.left + 1, choice->area.top + 1);
    menu.button(true);
    menu.render(frame);
    require(frame.image.pixels != idle, "Missing press feedback on a choice");
    menu.move(0, 0);
    menu.button(false);
    menu.render(frame);
    require(frame.image.pixels == idle, "Cancelled choice changed the selection");
  }
  auto const click{[&](frontend::widget &object){
    menu.move(object.area.left + 1, object.area.top + 1);
    menu.button(true);
    menu.button(false);
  }};
  click(speech);
  require(speech.on, "Toggle failed to switch on");
  click(speech);
  require(!speech.on, "Toggle failed to switch off");
  click(arcade);
  click(arcade);
  require(arcade.on && !realistic.on && resolution.on, "Incorrect radio group selection");
}

void capture(frontend::menu &menu) {
  apache::render::framebuffer frame{640, 480};
  menu.show("_main_screen");
  menu.render(frame);
  auto const idle{frame.image.pixels};
  int delivered{0};
  menu.pointer = [&](frontend::widget &object, frontend::pointer_action, int, int){
    if(object.type == 9) return false;
    ++delivered;
    return true;
  };
  menu.move(500, 180);
  menu.button(true);
  menu.move(20, 20);
  menu.button(false);
  require(!delivered, "Background intercepted a captured button");
  menu.pointer = {};
  menu.move(500, 180);
  menu.button(true);
  menu.move(500, 300);
  menu.button(false);
  menu.render(frame);
  require(menu.current() == "_main_screen" && frame.image.pixels == idle, "Drag to another button activated it");
  menu.button(true);
  menu.show("_help_screen");
  menu.back();
  menu.render(frame);
  menu.button(false);
  require(menu.current() == "_main_screen" && frame.image.pixels == idle, "Stale press after changing screens");
}

void lists(frontend::menu &menu) {
  apache::render::framebuffer frame{640, 480};
  std::vector<int> rows;
  menu.activated = [&](frontend::widget &, int const row){
    rows.push_back(row);
    return true;
  };
  for(auto const screen : {"_log_screen", "_mission_select_screen"}) {
    menu.show(screen);
    menu.render(frame);
    bool const log{menu.current() == "_log_screen"};
    auto const &list{menu.named(log ? "_log_entries" : "_mission_selection_list")};
    rows.clear();
    menu.move(100, list.area.top + 5);
    menu.button(true);
    require(rows == std::vector<int>{0}, "Row selection should happen on press");
    menu.move(100, list.area.top + 25);
    menu.move(101, list.area.top + 25);
    menu.button(false);
    require(rows == (log ? std::vector<int>{0, 1} : std::vector<int>{0}), "Incorrect list drag or duplicate selection");
  }
  menu.activated = {};
}
} // anonymous namespace

int main() try {
  auto const directory{std::getenv("APACHE_TEST_DATA")};
  auto const path{directory ? std::filesystem::path{directory} : resources::default_game_directory()};
  if(!directory && !std::filesystem::is_directory(path)) {
    std::cout << "Set APACHE_TEST_DATA to the game directory to run menu tests.\n";
    return 77;
  }
  resources::data_store const data{path};
  frontend::menu menu{data};
  pictures(menu);
  selection(menu);
  capture(menu);
  lists(menu);
  return EXIT_SUCCESS;
} catch(std::exception const &error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
