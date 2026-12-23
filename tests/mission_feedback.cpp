#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include "audio/effects.h"
#include "frontend/mission_frontend.h"
#include "resources/installation.h"

namespace {
namespace frontend = apache::frontend;
namespace simulation = apache::simulation;
namespace resources = apache::resources;

void require(bool condition, char const *message) {
  if(!condition) throw std::runtime_error{message};
}

void landing(resources::data_store const &data, bool arcade) {
  auto session{std::make_unique<frontend::mission_session>(data, 61, frontend::mission_options{.arcade{arcade}})};
  auto &runtime{session->runtime};
  auto &pilot{*runtime.pilot};
  session->step(10);
  require(pilot.landed() && !session->quit_prompt, "No prompt at ground start");
  auto const position{pilot.readings().position.position};
  auto &sector{runtime.scene.sectors.at((position[0] >> 22) * 64 + (position[1] >> 22))};
  // Fly a short hop using the ordinary collective keys. Realistic needs
  // a few more frames after first contact for the tail wheel to settle.
  session->key(0x10, true);
  for(int i{0}; i < 100 && pilot.landed(); ++i) session->step(10);
  session->key(0x10, false);
  require(!pilot.landed(), "Did not lift off");
  session->key(0x1e, true);
  for(int i{0}; i < 100 && !session->quit_prompt; ++i) session->step(10);
  session->key(0x1e, false);
  require(pilot.landed() && session->records.worst_landing() > 0 && !pilot.death(), "Did not touch down safely");
  require(session->quit_prompt, "Missing end prompt on landing");
  session->draw();
  auto const time{runtime.timing.now};
  session->step(10);
  require(runtime.timing.now == time, "Prompt must freeze flight");
  session->post(0x31);
  session->step(10);
  session->step(10);
  require(!session->quit_prompt && !session->finished, "N should allow continuing the mission");
  auto const check{[&]{
    if(arcade) {
      session->landing_award();
    } else {
      simulation::flight_step_result result;
      result.events.push_back(simulation::flight_event::mission_end_check);
      runtime.events.flight(result);
    }
  }};
  if(arcade) {
    check();
    require(!session->quit_prompt, "Repeated Arcade contacts should not reopen the prompt");
    for(int frame{0}; frame < 101; ++frame) session->step(10);
  }
  sector.side = 2;
  check();
  require(!session->quit_prompt, "No prompt in enemy territory");
  if(arcade) for(int frame{0}; frame < 101; ++frame) session->step(10);
  sector.side = 3;
  check();
  require(session->quit_prompt, "Prompt in neutral territory");
  session->post(0x15);
  session->step(10);
  require(session->finished, "Y should finish the sortie");
}

// Armored Counter Attack starts on the moving Tarawa. The original flight
// model could crash at 40 ms, or ask to end the mission at 10 ms.
auto carrier_departure(resources::data_store const &data, std::array<int, 3> ticks, bool arcade = false, int clearance = 1) {
  auto session{std::make_unique<frontend::mission_session>(data, 1, frontend::mission_options{.arcade{arcade}})};
  auto &pilot{*session->runtime.pilot};
  require(pilot.on_carrier() && pilot.landed(), "Expected a carrier start");
  auto const target{pilot.deck() + (9 + clearance) * 256};
  session->key(0x10, true);
  for(int frame{0}; frame < 400 && (pilot.on_carrier() || pilot.readings().position.position[2] < target); ++frame) {
    session->step(ticks[frame % ticks.size()]);
    require(!pilot.death() && !session->quit_prompt && !session->records.worst_landing(), "False contact during carrier takeoff");
  }
  session->key(0x10, false);
  require(!pilot.on_carrier() && pilot.readings().position.position[2] >= target, "Failed to clear deck");
  return session;
}

void carrier_landing(resources::data_store const &data) {
  // Reduce collective as soon as we leave the ship for a short hop.
  auto session{carrier_departure(data, {8, 8, 8}, false, 0)};
  auto &runtime{session->runtime};
  auto &pilot{*runtime.pilot};
  auto const &unit{runtime.actors.units[*runtime.timing.player]};
  session->key(0x1e, true);
  for(int frame{0}; frame < 100 && !pilot.on_carrier() && !pilot.death(); ++frame) session->step(8);
  session->key(0x1e, false);
  require(pilot.on_carrier() && pilot.landed() && !pilot.death() && session->records.worst_landing(), "Expected live carrier touchdown");
  auto const position{pilot.readings().position.position};
  require(position[2] == pilot.deck() + 9 * 256 && pilot.realistic.dynamics.z * 256 == pilot.deck(), "Contact must settle on the deck immediately");
  require(unit.object.world.position == position && runtime.combat.player_position == position, "Stale player position on touchdown");
  session->step(8);
  require(session->quit_prompt && pilot.realistic.dynamics.kge == 0.878, "Expected a normal landing prompt and full ground effect");
}

void carrier_approach(resources::data_store const &data) {
  auto session{carrier_departure(data, {2, 2, 2})};
  auto &runtime{session->runtime};
  auto &pilot{*runtime.pilot};
  auto const &unit{runtime.actors.units[*runtime.timing.player]};
  auto &ship{runtime.actors.units[runtime.actors.carriers[*unit.carrier].actor]};
  auto const multiplier{[&](int across, int clearance){
    apache::math::pose local;
    local.position = {across * 256, 200 * 256, pilot.deck() - ship.object.world.position[2] + (clearance + 9) * 256};
    auto const position{apache::math::attach(ship.object.world, local).position};
    pilot.reposition(position);
    auto &d{pilot.realistic.dynamics};
    d.z = (position[2] - 9 * 256) / 256.0;
    d.u = ship.speed / 256;
    pilot.advance(0.04, static_cast<int32_t>(0.04 * 0x1p31), {}, 0);
    return d.kge;
  }};
  require(multiplier(0, 5) < 0.9, "Missing ground effect on approach");
  require(multiplier(100, 5) == 1 && multiplier(0, 49) == 1, "Ground effect beyond the deck or above 48 feet");
  ship.destroyed = 1;
  require(multiplier(0, 5) == 1, "Destroyed ship still supplies ground effect");
}

void carrier_contact(resources::data_store const &data, bool arcade, double sink, unsigned int cause) {
  auto session{carrier_departure(data, {3, 3, 4}, arcade)};
  auto &runtime{session->runtime};
  auto &pilot{*runtime.pilot};
  auto const &unit{runtime.actors.units[*runtime.timing.player]};
  auto const speed{runtime.actors.units[runtime.actors.carriers[*unit.carrier].actor].speed};
  auto previous{pilot.readings().position.position};
  previous[2] = pilot.deck() + 9 * 256;
  auto contact{previous};
  contact[2] -= 4;
  pilot.reposition(contact);
  if(arcade) {
    pilot.arcade.forward_velocity = speed;
    pilot.arcade.delta_vertical_velocity = -sink / 72;
  } else {
    pilot.realistic.dynamics.u = speed / 256;
    pilot.realistic.dynamics.zdot = -sink;
  }
  if(cause == 2) previous = contact; // Both samples inside the hull
  auto const result{pilot.collide(previous, runtime.structures, runtime.mobiles, runtime.collision_marks, {})};
  require(pilot.death() == cause, "Wrong carrier impact outcome");
  if(cause == 2) {
    require(!result, "Hull collision counted as a landing");
  } else if(cause == 3) {
    require(result && result->grade == 5, "Hard deck landing must remain fatal");
  } else {
    require(result && result->award && pilot.readings().position.position[2] == previous[2], "Failed to land at matching speed");
    if(!arcade && sink < 1) {
      // In the failing 40 ms trace the next update lifts off from four
      // units inside the hull, before the usual ship placement can run.
      auto &power{pilot.realistic.dynamics.power};
      power.collective = power.rotor_torque = power.engine_torque = 73;
      session->step(8);
      require(!pilot.on_carrier() && !pilot.death() && !session->quit_prompt, "Collision on immediate lift-off");
    }
  }
}

void takeoff(resources::data_store const &data) {
  apache::audio::effects mixer{data};
  unsigned int calls{0};
  auto const listen{[&](unsigned int id, bool cockpit){
    if(cockpit) mixer.cockpit(id);
    if(id == 25) {
      require(cockpit && mixer.playing(mixer.cockpit_channel) && mixer.cockpit_effect == 25, "Clearance should play on the cockpit channel");
      ++calls;
    }
  }};
  auto session{std::make_unique<frontend::mission_session>(data, 126)};
  session->runtime.events.sound = listen;
  for(int frame{0}; frame < 100; ++frame) session->step(10);
  require(!calls, "Clearance played before scheduled departure");
  session->step(1);
  session->step(10);
  require(calls == 1, "Ground start needs one clearance");
  session = std::make_unique<frontend::mission_session>(data, frontend::mission_session::quick_start(data, 3));
  session->runtime.events.sound = listen;
  session->step(10);
  require(calls == 1, "Airborne start should have no clearance");
}

void pause_fade(resources::data_store const &data) {
  auto session{std::make_unique<frontend::mission_session>(data, 61)};
  session->step(10);
  session->draw();
  auto const normal{session->world.palette.modified};
  auto const time{session->runtime.timing.now};
  session->post(0x19);
  session->step(100);
  session->draw();
  auto const partial{session->world.palette.modified};
  session->step(100);
  session->draw();
  auto const dim{session->world.palette.modified};
  require(normal != partial && partial != dim && session->runtime.timing.now == time, "Pause should fade while time is frozen");
  for(size_t i{0}; i < dim.size(); ++i) require(dim[i] == normal[i] / 2, "Pause should halve all palette channels");
  session->step(10);
  session->draw();
  require(session->world.palette.modified == dim, "Paused redraw must not compound the fade");
  session->post(0x19);
  for(int i{0}; i < 17; ++i) session->step(10);
  session->draw();
  require(!session->paused && session->world.palette.modified == normal, "Resume should restore brightness");
  auto const resumed{session->runtime.timing.now};
  session->post(0x4019);
  session->step(200);
  session->draw();
  require(session->paused && session->runtime.timing.now == resumed && session->world.palette.modified == normal, "Shift+P should pause at full brightness for screenshots");
}

void debrief(resources::data_store const &data) {
  auto game{std::make_unique<frontend::mission_frontend>(data)};
  auto &ui{game->interface};
  game->pilot().name = "Reference pilot";
  std::string music;
  game->debrief_music = [&](auto const &file){music = file;};
  auto session{std::make_unique<frontend::mission_session>(data, 126)};
  auto &runtime{session->runtime};
  auto const player{runtime.spatial.targets[*runtime.timing.player]->identity};
  // Search And Rescue Escort, with all marked enemy units accounted for.
  for(size_t i{0}; i != runtime.actors.units.size(); ++i) {
    auto const &actor{runtime.actors.units[i]};
    if((actor.object.status & 6) != 4 || !(actor.conditions & 0x6000)) continue;
    runtime.events.killed(runtime.spatial.targets[i]->identity, player);
    runtime.combat.kill(i);
  }
  session->records.add({{12, 0, 0, 0, 0, 1}});
  game->planner.open(*session);
  auto const projection{game->planner.view.projection(runtime.trig)};
  for(int x : {180, 360}) {
    auto const p{projection.unproject(x, 140)};
    session->records.position({p.x, p.y, 0});
  }
  game->planner.close();
  for(auto name : {"_map_payload_box", "_map_key", "_map_3d_view_box", "_map_met_box"}) ui.named(name).flags |= 1;
  ui.named("_map_briefing_subtitle_box").flags &= ~1u;
  ui.named("_map_briefing_subtitle_text").start_line = 5;
  game->complete(std::move(session));
  apache::render::framebuffer frame{640, 480};
  ui.render(frame);
  require(ui.named("_map_briefing_button").text == "Debrief" && (ui.named("_map_briefing_subtitle_box").flags & 1), "Debrief should reopen the report");
  for(auto name : {"_map_payload_box", "_map_key", "_map_3d_view_box", "_map_met_box", "_map_takeoff_button"}) require(!(ui.named(name).flags & 1), "Stale briefing window");
  require(ui.named("_map_briefing_subtitle_title").text == " - OUTSTANDING", "Debrief title");
  auto const &body{ui.named("_map_briefing_subtitle_text")};
  require(!body.start_line && body.text.starts_with("All of the stranded pilots were rescued"), "Missing mission outcome");
  require(body.text.contains("Outstanding number of targets.\n\nTargets destroyed by Reference pilot:\n  Enemy Targets:\n  3 x C130 Hercules\n  2 x MLRS AFV"), "Missing or misordered totals");
  require(body.text.ends_with("  16 x AH1W SuperCobra") && music == "SOUND/OUTSTAND.RAW", "Incomplete debrief");
  require(frame.image.colours[245] == resources::rgb{255, 0, 0} && std::ranges::count(frame.image.pixels, 245) >= 179, "Missing red flight track");
  game->back();
  ui.render(frame);
  ui.move(285, 223);
  ui.button(true);
  ui.button(false);
  ui.render(frame);
  require(ui.named("_map_briefing_button").text == "Briefing" && !body.text.contains("Targets destroyed by"), "Retry should show a fresh briefing");
  require(std::ranges::count(frame.image.pixels, 245) == 0, "Previous flight track carried into retry");
}

void campaign_briefing(resources::data_store const &data) {
  auto game{std::make_unique<frontend::mission_frontend>(data)};
  auto &ui{game->interface};
  apache::render::framebuffer frame{640, 480};
  auto const click{[&](int const x, int const y){
    ui.move(x, y);
    ui.button(true);
    ui.button(false);
    ui.render(frame);
  }};
  auto const visible{[&](std::string_view const name){return (ui.named(name).flags & 1) != 0;}};
  game->prepare(2);
  ui.render(frame);
  require(!visible("_map_briefing_subtitle_box"), "Briefing should wait for a click");
  click(595, 9);
  require(visible("_map_briefing_subtitle_box"), "Briefing did not open");
  auto const &text{ui.named("_map_briefing_subtitle_text").text};
  require(text.starts_with("Helicopters: 4\nTargets: Artillery\nWeapons: 16 Hellfire\n"), "Unexpected briefing line breaks");
  require(ui.named("_map_briefing_subtitle_scrollbar").range[1] == 8, "Long Range Bombardment should fit in nine lines");
  click(590, 29);
  auto mission{game->takeoff()};
  require(mission && mission->briefing.id == 2, "Wrong mission launched");
  mission->step(10);
  game->complete(std::move(mission));
  ui.render(frame);
  require(visible("_map_briefing_subtitle_box"), "Debrief should open automatically");
  require(ui.named("_map_briefing_subtitle_title").text == " - ABORTED" &&
          text == "\n\nInsufficient targets destroyed.", "Campaign debrief spacing and heading");
  click(618, 470);
  require(visible("_map_debrief_log_do_not_log_box") && !visible("_map_debrief_do_not_log_mission_button"), "Campaign log choices");
  click(285, 223);
  require(visible("_map_debrief_log_do_not_log_box"), "Hidden lower Retry still accepts clicks");
  click(330, 198);
  require(!visible("_map_debrief_log_do_not_log_box") && visible("_map_takeoff_button"), "Retry beside Yes did not reopen the mission");
}

void attribution(resources::data_store const &data) {
  auto session{std::make_unique<frontend::mission_session>(data, 61)};
  auto &runtime{session->runtime};
  auto &objects{runtime.scene.base};
  auto const player{runtime.spatial.targets[*runtime.timing.player]->identity};
  auto const object{[&](uint32_t index, uint16_t side, uint32_t model){
    auto &placement{objects.at(index)};
    placement.status = static_cast<uint16_t>(side << 1);
    placement.model = model;
    return simulation::target_identity{simulation::target_kind::scenery, 0, index};
  }};
  auto const ally{object(0, 1, 34)};
  auto const enemy{object(1, 2, 34)};
  runtime.events.killed(object(2, 3, 34), player);
  runtime.events.killed(object(3, 2, 157), ally);
  runtime.events.killed(object(4, 2, 158), ally);
  runtime.events.killed(ally, enemy);
  objects.at(3).model = 13; // Wreckage should not replace the original in the totals.
  session->records.add({{12, 0, 0, 0, 0, 1}});
  auto const result{simulation::evaluate_debrief(runtime, session->records, runtime.random.global_seed, "Test")};
  require(result.targets == simulation::mission_result::failure, "Civilian losses should count against the player");
  std::string text;
  for(auto const &line : result.explanations) text += line + '\n';
  require(text.contains("Targets destroyed by Test:\n  Civilian Casualties:\n  1 x C130 Hercules"), "Player attribution");
  require(text.contains("Targets destroyed by other allied forces:\n  Enemy Targets:\n  2 x " + runtime.models.at(156)->description), "Allied attribution and grouped models");
  require(text.contains("Targets destroyed by enemy forces:\n  Allied Targets:\n  1 x C130 Hercules"), "Enemy attribution");
}
} // anonymous namespace

int main() try {
  auto const directory{std::getenv("APACHE_TEST_DATA")};
  auto const path{directory ? std::filesystem::path{directory} : resources::default_game_directory()};
  if(!directory && !std::filesystem::is_directory(path)) {
    std::cout << "Set APACHE_TEST_DATA to the game directory to run mission tests.\n";
    return 77;
  }
  resources::data_store const data{path};
  landing(data, false);
  landing(data, true);
  carrier_departure(data, {8, 8, 8});
  carrier_landing(data);
  carrier_approach(data);
  carrier_contact(data, false, 0.313, 0);
  carrier_contact(data, false, 19.8, 0);
  carrier_contact(data, false, 20, 3);
  carrier_contact(data, false, 0, 2);
  carrier_contact(data, true, 15, 0);
  takeoff(data);
  pause_fade(data);
  debrief(data);
  campaign_briefing(data);
  attribution(data);
  return EXIT_SUCCESS;
} catch(std::exception const &error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
