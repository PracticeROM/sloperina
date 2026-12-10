#include "features/scene/warp.hpp"

#include <array>

#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "core/string.hpp"
#include "features/link/age.hpp"
#include "game/events.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr std::string_view kStandardArrival = "Dm_SY_BancChangeArrive";
constexpr std::string_view kNoStarterArrival = "OcarinaWarp_Arrive";
constexpr u32 kRequestTimeoutFrames = 3 * kGameFps;
constexpr u32 kArmedTimeoutFrames = 300 * kGameFps;

bool is_dungeon_map(std::string_view map_name) noexcept {
  for (int i = 0; i < data_n_warp_maps; ++i) {
    if (data_warp_maps[i].dungeon && map_name == data_warp_maps[i].name)
      return true;
  }
  return false;
}

void trigger_spawn_warp(int map_idx, int spawn_idx) noexcept {
  if (map_idx < 0 || map_idx >= data_n_warp_maps || spawn_idx < 0 || spawn_idx >= data_n_spawns)
    return;
  const auto& m = data_warp_maps[map_idx];
  const auto& s = data_spawns[spawn_idx];
  platform::log_printf("warp to %s", static_cast<const char*>(m.label));
  age_feature().prepare_warp();
  g_warp.start_warp(m.name, s.pos, s.starter != 0,
                    s.event ? std::string_view(s.event) : std::string_view{}, false);
  app::menu_system().set_open(false);
}

}  // namespace

constinit WarpFeature g_warp{};

bool WarpFeature::event_running() const noexcept { return game::event_running(); }

bool WarpFeature::request_event(std::string_view event_name) noexcept {
  return game::request_event(event_name);
}

bool WarpFeature::request_event_from(std::string_view event_name, const Mat34& starter_mtx,
                                     uptr actor) noexcept {
  return game::request_event_from(event_name, starter_mtx, actor);
}

void WarpFeature::format_state(StringSink& out) const noexcept {
  std::string_view state;
  if (std::holds_alternative<Requested>(state_))
    state = "starting";
  else if (std::holds_alternative<ArmedFallback>(state_))
    state = "armed";
  else if (last_abandoned_)
    state = last_timed_out_ ? "timed out" : "cancelled";
  else if (last_requested_)
    state = "done";
  if (state.empty() || last_map_.empty()) {
    out.cat("none");
    return;
  }
  out.cat(state, ": ");
  for (int i = 0; i < data_n_warp_maps; ++i) {
    if (last_map_.view() == data_warp_maps[i].name) {
      out.cat(data_warp_maps[i].label);
      return;
    }
  }
  out.cat(last_map_.view());
}

void WarpFeature::start_warp(std::string_view map, std::string_view spawn, bool has_starter,
                             std::string_view custom_event, bool silent) noexcept {
  last_map_.assign(map);
  last_spawn_.assign(spawn);
  last_requested_ = false;
  last_abandoned_ = false;
  last_timed_out_ = false;

  std::string_view arrival = kStandardArrival;
  if (!has_starter)
    arrival = kNoStarterArrival;
  else if (arrival_cutscenes && !custom_event.empty())
    arrival = custom_event;

  Route route{};
  route.map.assign(map);
  route.spawn.assign(spawn);
  route.has_starter = has_starter;
  route.silent = silent;
  if (game::request_banc_change(map, spawn, arrival)) {
    Requested r{route};
    r.timeout.start(kRequestTimeoutFrames);
    state_ = r;
  } else {
    if (auto gd = game::active_gamedata(); gd.has_value())
      (void)gd->set_str(game::field::kReservedNextMap, "");
    ArmedFallback a{route};
    a.timeout.start(kArmedTimeoutFrames);
    state_ = a;
    if (!silent)
      render::post_notice("warp ready: walk through any exit or loading zone");
  }
}

void WarpFeature::cancel() noexcept {
  if (pending()) {
    last_abandoned_ = true;
    render::post_notice("warp cancelled");
  } else {
    render::post_notice("no warp armed");
  }
  state_ = Idle{};
}

