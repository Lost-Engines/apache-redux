#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <boost/program_options.hpp>
#include "platform/audio_output.h"
#include "platform/controllers.h"
#include "platform/key_map.h"
#include "platform/window.h"
#include "audio/engine.h"
#include "frontend/mission_frontend.h"
#include "frontend/mission_link.h"
#include "frontend/mission_session.h"
#include "frontend/presentation.h"
#include "resources/animation.h"
#include "resources/data_store.h"
#include "resources/installation.h"
#include "configuration/save_directory.h"

namespace {
unsigned int number(int64_t const value) {
  if(value < 0 || static_cast<uint64_t>(value) > std::numeric_limits<unsigned int>::max()) throw std::runtime_error{"Expected a non-negative integer within range"};
  return static_cast<unsigned int>(value);
}
struct events {
  apache::platform::window &window;
  explicit events(apache::platform::window &window) : window{window} {}
  struct key {
    int value;
    int modifiers;
    bool down;
    bool character{false};
    bool repeat{false};
  };
  std::vector<key> keys;
  struct click {
    unsigned int button;
    bool down;
    apache::platform::cursor position;
  };
  apache::platform::cursor position;
  std::vector<click> clicks;
};
// Playback uses the original 16-tick frame interval (200 Hz clock). Slow
// presentation holds the current frame instead of dropping authored deltas.
bool play_clip(apache::resources::data_store const &data, apache::frontend::presentation_clip const &clip, apache::platform::window &window, events &input) {
  auto const interrupted{[&]{
    bool const skip{std::ranges::any_of(input.keys, [](auto const &k){
      return k.down && !k.character && k.value != GLFW_KEY_LEFT_ALT && k.value != GLFW_KEY_RIGHT_ALT;
    }) || std::ranges::any_of(input.clicks, [](auto const &c){return c.down;})};
    input.keys.clear();
    input.clicks.clear();
    return skip;
  }};
  input.keys.clear();
  input.clicks.clear();
  if(clip.movie) {
    apache::resources::animation movie{data.read(clip.path)};
    apache::render::framebuffer frame{movie.image.width, std::max(200u, movie.image.height)};
    auto previous{std::chrono::steady_clock::now()};
    while(window.poll()) {
      if(interrupted()) return true;
      auto const now{std::chrono::steady_clock::now()};
      if(std::chrono::duration<double>(now - previous).count() >= .08) {
        previous = now;
        if(!movie.advance()) return false;
        frame.blit(movie.image, 0, 0);
        frame.image.colours = movie.image.colours;
      }
      window.present(frame);
    }
    return true;
  }
  auto const picture{apache::resources::read_iff(data.read(clip.path))};
  apache::render::framebuffer frame{640, 480};
  frame.blit(picture, 0, 0);
  auto const start{std::chrono::steady_clock::now()};
  while(window.poll()) {
    if(interrupted()) return true;
    double const seconds{std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()};
    int const retrace{static_cast<int>(seconds * 60)};
    if((clip.title && retrace >= 50) || (!clip.title && seconds >= 4 + 50.0 / 60)) return false;
    int const fade{retrace < 50 ? 50 - retrace : seconds >= 4 ? static_cast<int>((seconds - 4) * 60) : 0};
    apache::render::palette_rgb colours;
    for(size_t i{0}; i != 256; ++i) {
      colours[i * 3] = picture.colours[i].r;
      colours[i * 3 + 1] = picture.colours[i].g;
      colours[i * 3 + 2] = picture.colours[i].b;
    }
    apache::render::palette_fader const fader{false, 0, 0, 256, static_cast<int32_t>(int64_t{fade} * INT32_MAX / 50), {0, 0, 0}};
    colours = apache::render::apply_faders(colours, std::span{&fader, 1});
    for(size_t i{0}; i != 256; ++i) frame.image.colours[i] = {colours[i * 3], colours[i * 3 + 1], colours[i * 3 + 2]};
    window.present(frame);
  }
  return true;
}
// goodbye_sequence_: three 50-retrace fades around an 800-tick hold.
// Ordinary keys and the confirming mouse click do not skip this sequence.
void play_goodbye(apache::resources::data_store const &data, apache::platform::window &window,
                  apache::render::framebuffer &menu, events &input) {
  auto const picture{apache::resources::read_iff(data.read("MENUSCRN/GOODBYE.LBM"))};
  // load_graphics_ clips the 640x512 artwork to the 640x480 menu screen.
  apache::render::framebuffer goodbye{640, 480};
  goodbye.blit(picture, 0, 0);
  auto const menu_colours{menu.image.colours};
  glfwSetInputMode(window.get(), GLFW_CURSOR, GLFW_CURSOR_HIDDEN);
  auto const start{std::chrono::steady_clock::now()};
  while(window.poll()) {
    input.keys.clear();
    input.clicks.clear();
    double const elapsed{std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count()};
    int const retrace{static_cast<int>(std::min(elapsed * 60, 390.0))};
    auto &frame{retrace < 50 ? menu : goodbye};
    auto const &base{retrace < 50 ? menu_colours : picture.colours};
    int const fade{retrace < 50 ? retrace : retrace < 100 ? 99 - retrace : retrace < 340 ? 0 : retrace - 340};
    apache::render::palette_rgb colours;
    for(size_t i{0}; i != 256; ++i) {
      colours[i * 3] = base[i].r;
      colours[i * 3 + 1] = base[i].g;
      colours[i * 3 + 2] = base[i].b;
    }
    apache::render::palette_fader const fader{false, 0, 0, 256, static_cast<int32_t>(int64_t{fade} * INT32_MAX / 50), {0, 0, 0}};
    colours = apache::render::apply_faders(colours, std::span{&fader, 1});
    for(size_t i{0}; i != 256; ++i) frame.image.colours[i] = {colours[i * 3], colours[i * 3 + 1], colours[i * 3 + 2]};
    window.present(frame);
    if(retrace == 390) return;
    auto const next{start + std::chrono::duration<double>{(retrace + 1) / 60.0}};
    double const remaining{std::chrono::duration<double>(next - std::chrono::steady_clock::now()).count()};
    if(remaining > 0) glfwWaitEventsTimeout(remaining);
  }
}
} // anonymous namespace

