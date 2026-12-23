#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <span>
#include <stdexcept>
#include "frontend/mission_frontend.h"

namespace {
namespace frontend = apache::frontend;
using apache::render::rectangle;

void require(bool const condition, std::string const &message) {
  if(!condition) throw std::runtime_error{message};
}

void briefing() {
  apache::resources::mission_briefing mission;
  mission.text = apache::resources::tagged_text(
    ":Title\r\nExample\r\n:Description\r\nHelicopters: 4\r\n:Para\r\nTargets: Artillery\r\n"
    ":Para\r\nFly to\r\nwaypoint A.\r\n:Success\r\nGood job.\r\n:EOF\r\n");
  require(mission.section_text("Description") == "Helicopters: 4\nTargets: Artillery\nFly to waypoint A.",
          "Briefing should use one line break per Para tag and join continued lines");
  require(mission.section_text("Success") == "Good job.", "Briefing leaked into the debrief");
}

bool button(frontend::widget const &object) {
  return (object.flags & 0x8001) == 0x8001 && (object.type == 3 || object.type == 4 ||
         object.type == 9 || object.type == 10 || object.type == 11);
}

void check_buttons(std::span<frontend::widget const> const widgets) {
  auto const centre_inside{[](rectangle const &r, rectangle const &area){
    return area.contains((r.left + r.right) / 2, (r.top + r.bottom) / 2);
  }};
  for(size_t i{0}; i < widgets.size(); ++i) {
    auto const &a{widgets[i]};
    if(!button(a)) continue;
    require(a.parent >= 0 && static_cast<size_t>(a.parent) < widgets.size(), "Missing parent for " + a.name);
    auto const &parent{widgets[static_cast<size_t>(a.parent)]};
    auto const &r{a.area};
    require(r.right > r.left && r.bottom > r.top && centre_inside(r, parent.area),
            parent.name + " has an unreachable button: " + a.name);
    for(auto const &b : widgets.first(i)) {
      if(b.parent != a.parent || !button(b)) continue;
      // The original Help arrow bitmaps and invisible text links share a
      // strip along their edges. Ordinary bevelled buttons must be disjoint.
      auto const overlap{intersect(r, b.area)};
      if(overlap.right < overlap.left || overlap.bottom < overlap.top) continue;
      bool const shared_edge{a.action == b.action && (a.action == "notify_help_move_" ||
                                                      a.action == "notify_interactive_contents_page_selection_")};
      require(shared_edge && !centre_inside(r, b.area) && !centre_inside(b.area, r),
              parent.name + " has overlapping buttons: " + a.name + " and " + b.name);
    }
  }
}

void log_prompt() {
  auto widgets{frontend::initial_widgets()};
  check_buttons(widgets);
  auto const find{[&](std::string_view const action) -> frontend::widget & {
    auto const it{std::ranges::find(widgets, action, &frontend::widget::action)};
    if(it == widgets.end()) throw std::runtime_error{"Missing " + std::string{action}};
    return *it;
  }};
  auto const &yes{find("notify_debrief_log_button_")};
  auto &no{find("notify_debrief_do_not_log_button_")};
  auto &retry{find("notify_debrief_retry_mission_button_")};
  auto const &box{widgets.at(static_cast<size_t>(yes.parent))};
  for(bool const campaign : {false, true, false}) {
    frontend::arrange_log_buttons(box, no, retry, campaign);
    check_buttons(widgets);
    require(button(yes) && button(retry) && button(no) != campaign, "Wrong log choices");
    auto const &right{campaign ? retry.area : no.area};
    require(yes.area.contains(240, 198) && right.contains(330, 198) &&
            yes.area.top == right.top && yes.area.bottom == right.bottom, "Log choices should share the top row");
    if(!campaign) require(retry.area.contains(285, 223), "Retry should be centred below Yes and No");
  }
}
} // anonymous namespace

int main() try {
  briefing();
  log_prompt();
  return EXIT_SUCCESS;
} catch(std::exception const &error) {
  std::cerr << error.what() << '\n';
  return EXIT_FAILURE;
}
