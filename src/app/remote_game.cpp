#include "app/remote_game.hpp"

#include <array>
#include <cmath>
#include <cstdio>

#include "app/remote_args.hpp"
#include "app/remote_menu.hpp"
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

// "vy=6.125 hs=5.000", or "vy=- hs=-" where Link's velocity isn't known.
FixedString<48> motion_text(const game::LinkState& s) noexcept {
  std::array<char, 48> buf{};
  if (s.has_velocity)
    std::snprintf(buf.data(), buf.size(), "vy=%.3f hs=%.3f", static_cast<double>(s.velocity.y),
                  static_cast<double>(std::hypot(s.velocity.x, s.velocity.z)));
  else
    std::snprintf(buf.data(), buf.size(), "vy=- hs=-");
  return FixedString<48>(std::string_view(buf.data()));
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

// The conditions of "wait until" and "repeat until", with their rows of docs/REMOTE.md.
struct UntilName {
  std::string_view name;
  Until kind;
  [[no_unique_address]] VerbDoc doc;
};
constexpr std::array<UntilName, 15> kUntilNames{{
    {"control", Until::Control,
     {"control", "The game in play: no event, no message window, not paused."}},
    {"still", Until::Still,
     {"still",
      "`control`, and Link at rest for 8 frames: after a warp he slides in, and the item wheel "
      "won't open until he has stopped."}},
    {"moved", Until::Moved,
     {"moved [metres]",
      "`control`, and Link more than that far (1 m unless said) from where the wait began: a "
      "warp or a teleport has landed."}},
    {"map", Until::Map, {"map <name>", "That map, loaded and in play."}},
    {"dialog", Until::Dialog, {"dialog", "A message window is open."}},
    {"nodialog", Until::NoDialog, {"nodialog", "No message window is open."}},
    {"choice", Until::Choice, {"choice", "The message window is at a choice."}},
    {"event", Until::Event, {"event", "An event is running."}},
    {"noevent", Until::NoEvent, {"noevent", "No event is running."}},
    {"paused", Until::Paused, {"paused", "The game is paused (`game_paused=1` in `status`)."}},
    {"unpaused", Until::Unpaused, {"unpaused", "The game is not paused."}},
    {"wheel", Until::Wheel, {"wheel", "The item wheel is open and taking the stick."}},
    {"zr", Until::Zr, {"zr <item number>", "That item is on ZR (`status` shows the number)."}},
    {"actor", Until::Actor,
     {"actor <name> [within <metres>]",
      "An actor of that name is running within that distance of Link (10 m unless said)."}},
    {"value", Until::Value,
     {"value <menu path> = <value>",
      "The menu item's value as `get` shows it: the whole of it, its number, or the name in its "
      "brackets (`bug` for `10 (bug)`)."}},
}};

Until until_kind(std::string_view w) noexcept {
  for (const auto& n : kUntilNames) {
    if (iequals(w, n.name))
      return n.kind;
  }
  return Until::None;
}

bool starts_with_digit(std::string_view s) noexcept {
  return !s.empty() && ((s.front() >= '0' && s.front() <= '9') || s.front() == '.');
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

#ifdef GZ_REMOTE_DOCS
void for_each_condition_doc(FnRef<void(const VerbDoc&)> fn) noexcept {
  for (const UntilName& n : kUntilNames)
    fn(n.doc);
}
#endif

void trace_text(StringSink& out) noexcept {
  const auto pos = game::link_drawn_pos().value_or(Vec3{});
  const auto s = game::read_link_state();
  const auto motion = motion_text(s);
  reply_printf(out, true,
               "t y=%.3f %s x=%.3f z=%.3f hand=%d zr=%d paused=%d lock=%d ground=%d act=%d wpn=%d",
               static_cast<double>(pos.y), motion.c_str(), static_cast<double>(pos.x),
               static_cast<double>(pos.z), s.hand, s.zr, game_paused() ? 1 : 0, s.lock, s.ground,
               s.action, s.weapon);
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
  // whole, as long as they are: a line too long for the reply loses its end
  reply_printf(out, true,
               "screen=%.*s wheel=%s dialog=%s msg=%s event=%s frame=%u map=%s link=%s x=%.3f "
               "y=%.3f z=%.3f facing=%.1f %s hand=%d zr=%d lock=%d ground=%d act=%d wpn=%d "
               "held=%d menu=%d game_paused=%d warp=%s",
               pf_len(screen), screen.data(), wheel >= 0 && wheel <= 2 ? kWheel[wheel] : "-",
               dialog.data(), d.msg.empty() ? "-" : d.msg.c_str(), event.c_str(),
               static_cast<unsigned>(game::frame_counter()), map.c_str(), at ? "yes" : "no",
               static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z),
               static_cast<double>(s.facing), motion.c_str(), s.hand, s.zr, s.lock, s.ground,
               s.action, s.weapon, held ? 1 : 0, menu_system().is_open() ? 1 : 0,
               game_paused() ? 1 : 0, warp.c_str());
}

}  // namespace gz::app::remote