int main(int const argc, char const *const argv[]) try {
  std::optional<std::filesystem::path> directory;
  std::filesystem::path cd_image;
  bool check_assets{false};
  bool asset_directory{false};
  auto save_directory{apache::configuration::default_save_directory()};
  std::string selected_menu{"_main_screen"};
  std::string capture;
  std::string pressed;
  unsigned int scale{0};
  unsigned int frame_limit{0};
  bool no_audio{false};
  bool skip_intro{false};
  bool fullscreen{false};
  bool quick{false};
  bool override_model{false};
  bool override_detail{false};
  bool override_video{false};
  int mission_id{0};
  apache::frontend::mission_options mission_options;
  std::optional<double> fov_override;
  std::optional<double> lod_override;
  std::optional<apache::configuration::terrain_rendering> terrain_override;
  boost::program_options::options_description general{"Apache Redux reconstruction"};
  general.add_options()
    ("help,h", "Show command-line options")
    ("data-dir", boost::program_options::value<std::string>(), "Original installation or extracted CD directory")
    ("save-dir", boost::program_options::value<std::string>(), "Pilot and preference storage directory")
    ("install-cd", boost::program_options::value<std::string>(), "Install the reference CD into the game-data directory")
    ("check-assets", boost::program_options::bool_switch(&check_assets), "Verify reference game files without starting the game")
    ("asset-directory", boost::program_options::bool_switch(&asset_directory), "Print the default game-data directory")
    ("scale", boost::program_options::value<int64_t>(), "Initial window scale, 0..16; 0 fits the desktop")
    ("resolution", boost::program_options::value<std::string>(), "Fixed 3D render size WIDTHxHEIGHT, or auto (default)")
    ("fov", boost::program_options::value<std::string>(), "Horizontal field of view, 30..150 degrees (initial default: 90)")
    ("lod-distance", boost::program_options::value<std::string>(), "Model LOD/visibility distance multiplier, 0.1..32 (default: 6)")
    ("terrain", boost::program_options::value<std::string>(), "Terrain rendering: auto (Visual Detail), classic (1995) or enhanced (1998)")
    ("fullscreen", boost::program_options::bool_switch(&fullscreen), "Start fullscreen; Alt+Enter toggles at any time")
    ("skip-intro", boost::program_options::bool_switch(&skip_intro), "Skip opening movies and publisher logos")
    ("no-audio", boost::program_options::bool_switch(&no_audio), "Disable the playback device");
  boost::program_options::options_description development{"Development checks"};
  development.add_options()
    ("menu", boost::program_options::value<std::string>(), "Select an original frontend screen")
    ("capture", boost::program_options::value<std::string>(&capture), "Render one frame to a PPM file without opening a window")
    ("press", boost::program_options::value<std::string>(&pressed), "Show a pressed menu button")
    ("quick", boost::program_options::bool_switch(&quick), "Show the Quickstart choices")
    ("mission", boost::program_options::value<int>(&mission_id), "Start a mission directly")
    ("realistic", "Use the realistic flight model")
    ("video-mode", boost::program_options::value<int64_t>(), "Original 320 (0) or 640 (1) mode")
    ("detail", boost::program_options::value<int64_t>(), "Original detail level, 0..9")
    ("frames", boost::program_options::value<int64_t>(), "Close after N window frames");
  boost::program_options::options_description options;
  options.add(general).add(development);
  boost::program_options::variables_map arguments;
  boost::program_options::store(boost::program_options::command_line_parser(argc, argv)
    .options(options)
    .style(boost::program_options::command_line_style::default_style & ~boost::program_options::command_line_style::allow_guessing)
    .run(), arguments);
  if(arguments.contains("help")) {
    std::cout << general << '\n' << development;
    return EXIT_SUCCESS;
  }
  boost::program_options::notify(arguments);
  if(arguments.contains("data-dir")) directory = arguments["data-dir"].as<std::string>();
  if(arguments.contains("save-dir")) save_directory = arguments["save-dir"].as<std::string>();
  if(arguments.contains("install-cd")) cd_image = arguments["install-cd"].as<std::string>();
  if(arguments.contains("scale")) scale = number(arguments["scale"].as<int64_t>());
  if(scale > 16) throw std::runtime_error{"Window scale must be between 0 and 16"};
  if(arguments.contains("frames")) frame_limit = number(arguments["frames"].as<int64_t>());
  if(arguments.contains("menu")) selected_menu = "_" + arguments["menu"].as<std::string>() + "_screen";
  if(mission_id < 0) throw std::runtime_error{"Mission ID must be non-negative"};
  override_model = arguments.contains("realistic");
  if(override_model) mission_options.arcade = false;
  override_detail = arguments.contains("detail");
  if(override_detail) {
    mission_options.detail = number(arguments["detail"].as<int64_t>());
    if(mission_options.detail > 9) throw std::runtime_error{"Detail level must be between 0 and 9"};
  }
  override_video = arguments.contains("video-mode");
  if(override_video) {
    mission_options.video_mode = number(arguments["video-mode"].as<int64_t>());
    if(mission_options.video_mode > 1) throw std::runtime_error{"Video mode must be 0 or 1"};
  }
  if(arguments.contains("resolution")) mission_options.graphics.fixed_resolution = apache::configuration::parse_resolution(arguments["resolution"].as<std::string>());
  if(arguments.contains("fov")) {
    fov_override = apache::configuration::parse_field_of_view(arguments["fov"].as<std::string>());
    mission_options.graphics.field_of_view = *fov_override;
  }
  if(arguments.contains("lod-distance")) {
    lod_override = apache::configuration::parse_lod_distance_multiplier(arguments["lod-distance"].as<std::string>());
    mission_options.graphics.lod_distance_multiplier = *lod_override;
  }
  if(arguments.contains("terrain")) {
    terrain_override = apache::configuration::parse_terrain_rendering(arguments["terrain"].as<std::string>());
    mission_options.graphics.terrain = *terrain_override;
  }
  if(asset_directory) {
    std::cout << apache::resources::default_game_directory().string() << '\n';
    return EXIT_SUCCESS;
  }
  if(!cd_image.empty()) {
    auto const destination{directory.value_or(apache::resources::default_game_directory())};
    apache::resources::install_reference_cd(cd_image, destination);
    std::cout << "Game resources installed in " << destination.string() << '\n';
    return EXIT_SUCCESS;
  }
  if(check_assets) {
    apache::resources::check_reference_installation(directory.value_or(apache::resources::default_game_directory()));
    std::cout << "All game resources match the reference CD.\n";
    return EXIT_SUCCESS;
  }
  apache::resources::data_store const data{apache::resources::select_game_directory(directory, save_directory)};
  std::unique_ptr<apache::frontend::mission_session> mission;
  if(mission_id && !capture.empty()) mission = std::make_unique<apache::frontend::mission_session>(data, mission_id, mission_options);
  apache::frontend::mission_frontend frontend{data, mission_options};
  frontend.settings.override_graphics(fov_override, lod_override, terrain_override);
  frontend.preferences.update();
  auto &menu{frontend.interface};
  bool launched_from_menu{false};
  menu.show(selected_menu);
  menu.toggle_quick(quick);
  if(!pressed.empty()) menu.press_named(pressed);
  apache::render::framebuffer frame{640, 480};
  menu.render(frame);
  if(!capture.empty()) {
    if(mission) {
      for(unsigned int i{0}; i != std::max(frame_limit, 1u); ++i) {
        mission->step(10);
        mission->draw();
      }
    }
    (mission ? mission->frame : frame).write_ppm(capture);
    return EXIT_SUCCESS;
  }
  apache::configuration::validate_save_directory(data.directory(), save_directory);
  frontend.load_profiles(save_directory);
  frontend.preferences.update();
  if(directory) apache::resources::remember_game_directory(data.directory(), save_directory);
  if(override_model) frontend.options.arcade = mission_options.arcade;
  if(override_detail) frontend.options.detail = mission_options.detail;
  if(override_video) frontend.options.video_mode = mission_options.video_mode;
  if(mission_id) mission = std::make_unique<apache::frontend::mission_session>(data, mission_id, frontend.options);
  if(!mission_id && selected_menu == "_main_screen" && !quick && pressed.empty()) frontend.startup();
  apache::platform::window window{scale, mission_options.graphics.fixed_resolution, fullscreen};
  auto const resize_mission{[&]{
    if(!mission) return false;
    auto const size{mission_options.graphics.fixed_resolution.value_or(window.framebuffer_size())};
    return mission->resize(size.width, size.height);
  }};
  std::unique_ptr<apache::audio::engine> sound;
  std::unique_ptr<apache::platform::audio_output> audio_device;
  if(!no_audio) {
    sound = std::make_unique<apache::audio::engine>(data);
    sound->cinematic(true);
    sound->configure(frontend.settings);
    try {
      audio_device = std::make_unique<apache::platform::audio_output>([](void *context, std::span<float> buffer) noexcept {
        try {
          static_cast<apache::audio::engine*>(context)->render(buffer);
        }
        catch(...) {
          std::ranges::fill(buffer, 0);
        }
      }, sound.get());
    } catch(std::exception const &error) {
      std::cerr << "Audio unavailable: " << error.what() << '\n';
      sound.reset();
    }
  }
  std::string pending_movie;
  std::optional<std::array<int, 5>> pending_speech;
  frontend.movie = [&](int zone, int level){pending_movie = apache::frontend::campaign_movie(data, zone, level);};
  if(sound) {
    frontend.speak = [&](int kind, int flow, int zone, int level, int id){
      if(!pending_movie.empty()) {
        pending_speech = {kind, flow, zone, level, id};
      } else {
        sound->speech(kind, flow, zone, level, id);
      }
    };
    frontend.stop_speech = [&]{sound->stop_speech();};
    frontend.debrief_music = [&](auto const &name){sound->debrief_music(name);};
    frontend.speech_playing = [&]{return sound->speaking();};
  }
  auto const connect_audio{[&]{
    if(mission && mission->chat) {
      mission->chat->language = static_cast<unsigned int>(std::clamp(frontend.settings.values.integer("Product Language").value_or(1), 0, 8));
      mission->chat->change_language = [&](unsigned int language){
        frontend.settings.set("Product Language", static_cast<int>(language));
        frontend.settings.save();
      };
    }
    if(!sound || !mission) return;
    sound->mission(true);
    mission->play_sound = [&](auto id, auto volume, auto pan){sound->play(id, volume, pan);};
    mission->flight_sound = [&](auto event){sound->flight(event);};
    mission->runtime.events.sound = [&](auto id, bool cockpit){sound->voice(id, cockpit);};
    mission->runtime.events.launch_sound = [&](auto type){sound->play(type + 8, 30);};
    mission->runtime.events.incoming_sound = [&]{sound->play(14, 30);};
    mission->runtime.events.gun_sound = [&](bool active){sound->gun(active);};
  }};
  connect_audio();
  apache::input::controller_mapper controller_mapper;
  events input{window};
  glfwSetWindowUserPointer(window.get(), &input);
  glfwSetKeyCallback(window.get(), [](GLFWwindow *const handle, int const key, int, int const action, int const modifiers){
    auto &input{*static_cast<events*>(glfwGetWindowUserPointer(handle))};
    if(!input.window.fullscreen_key(key, action, modifiers)) input.keys.push_back({key, modifiers, action != GLFW_RELEASE, false, action == GLFW_REPEAT});
  });
  glfwSetCharCallback(window.get(), [](GLFWwindow *handle, unsigned int value){
    static_cast<events*>(glfwGetWindowUserPointer(handle))->keys.push_back({static_cast<int>(value), 0, true, true});
  });
  // Querying the OS inside a button callback can return a later position
  // than the motion event that actually preceded that button.
  glfwGetCursorPos(window.get(), &input.position.x, &input.position.y);
  glfwSetCursorPosCallback(window.get(), [](GLFWwindow *const handle, double const x, double const y){
    static_cast<events*>(glfwGetWindowUserPointer(handle))->position = {x, y};
  });
  glfwSetMouseButtonCallback(window.get(), [](GLFWwindow *const handle, int const button, int const action, int){
    if(button != GLFW_MOUSE_BUTTON_LEFT && button != GLFW_MOUSE_BUTTON_RIGHT) return;
    auto &input{*static_cast<events*>(glfwGetWindowUserPointer(handle))};
    input.clicks.push_back({button == GLFW_MOUSE_BUTTON_LEFT ? 0u : 1u, action == GLFW_PRESS, input.position});
  });
  if(!mission_id && !frame_limit && selected_menu == "_main_screen" && !quick && pressed.empty()) {
    bool skipped{false};
    for(auto const &clip : apache::frontend::intro_clips(data, frontend.settings.animations, skip_intro)) {
      if(skipped && !clip.title) continue;
      skipped = play_clip(data, clip, window, input) || skipped;
      if(glfwWindowShouldClose(window.get())) break;
    }
  }
  if(sound) sound->cinematic(false);
  std::unique_ptr<apache::frontend::mission_link> network_link;
  auto const network_epoch{std::chrono::steady_clock::now()};
  auto const network_clock{[&]{
    return std::bit_cast<int32_t>(static_cast<uint32_t>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - network_epoch).count() / 5));
  }};
  bool in_flight_help{false};
  unsigned int frames{0};
  auto previous_time{std::chrono::steady_clock::now()};
  double tick_fraction{0};
  if(mission) {
    resize_mission();
    mission->step(10);
    mission->draw();
    window.title("Apache Redux | " + mission->briefing.title);
  }
  while(window.poll() && !menu.quit_requested()) {
    if(network_link && !network_link->ready()) {
      if(std::ranges::any_of(input.keys, [](auto const &k){return k.down && !k.character && k.value == GLFW_KEY_ESCAPE;})) mission->finished = true;
      input.keys.clear();
      input.clicks.clear();
      network_link->poll();
      if(mission->finished) {
        network_link.reset();
        if(sound) sound->mission(false);
        frontend.complete(std::move(mission));
        window.title("Apache Redux");
      } else if(network_link->ready()) {
        resize_mission();
        mission->step(10);
        mission->draw();
        window.title("Apache Redux | " + mission->briefing.title);
      } else {
        window.present(frame);
        glfwWaitEventsTimeout(0.005);
      }
      previous_time = std::chrono::steady_clock::now();
      tick_fraction = 0;
      if(frame_limit && ++frames == frame_limit) break;
      continue;
    }
    if(mission && !in_flight_help) {
      bool const resized{resize_mission()};
      for(auto const &key : input.keys) {
        if(!key.character && (!key.repeat || (mission->chat && mission->chat->writing))) {
          if(auto scan{apache::platform::scan_code(key.value, key.modifiers)}) mission->key(*scan, key.down);
        }
      }
      input.keys.clear();
      input.clicks.clear();
      if(!window.focused()) {
        mission->controls.clear_keys();
      }
      auto const devices{apache::platform::poll_controllers()};
      if(apache::input::resolve_imported_devices(frontend.settings.controllers, devices)) frontend.settings.save();
      bool const accept_controller{window.focused() && !mission->quit_prompt && !(mission->chat && mission->chat->writing)};
      auto const mapped{controller_mapper.sample(frontend.settings.controllers.current(), devices, accept_controller)};
      mission->controls.controller(mapped);
      for(size_t i{0}; i < apache::input::actions.size(); ++i) {
        if(mapped.pressed[i]) mission->post(apache::input::actions[i].scan);
      }
      auto const now{std::chrono::steady_clock::now()};
      tick_fraction += std::chrono::duration<double>(now - previous_time).count() * 200;
      previous_time = now;
      auto const ticks{static_cast<unsigned int>(std::min(tick_fraction, 200.0))};
      if(ticks) {
        tick_fraction -= ticks;
        mission->step(ticks);
      }
      if(ticks || resized) mission->draw();
      if(sound) sound->pause(mission->paused || mission->quit_prompt || mission->help_requested);
      window.present(mission->frame);
      if(mission->help_requested) {
        mission->help_requested = false;
        in_flight_help = true;
        mission->controls.clear_keys();
        menu.show("_help_screen");
      }
      if(mission->finished) {
        network_link.reset();
        if(sound) sound->mission(false);
        if(launched_from_menu) {
          frontend.complete(std::move(mission));
        } else {
          mission.reset();
          menu.show("_main_screen");
        }
        window.title("Apache Redux");
      }
      if(frame_limit && ++frames == frame_limit) break;
      continue;
    }
    auto const now{std::chrono::steady_clock::now()};
    if(!in_flight_help) {
      frontend.poll_network(static_cast<uint32_t>(network_clock()));
    } else if(network_link) network_link->poll();
    frontend.interface.tick(std::chrono::duration<double>(now - previous_time).count());
    if(!in_flight_help) frontend.planner.tick(std::chrono::duration<double>(now - previous_time).count());
    previous_time = now;
    tick_fraction = 0;
    // One poll may deliver a whole click, or a drag across several controls.
    // Draw intervening states so a quick press is visible and hit testing
    // uses the new screen if a release changes menus.
    auto const move_cursor{[&](apache::platform::cursor const position){
      auto const cursor{window.logical_cursor(position)};
      menu.move(cursor ? static_cast<int>(cursor->x) : -1, cursor ? static_cast<int>(cursor->y) : -1);
    }};
    auto const clicks{std::exchange(input.clicks, {})};
    for(size_t i{0}; i < clicks.size(); ++i) {
      auto const &click{clicks[i]};
      move_cursor(click.position);
      menu.button(click.down, click.button);
      if(menu.quit_requested()) break;
      if(i + 1 < clicks.size()) {
        menu.render(frame);
        if(click.down) window.present(frame);
      }
    }
    if(menu.quit_requested()) break;
    if(clicks.empty() || input.position.x != clicks.back().position.x || input.position.y != clicks.back().position.y) move_cursor(input.position);
    for(auto const &key : input.keys) {
      if(!key.down) continue;
      if(in_flight_help && !key.character && (key.value == GLFW_KEY_F1 || key.value == GLFW_KEY_F2)) {
        if(!key.repeat) {
          mission->select_view(0);
          frontend.back();
        }
        continue;
      }
      if(key.character) {
        frontend.text_input(static_cast<unsigned int>(key.value));
        continue;
      }
      if((key.value == GLFW_KEY_ESCAPE || key.value == GLFW_KEY_ENTER || key.value == GLFW_KEY_BACKSPACE) && frontend.text_input(key.value == GLFW_KEY_ESCAPE ? 27 : key.value == GLFW_KEY_ENTER ? 10 : 8)) continue;
      if(key.value == GLFW_KEY_ESCAPE) {
        frontend.back();
      } else if(key.value == GLFW_KEY_F1) menu.show("_help_screen");
    }
    input.keys.clear();
    controller_mapper.reset();
    auto const devices{apache::platform::poll_controllers()};
    if(apache::input::resolve_imported_devices(frontend.settings.controllers, devices)) frontend.settings.save();
    frontend.controls.poll(devices, window.focused());
    if(!pending_movie.empty()) {
      if(sound) sound->cinematic(true);
      play_clip(data, {std::exchange(pending_movie, {}), true, false}, window, input);
      if(sound) {
        sound->cinematic(false);
        if(pending_speech) {
          auto const s{*pending_speech};
          pending_speech.reset();
          sound->speech(s[0], s[1], s[2], s[3], s[4]);
        }
      }
      previous_time = std::chrono::steady_clock::now();
      tick_fraction = 0;
    }
    if(in_flight_help && menu.current() != "_help_screen") {
      in_flight_help = false;
      mission->views->modes.changed = true;
      if(sound) sound->pause(mission->paused);
      previous_time = std::chrono::steady_clock::now();
      tick_fraction = 0;
      continue;
    }
    if(sound && !in_flight_help) sound->configure(frontend.settings);
    menu.render(frame);
    window.present(frame);
    if(auto launched{frontend.takeoff()}) {
      mission = std::move(launched);
      controller_mapper.reset();
      mission->controls.controller(controller_mapper.sample(frontend.settings.controllers.current(), devices, window.focused()));
      launched_from_menu = true;
      connect_audio();
      if(mission->network && frontend.network.peers) {
        network_link = std::make_unique<apache::frontend::mission_link>(*frontend.network.peers, *mission, network_clock);
        network_link->yield = [&]{
          std::this_thread::sleep_for(std::chrono::milliseconds{1});
          return window.poll();
        };
        window.title("Apache Redux | Waiting for other players");
      } else {
        resize_mission();
        mission->step(10);
        mission->draw();
        window.title("Apache Redux | " + mission->briefing.title);
      }
      previous_time = std::chrono::steady_clock::now();
      tick_fraction = 0;
    }
    if(frame_limit && ++frames == frame_limit) break;
  }
  if(menu.quit_requested() && !glfwWindowShouldClose(window.get())) play_goodbye(data, window, frame, input);
  frontend.logs.save();
  frontend.settings.save();
  return EXIT_SUCCESS;
} catch(std::exception const &error) {
  std::cerr << "ERROR: " << error.what() << std::endl;
  return EXIT_FAILURE;
}
