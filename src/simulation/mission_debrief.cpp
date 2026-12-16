#include "mission_debrief.h"
#include <algorithm>
#include <map>
#include <stdexcept>
#include "mission_runtime.h"

namespace apache::simulation {
namespace {
// initialise_debrief_ collects multiple models under the same name. A zero
// entry omits the model from both the report and the casualty penalty.
uint32_t debrief_model(uint32_t const model) {
  static auto constexpr aliases{[]{
    std::array<uint16_t, 1314> result{};
    for(size_t i{0}; i != result.size(); ++i) result[i] = static_cast<uint16_t>(i);
    for(auto i : {13, 19, 25, 28, 102, 141, 144}) result[i] = 0;
    for(auto i : {41, 62, 195, 197, 257}) result[i] = 11;
    result[103] = 64;
    result[46] = 111;
    result[154] = result[155] = 153;
    for(size_t i{157}; i <= 168; ++i) result[i] = 156;
    for(size_t i{185}; i <= 188; ++i) result[i] = 156;
    for(size_t i{351}; i <= 369; ++i) result[i] = 350;
    for(size_t i{374}; i <= 383; ++i) result[i] = 350;
    result[412] = 408;
    result[38] = 273;
    result[264] = result[476] = 267;
    result[426] = 216;
    return result;
  }()};
  return model < aliases.size() ? aliases[model] : 0;
}
// Outer index is the destroyer (player, allied forces, enemy forces).
// Each group lists allied, enemy and civilian losses in model number order.
using loss_table = std::array<std::array<std::map<uint32_t, unsigned int>, 3>, 3>;
void append_losses(debrief_result &result, loss_table const &losses, resources::model_archive const &models, std::string_view const pilot) {
  static std::array<std::array<std::string_view, 3>, 3> constexpr labels{{
    {"  Friendly Fire Casualties Caused:", "  Enemy Targets:", "  Civilian Casualties:"},
    {"  Allied Friendly Fire Casualties:", "  Enemy Targets:", "  Civilian Casualties:"},
    {"  Allied Targets:", "  Enemy Friendly Fire Casualties:", "  Civilian Casualties:"}
  }};
  std::array<std::string_view, 3> const sources{pilot.empty() ? "you" : pilot, "other allied forces", "enemy forces"};
  auto &lines{result.explanations};
  for(size_t source{0}; source != losses.size(); ++source) {
    bool heading{false};
    for(size_t side{0}; side != losses[source].size(); ++side) {
      auto const &group{losses[source][side]};
      if(group.empty()) continue;
      if(!heading) {
        lines.emplace_back();
        lines.push_back("Targets destroyed by " + std::string{sources[source]} + ":");
        heading = true;
      }
      lines.emplace_back(labels[source][side]);
      for(auto const &[model, count] : group) {
        lines.push_back("  " + std::to_string(count) + " x " + models[model]->description);
      }
    }
  }
}
} // anonymous namespace
void record_destruction(debrief_records &records, mission_runtime const &runtime, target_identity const &target, target_identity const &source, uint8_t const remote) {
  if(target.kind != target_kind::mobile && target.kind != target_kind::scenery) return;
  auto const player{runtime.spatial.mobile_id(*runtime.timing.player)};
  auto who{source.kind == target_kind::mobile ? source.index : UINT32_MAX};
  if(remote == 3) who = player; // Our crew's kill, reported by the other seat.
  uint32_t destroyer{remote};
  if(who == player) destroyer = 0;
  else if(!remote) destroyer = runtime.targets.describe({source}).side == 1 ? 1 : 2;
  // Capture the original model and allegiance before a building becomes rubble.
  auto const victim{runtime.targets.describe({target})};
  records.add({{target.kind == target_kind::mobile ? 8u : 9u, static_cast<uint32_t>(victim.side), who, victim.model, destroyer, target.index}});
}
std::optional<target_identity> nearest_ground_object(mission_scenery const &scene, int32_t const x, int32_t const y) {
  if(x < 0 || y < 0 || x >= 0x10000000 || y >= 0x10000000) return {};
  unsigned int const sector{static_cast<unsigned int>((x >> 22) * 64 + (y >> 22))};
  std::optional<target_identity> result;
  uint32_t best{100};
  for(size_t layer : {size_t{1}, size_t{0}}) {
    auto const &objects{layer ? scene.extra : scene.base};
    for(size_t i{0}; i != objects.size(); ++i) {
      auto const &object{objects[i]};
      if(object.sector != sector || object.model == 13 || object.model == 19 || object.model == 141 || object.model == 144) continue;
      int64_t const dx{object.x / 256 - x / 256};
      int64_t const dy{object.y / 256 - y / 256};
      auto const distance{math::integer_sqrt(static_cast<uint64_t>(dx * dx + dy * dy))};
      if(distance < best) {
        best = distance;
        result = target_identity{target_kind::scenery, layer, static_cast<uint32_t>(i)};
      }
    }
  }
  return result;
}
debrief_result evaluate_debrief(mission_runtime const &runtime, debrief_records const &records, uint32_t &random, std::string_view const pilot_name) {
  if(!runtime.pilot || !runtime.timing.player) throw std::runtime_error{"Debrief requires a player mission"};
  debrief_result result;
  result.time = records.elapsed();
  std::array<int32_t, 3> counts{};
  loss_table losses;
  for(auto const &record : records.entries) {
    auto const &[type, side, source, original, destroyer, target]{record.words};
    if((type != 8 && type != 9) || side < 1 || side > 3 || destroyer >= losses.size()) continue;
    auto const model{debrief_model(original)};
    if(!model || model >= runtime.models.size() || !runtime.models[model]) continue;
    ++losses[destroyer][side - 1][model];
    if(destroyer == 0 && side != 2) ++counts[0];
  }
  auto const player_id{runtime.spatial.mobile_id(*runtime.timing.player)};
  for(auto const &group : runtime.actors.groups) {
    auto const flags{runtime.actors.units.at(group.units.front()).conditions};
    for(auto index : group.units) {
      if(runtime.actors.units[index].destroyed) {
        if(flags & 0x1000) ++counts[0];
        if(flags & 0x2000) ++counts[1];
        if((flags & 0x4000) && records.player_killed(runtime.spatial.mobile_id(index), player_id)) ++counts[2];
      }
    }
  }
  result.mobiles(counts, {runtime.mission.failure_count, runtime.mission.success_count, runtime.mission.outstanding_count});
  auto const destroyed{[&](target_identity const &target){
    return ((target.layer ? runtime.scene.extra : runtime.scene.base).at(target.index).status & 1) != 0;
  }};
  auto const &actor{runtime.actors.units[*runtime.timing.player]};
  unsigned int required{0};
  unsigned int dead{0};
  for(auto const &waypoint : runtime.mission.tasks[actor.location.task].actors[actor.location.group].waypoints) {
    if(waypoint.type == 4) {
      if(auto target{nearest_ground_object(runtime.scene, waypoint.position[0], waypoint.position[1])}) {
        ++required;
        dead += destroyed(*target);
      }
    }
  }
  result.required_ground(required, dead);
  for(unsigned int kind : {8u, 7u}) {
    for(auto const &object : runtime.scene.objects) {
      if(object.kind == kind) {
        if(auto target{nearest_ground_object(runtime.scene, object.combat.position[0], object.combat.position[1])}) {
          if(kind == 8) {
            result.extra_ground(destroyed(*target));
          } else {
            result.prohibited_ground(destroyed(*target));
          }
        }
      }
    }
  }
  auto const &position{actor.object.world.position};
  auto const x{position[0] >> 22};
  auto const y{position[1] >> 22};
  auto const distance{x >= 0 && y >= 0 && x < 64 && y < 64 ? runtime.scene.front_distance[static_cast<size_t>(x * 64 + y)] : uint8_t{255}};
  result.final_position(runtime.scene.owner(x, y), position[2], runtime.terrain.elevation(position[0], position[1]), distance);
  auto const collision{runtime.pilot->collision_model};
  std::string_view name;
  if(collision && collision < runtime.models.size() && runtime.models[collision]) {
    auto const &model{*runtime.models[collision]};
    name = model.description;
    if(runtime.pilot->death() == 2) {
      auto const alias{debrief_model(collision)};
      if(alias && alias < runtime.models.size() && runtime.models[alias]) {
        name = runtime.models[alias]->description;
      } else {
        name = model.name;
      }
    }
  }
  result.death(runtime.pilot->death(), collision, position[2], runtime.environment.surface(position[0], position[1]), random, name);
  result.landing(records.worst_landing(), runtime.pilot->death(), random);
  result.pilot_explanation(pilot_name);
  append_losses(result, losses, runtime.models, pilot_name);
  return result;
}
} // namespace apache::simulation
