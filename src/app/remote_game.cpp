#include "app/remote_game.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <optional>

#include "app/remote_args.hpp"
#include "app/remote_menu.hpp"
#include "app/settings.hpp"
#include "app/ui/menu.hpp"
#include "features/scene/warp.hpp"
#include "game/actors.hpp"
#include "game/events.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/nav_state.hpp"

namespace gz::app::remote {

namespace {

constexpr i32 kStillFrames = 8;

constinit std::array<game::ActorNear, kNearSearch> g_near{};

// One of Link's numbers as status and trace print it, as settings > high precision status says: on,
// the game's own f32, all of it (9 significant digits read back as the very number the game holds,
// so a tool can compare a place or a speed with the one it asked for); off, the 3 decimals (1 for
// the facing) a script written against the old text expects. The watches have a setting of their
// own (watches.cpp).
void number_text(f64 value, bool facing, char* buf, usize cap) noexcept {
  if (core_settings().high_precision_status)
    std::snprintf(buf, cap, "%.9g", value);
  else
    std::snprintf(buf, cap, facing ? "%.1f" : "%.3f", value);
}

// "vy=6.125 hs=5", or "vy=- hs=-" where Link's velocity isn't known.
FixedString<64> motion_text(const game::LinkState& s) noexcept {
  std::array<char, 64> buf{};
  if (s.has_velocity) {
    std::array<char, 32> vy{}, hs{};
    number_text(static_cast<f64>(s.velocity.y), false, vy.data(), vy.size());
    number_text(std::hypot(s.velocity.x, s.velocity.z), false, hs.data(), hs.size());
    std::snprintf(buf.data(), buf.size(), "vy=%s hs=%s", vy.data(), hs.data());
  } else {
    std::snprintf(buf.data(), buf.size(), "vy=- hs=-");
  }
  return FixedString<64>(std::string_view(buf.data()));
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
  static constexpr std::array<Name, 15> kNames{{
      {"control", Until::Control}, {"dialog", Until::Dialog},     {"nodialog", Until::NoDialog},
      {"choice", Until::Choice},   {"event", Until::Event},       {"noevent", Until::NoEvent},
      {"paused", Until::Paused},   {"unpaused", Until::Unpaused}, {"map", Until::Map},
      {"moved", Until::Moved},     {"zr", Until::Zr},             {"still", Until::Still},
      {"actor", Until::Actor},     {"value", Until::Value},       {"wheel", Until::Wheel},
  }};
  for (const auto& n : kNames) {
    if (iequals(w, n.name))
      return n.kind;
  }
  return Until::None;
}

bool starts_with_digit(std::string_view s) noexcept {
  return !s.empty() && ((s.front() >= '0' && s.front() <= '9') || s.front() == '.');
}

// A number condition's field: the word, or nullopt if it isn't one of Link's readings.
std::optional<LinkField> link_field_of(std::string_view word) noexcept {
  if (iequals(word, "x"))
    return LinkField::X;
  if (iequals(word, "y"))
    return LinkField::Y;
  if (iequals(word, "z"))
    return LinkField::Z;
  if (iequals(word, "facing"))
    return LinkField::Facing;
  if (iequals(word, "vy"))
    return LinkField::Vy;
  if (iequals(word, "hs"))
    return LinkField::Hs;
  if (iequals(word, "act"))
    return LinkField::Act;
  if (iequals(word, "ground"))
    return LinkField::Ground;
  return std::nullopt;
}

// A number condition's comparison: the word, or nullopt if it isn't one.
std::optional<Compare> compare_of(std::string_view word) noexcept {
  if (word == "<")
    return Compare::Lt;
  if (word == "<=")
    return Compare::Le;
  if (word == ">")
    return Compare::Gt;
  if (word == ">=")
    return Compare::Ge;
  if (word == "=")
    return Compare::Eq;
  return std::nullopt;
}

bool compare_met(f32 now, Compare op, f32 want) noexcept {
  switch (op) {
    case Compare::Lt: return now < want;
    case Compare::Le: return now <= want;
    case Compare::Gt: return now > want;
    case Compare::Ge: return now >= want;
    case Compare::Eq: return now == want;
  }
  return false;
}

// One of Link's readings for a number condition: false where the game doesn't give it (as status
// shows it: -1, or the velocity unknown).
bool link_field_now(LinkField field, f32& out) noexcept {
  if (field == LinkField::X || field == LinkField::Y || field == LinkField::Z) {
    const auto pos = game::link_drawn_pos();
    if (!pos.has_value())
      return false;
    out = field == LinkField::X ? pos->x : (field == LinkField::Y ? pos->y : pos->z);
    return true;
  }
  const auto s = game::read_link_state();
  switch (field) {
    case LinkField::Facing: out = s.facing; return true;  // degrees, 0 = +z (0 too where unknown)
    case LinkField::Vy:
      if (!s.has_velocity)
        return false;
      out = s.velocity.y;
      return true;
    case LinkField::Hs:
      if (!s.has_velocity)
        return false;
      out = std::hypot(s.velocity.x, s.velocity.z);
      return true;
    case LinkField::Act:
      if (s.action < 0)
        return false;
      out = static_cast<f32>(s.action);
      return true;
    case LinkField::Ground:
      if (s.ground < 0)
        return false;
      out = static_cast<f32>(s.ground);
      return true;
    default:
      return false;
  }
}

}  // namespace

bool nearest_named(std::string_view name, f32 radius, game::ActorNear* out) noexcept {
  const usize n = game::actors_near(radius, g_near);
  for (const game::ActorNear& a : std::span(g_near).first(n)) {
    if (a.name.view() == name) {
      if (out)
        *out = a;
      return true;
    }
  }
  return false;
}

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
  const std::string_view what = next_token(rest);
  c.kind = until_kind(what);
  if (auto pos = game::link_drawn_pos(); pos.has_value())
    c.from = *pos;
  rest = trim_ascii(rest);

