#include "app/remote_game.hpp"

#include <array>
#include <cmath>

#include "app/remote_menu.hpp"
#include "game/actors.hpp"
#include "game/events.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/nav_state.hpp"

namespace gz::app::remote {

namespace {

constexpr i32 kStillFrames = 8;
constexpr usize kNearSearch = 64;

constinit std::array<game::ActorNear, kNearSearch> g_near{};

bool nearest_named(std::string_view name, f32 radius) noexcept {
  const usize n = game::actors_near(radius, g_near);
  for (usize i = 0; i < n; ++i) {
    if (g_near[i].name.view() == name)
      return true;
  }
  return false;
}

// A menu item's value ("10 (bug)", "on", "250") is the one wanted: the whole of it, its number,
// or the name in its brackets, case aside.
bool value_is(std::string_view now, std::string_view want) noexcept {
  if (want.empty())
    return false;
  for (usize p = 0; p < now.size(); ++p) {
    if (p != 0 && now[p - 1] != '(')
      continue;
    const std::string_view rest = sv_slice(now, p);
    if (rest.size() < want.size() || !iequals(sv_slice(rest, 0, want.size()), want))
      continue;
    if (rest.size() == want.size() || rest[want.size()] == ' ' || rest[want.size()] == ')')
      return true;
  }
  return false;
}

Until until_kind(std::string_view w) noexcept {
  struct Name {
    std::string_view name;
    Until kind;
  };
  static constexpr Name kNames[] = {
      {"control", Until::Control}, {"dialog", Until::Dialog},     {"nodialog", Until::NoDialog},
      {"choice", Until::Choice},   {"event", Until::Event},       {"noevent", Until::NoEvent},
      {"paused", Until::Paused},   {"unpaused", Until::Unpaused}, {"map", Until::Map},
      {"moved", Until::Moved},     {"zr", Until::Zr},             {"still", Until::Still},
      {"actor", Until::Actor},     {"value", Until::Value},       {"wheel", Until::Wheel},
  };
  for (const auto& n : kNames) {
    if (iequals(w, n.name))
      return n.kind;
  }
  return Until::None;
}

bool starts_with_digit(std::string_view s) noexcept {
  return !s.empty() && ((s.front() >= '0' && s.front() <= '9') || s.front() == '.');
}

}  // namespace

bool game_paused() noexcept {
  const auto gd = game::active_gamedata();
  return gd.has_value() && gd->game_paused();
}

bool in_play() noexcept {
  if (const auto gd = game::active_gamedata(); gd.has_value()) {
    const std::string_view screen = gd->menu_screen_name();
    if (!screen.empty() && screen != "None")
      return false;
  }
  return game::link_actor() != 0 && game::read_link_state().action != 0;
}

bool has_control() noexcept {
  game::Dialog d;
  (void)game::read_dialog(d);
  return in_play() && !game::event_running() && !d.open() && !game_paused();
}

bool parse_condition(std::string_view args, Condition& c, i32& max) noexcept {
  std::string_view rest = trim_ascii(args);
  c = Condition{};
  c.metres = 10.0f;
  c.kind = until_kind(next_token(rest));
  if (auto pos = game::link_drawn_pos(); pos.has_value())
    c.from = *pos;
  rest = trim_ascii(rest);

  switch (c.kind) {
    case Until::None:
      return false;
    case Until::Value: {  // value <menu path> = <value>
      const usize eq = rest.find('=');
      if (eq == std::string_view::npos)
        return false;
      c.arg.assign(trim_ascii(sv_slice(rest, 0, eq)));
      rest = sv_slice(rest, eq + 1);
      c.want.assign(next_token(rest));
      if (c.arg.empty() || c.want.empty())
        return false;
      break;
    }
    case Until::Zr: {
      const auto n = parse_i64(next_token(rest));
      if (!n)
        return false;
      c.zr = static_cast<i32>(*n);
      break;
    }
    case Until::Moved:  // an optional distance first
      c.metres = 1.0f;
      if (starts_with_digit(rest)) {
        const auto m = parse_f64(next_token(rest));
        if (!m || *m <= 0.0)
          return false;
        c.metres = static_cast<f32>(*m);
      }
      break;
    case Until::Map:
    case Until::Actor: {
      const std::string_view name = next_token(rest);
      if (name.empty())
        return false;
      c.arg.assign(name);
      break;
    }
    default:
      break;
  }

  for (std::string_view word = next_token(rest); !word.empty(); word = next_token(rest)) {
    if (iequals(word, "max")) {
      const auto n = parse_i64(next_token(rest));
      if (!n || *n <= 0)
        return false;
      max = static_cast<i32>(*n);
    } else if (iequals(word, "within") && c.kind == Until::Actor) {
      const auto m = parse_f64(next_token(rest));
      if (!m || *m <= 0.0)
        return false;
      c.metres = static_cast<f32>(*m);
    } else {
      return false;
    }
  }
  return true;
}

bool condition_met(Condition& c) noexcept {
  game::Dialog d;
  switch (c.kind) {
    case Until::Control: return has_control();
    case Until::Dialog: return game::read_dialog(d) && d.open();
    case Until::NoDialog: return game::read_dialog(d) && !d.open();
    case Until::Choice: return game::read_dialog(d) && d.state == game::DialogState::Choice;
    case Until::Event: return game::event_running();
    case Until::NoEvent: return !game::event_running();
    case Until::Paused: return game::active_gamedata().has_value() && game_paused();
    case Until::Unpaused: return game::active_gamedata().has_value() && !game_paused();
    case Until::Wheel: return game::wheel_phase() == 2;
    case Until::Map: {
      const auto gd = game::active_gamedata();
      if (!gd.has_value())
        return false;
      const auto map = gd->get_str(game::field::kCurrentMap);
      return map.has_value() && map->view() == c.arg.view() && in_play();
    }
    case Until::Actor: return nearest_named(c.arg.view(), c.metres);
    case Until::Still: {
      const auto s = game::read_link_state();
      const bool rest = has_control() && s.has_velocity &&
                        std::hypot(s.velocity.x, s.velocity.z) < 0.01f &&
                        s.velocity.y > -0.01f && s.velocity.y < 0.01f;
      c.still_for = rest ? c.still_for + 1 : 0;
      return c.still_for >= kStillFrames;
    }
    case Until::Zr: return game::read_link_state().zr == c.zr;
    case Until::Moved: {
      if (!has_control())
        return false;
      const auto now = game::link_drawn_pos();
      if (!now.has_value())
        return false;
      return dist_sq(*now, c.from) > c.metres * c.metres;
    }
    case Until::Value: {
      FixedString<160> now;
      auto sink = now.sink();
      return menu_path_value(c.arg.view(), sink) && value_is(now.view(), c.want.view());
    }
    case Until::None: break;
  }
  return true;
}

void condition_usage(StringSink& out, std::string_view max_what) noexcept {
  out.append(
      "control, dialog, nodialog, choice, event, noevent, paused, unpaused, wheel (the item wheel "
      "open, taking the stick), moved [metres] (somewhere else, with control), still (control and "
      "at rest for 8 frames), zr <item number>, value <menu path> = <value>, map <name> (loaded) "
      "or actor <name> [within <metres>], then max <");
  out.cat(max_what, ">\n");
}

void trace_text(StringSink& out) noexcept {
  const auto pos = game::link_drawn_pos().value_or(Vec3{});
  const auto s = game::read_link_state();
  out.cat("t y=", Fixed{pos.y, 3});
  if (s.has_velocity) {
    out.cat(" vy=", Fixed{s.velocity.y, 3}, " hs=");
    out.cat(Fixed{std::hypot(s.velocity.x, s.velocity.z), 3});
  } else {
    out.cat(" vy=- hs=-");
  }
  out.cat(" x=", Fixed{pos.x, 3}, " z=", Fixed{pos.z, 3});
  auto field = [&out](std::string_view name, i32 v) noexcept {
    out.cat(' ', name, '=', v);
  };
  field("hand", s.hand);
  field("zr", s.zr);
  field("paused", game_paused() ? 1 : 0);
  field("lock", s.lock);
  field("ground", s.ground);
  field("act", s.action);
  field("wpn", s.weapon);
}

}  // namespace gz::app::remote