void WarpFeature::on_frame(bool /*menu_open*/) noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;

  auto fix_reservation = [&](bool has_starter, bool silent) {
    if (silent) {
      (void)gd->set_str(game::field::kReservedStarter, "");
      (void)gd->set_str(game::field::kReservedEvent, "");
      return;
    }
    if (!has_starter) {
      (void)gd->set_str(game::field::kReservedStarter, "");
      (void)gd->set_str(game::field::kReservedEvent, kNoStarterArrival);
    }
  };

  std::visit(
      Overloaded{
          [](Idle&) {},
          [&](Requested& req) {
            auto reserved = gd->get_str(game::field::kReservedNextMap);
            if (reserved.has_value() && *reserved == req.map.view()) {
              fix_reservation(req.has_starter, req.silent);
              last_requested_ = true;
              state_ = Idle{};
              return;
            }
            if (req.timeout.tick()) {
              (void)gd->set_str(game::field::kReservedNextMap, "");
              ArmedFallback a{req};
              a.timeout.start(kArmedTimeoutFrames);
              state_ = a;
            }
          },
          [&](ArmedFallback& armed) {
            auto reserved = gd->get_str(game::field::kReservedNextMap);
            if (reserved.has_value() && !reserved->empty()) {
              // Skip dungeon entrance transitions.
              if (is_dungeon_map(reserved->view()))
                return;
              (void)gd->set_str(game::field::kReservedNextMap, armed.map.view());
              (void)gd->set_str(game::field::kReservedSpawn, armed.spawn.view());
              fix_reservation(armed.has_starter, armed.silent);
              last_requested_ = true;
              state_ = Idle{};
              return;
            }
            if (armed.timeout.tick()) {
              last_abandoned_ = true;
              last_timed_out_ = true;
              state_ = Idle{};
              if (!armed.silent)
                render::post_notice("warp timed out");
            }
          },
      },
      state_);
}

void WarpFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("warps", [&](app::MenuBuilder& sub) {
    sub.submenu("places", [&](app::MenuBuilder& places) {
      for (int cat = 0; cat < WC_COUNT; ++cat) {
        bool has_maps = false;
        for (int m = 0; m < data_n_warp_maps && !has_maps; ++m)
          has_maps = data_warp_maps[m].category == cat;
        if (!has_maps)
          continue;
        places.submenu(data_warp_categories[cat], [&](app::MenuBuilder& cat_menu) {
          for (int m = 0; m < data_n_warp_maps; ++m) {
            if (data_warp_maps[m].category != cat)
              continue;
            const auto& wm = data_warp_maps[m];
            cat_menu.submenu(wm.label, [&](app::MenuBuilder& sp_menu) {
              for (int k = 0; k < wm.n; ++k) {
                const int si = wm.first + k;
                sp_menu.action(data_spawns[si].label,
                               [m, si]() noexcept { trigger_spawn_warp(m, si); });
              }
            });
          }
        });
      }
    });
  });
}

void WarpFeature::on_settings(app::SettingsVisitor& v) noexcept {
  v.visit("warp_arrival_cutscenes", arrival_cutscenes);
}

bool WarpFeature::remote_warp(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "cancel")) {
    cancel();
    out.cat("warp cancelled\n");
    return true;
  }
  if (iequals(args, "status")) {
    format_state(out);
    out.cat("\n");
    return true;
  }
  const usize sp = args.find(' ');
  if (sp == std::string_view::npos) {
    out.cat("err: warp <map> <spawn>\n");
    return true;
  }
  const std::string_view map = sv_slice(args, 0, sp);
  const std::string_view spawn = trim_ascii(sv_slice(args, sp + 1));
  age_feature().prepare_warp();
  start_warp(map, spawn, true, {}, false);
  out.cat("warp ", map, " ", spawn, "\n");
  return true;
}

std::span<const app::FeatureVerb> WarpFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("warp", &WarpFeature::remote_warp)};
  return kVerbs;
}

}  // namespace gz::features