  if (const auto field = link_field_of(what); field.has_value()) {
    // <field> <op> <number>: Link's own number, as status shows it (100.5, -20)
    c.kind = Until::Link;
    c.field = *field;
    const auto op = compare_of(next_token(rest));
    const auto value = parse_decimal(next_token(rest));
    if (!op || !value)
      return false;
    c.op = *op;
    c.value = static_cast<f32>(*value);
  }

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
      const auto n = parse_int(next_token(rest));
      if (!n)
        return false;
      c.zr = *n;
      break;
    }
    case Until::Moved:  // an optional distance first
      c.metres = 1.0f;
      if (starts_with_digit(rest)) {
        const auto m = parse_decimal(next_token(rest));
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
      const auto n = parse_int(next_token(rest));
      if (!n || *n <= 0)
        return false;
      max = *n;
    } else if (iequals(word, "within") && c.kind == Until::Actor) {
      const auto m = parse_decimal(next_token(rest));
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
    case Until::Link: {
      f32 now = 0.0f;
      return link_field_now(c.field, now) && compare_met(now, c.op, c.value);
    }
    case Until::None: break;
  }
  return true;
}

void condition_usage(StringSink& out, std::string_view max_what) noexcept {
  out.append(
      "control, dialog, nodialog, choice, event, noevent, paused, unpaused, wheel (the item wheel "
      "open, taking the stick), moved [metres] (somewhere else, with control), still (control and "
      "at rest for 8 frames), zr <item number>, value <menu path> = <value>, map <name> (loaded), "
      "actor <name> [within <metres>], or x, y, z, facing, vy, hs, act, ground with < <= > >= = "
      "and a number (the readings status shows), then max <");
  out.cat(max_what, ">\n");
}

void trace_text(StringSink& out) noexcept {
  const auto pos = game::link_drawn_pos().value_or(Vec3{});
  const auto s = game::read_link_state();
  std::array<char, 32> y{}, x{}, z{};
  number_text(static_cast<f64>(pos.y), false, y.data(), y.size());
  number_text(static_cast<f64>(pos.x), false, x.data(), x.size());
  number_text(static_cast<f64>(pos.z), false, z.data(), z.size());
  const auto motion = motion_text(s);
  reply_printf(out, true,
               "t y=%s %s x=%s z=%s hand=%d zr=%d paused=%d lock=%d ground=%d act=%d wpn=%d",
               y.data(), motion.c_str(), x.data(), z.data(), s.hand, s.zr, game_paused() ? 1 : 0,
               s.lock, s.ground, s.action, s.weapon);
}

void status_text(StringSink& out, bool held) noexcept {
  const auto s = game::read_link_state();
  const auto at = game::link_drawn_pos();
  const Vec3 pos = at.value_or(Vec3{});
  const auto gd = game::active_gamedata();
  FixedString<64> map;
  if (gd.has_value()) {
    if (auto m = gd->get_str(game::field::kCurrentMap); m.has_value())
      map = *m;
  }
  if (map.empty())
    map.assign("?");
  FixedString<96> warp;
  {
    auto ws = warp.sink();
    features::warp_feature().format_state(ws);
  }
  if (warp.empty())
    warp.assign("-");
  const auto motion = motion_text(s);
  game::Dialog d;
  (void)game::read_dialog(d);
  std::array<char, 24> dialog{};
  if (d.state == game::DialogState::Choice)
    std::snprintf(dialog.data(), dialog.size(), "choice:%d", d.cursor);
  else if (d.state == game::DialogState::Other)
    std::snprintf(dialog.data(), dialog.size(), "other:%d", d.raw);
  else
    std::snprintf(dialog.data(), dialog.size(), "%.*s", pf_len(game::dialog_state_name(d.state)),
                  game::dialog_state_name(d.state).data());
  FixedString<64> event = game::current_event_flow_name();
  if (event.empty())
    event.assign(game::event_running() ? "?" : "-");
  std::string_view screen = gd.has_value() ? gd->menu_screen_name() : std::string_view{};
  if (screen.empty())
    screen = "-";
  static constexpr std::array<const char*, 3> kWheel{"closed", "opening", "open"};
  const i32 wheel = game::wheel_phase();
  std::array<char, 32> x{}, y{}, z{}, facing{};
  number_text(static_cast<f64>(pos.x), false, x.data(), x.size());
  number_text(static_cast<f64>(pos.y), false, y.data(), y.size());
  number_text(static_cast<f64>(pos.z), false, z.data(), z.size());
  number_text(static_cast<f64>(s.facing), true, facing.data(), facing.size());
  // whole, as long as they are: a line too long for the reply loses its end
  reply_printf(out, true,
               "screen=%.*s wheel=%s dialog=%s msg=%s event=%s frame=%u map=%s link=%s x=%s "
               "y=%s z=%s facing=%s %s hand=%d zr=%d lock=%d ground=%d act=%d wpn=%d "
               "held=%d menu=%d game_paused=%d warp=%s",
               pf_len(screen), screen.data(), wheel >= 0 && wheel <= 2 ? kWheel[wheel] : "-",
               dialog.data(), d.msg.empty() ? "-" : d.msg.c_str(), event.c_str(),
               static_cast<unsigned>(game::frame_counter()), map.c_str(), at ? "yes" : "no",
               x.data(), y.data(), z.data(), facing.data(), motion.c_str(), s.hand, s.zr, s.lock,
               s.ground, s.action, s.weapon, held ? 1 : 0, menu_system().is_open() ? 1 : 0,
               game_paused() ? 1 : 0, warp.c_str());
}

}  // namespace gz::app::remote
