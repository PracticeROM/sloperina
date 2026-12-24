#include "app/remote_game.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <optional>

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

// Link's numbers read once for status, trace and the number conditions.
struct LinkReadings {
  std::optional<Vec3> pos{};
  game::LinkState state{};
  std::optional<u32> frame{};
};

LinkReadings read_link_readings() noexcept {
  LinkReadings r{};
  r.pos = game::link_drawn_pos();
  r.state = game::read_link_state();
  r.frame = game::frame_counter_opt();
  return r;
}

std::optional<f64> reading_x(const LinkReadings& r) noexcept {
  return r.pos ? std::optional<f64>{r.pos->x} : std::nullopt;
}
std::optional<f64> reading_y(const LinkReadings& r) noexcept {
  return r.pos ? std::optional<f64>{r.pos->y} : std::nullopt;
}
std::optional<f64> reading_z(const LinkReadings& r) noexcept {
  return r.pos ? std::optional<f64>{r.pos->z} : std::nullopt;
}
std::optional<f64> reading_facing(const LinkReadings& r) noexcept {
  return r.state.has_facing ? std::optional<f64>{r.state.facing} : std::nullopt;
}
std::optional<f64> reading_vy(const LinkReadings& r) noexcept {
  return r.state.has_velocity ? std::optional<f64>{r.state.velocity.y} : std::nullopt;
}
std::optional<f64> reading_hs(const LinkReadings& r) noexcept {
  return r.state.has_velocity ? std::optional<f64>{std::hypot(r.state.velocity.x, r.state.velocity.z)}
                              : std::nullopt;
}
std::optional<f64> reading_hand(const LinkReadings& r) noexcept {
  return r.state.hand >= 0 ? std::optional<f64>{r.state.hand} : std::nullopt;
}
std::optional<f64> reading_zr(const LinkReadings& r) noexcept {
  return r.state.has_player && r.state.zr >= -1 ? std::optional<f64>{r.state.zr} : std::nullopt;
}
std::optional<f64> reading_lock(const LinkReadings& r) noexcept {
  return r.state.lock >= 0 ? std::optional<f64>{r.state.lock} : std::nullopt;
}
std::optional<f64> reading_ground(const LinkReadings& r) noexcept {
  return r.state.ground >= 0 ? std::optional<f64>{r.state.ground} : std::nullopt;
}
std::optional<f64> reading_act(const LinkReadings& r) noexcept {
  return r.state.action >= 0 ? std::optional<f64>{r.state.action} : std::nullopt;
}
std::optional<f64> reading_wpn(const LinkReadings& r) noexcept {
  return r.state.weapon >= 0 ? std::optional<f64>{r.state.weapon} : std::nullopt;
}
std::optional<f64> reading_frame(const LinkReadings& r) noexcept {
  return r.frame ? std::optional<f64>{*r.frame} : std::nullopt;
}

// The table: status and trace print every reading from it and a condition looks its word up in it.
struct Reading {
  std::string_view name;
  std::optional<f64> (*now)(const LinkReadings&) noexcept;
  int decimals;  // 3, 1 for facing, 0 for whole numbers
};

constexpr std::array<Reading, kLinkFieldCount> kReadings{{
    {"x", reading_x, 3},
    {"y", reading_y, 3},
    {"z", reading_z, 3},
    {"facing", reading_facing, 1},
    {"vy", reading_vy, 3},
    {"hs", reading_hs, 3},
    {"hand", reading_hand, 0},
    {"zr", reading_zr, 0},
    {"lock", reading_lock, 0},
    {"ground", reading_ground, 0},
    {"act", reading_act, 0},
    {"wpn", reading_wpn, 0},
    {"frame", reading_frame, 0},
}};

// One reading as status and trace print it: with `full`, the game's own f32 (9 significant digits
// read back as the very number the game holds); without, 3 decimals (1 for facing), as before. A
// reading the game doesn't give is "-". The watches have a setting of their own (watches.cpp).
FixedString<32> reading_text(LinkField field, const LinkReadings& r, bool full) noexcept {
  FixedString<32> out{};
  const usize at = std::to_underlying(field);
  const auto value =
      at < kReadings.size() ? kReadings[at].now(r) : std::optional<f64>{};
  if (!value) {
    out.assign("-");
  } else if (kReadings[at].decimals == 0) {
    out.cat(Fixed{*value, 0});
  } else if (full) {
    std::array<char, 32> buf{};
    std::snprintf(buf.data(), buf.size(), "%.9g", *value);
    out.assign(std::string_view(buf.data()));
  } else {
    out.cat(Fixed{*value, kReadings[at].decimals});
  }
  return out;
}

// "vy=6.125 hs=5", or "vy=- hs=-" where Link's velocity isn't known.
FixedString<64> motion_text(const LinkReadings& r, bool full) noexcept {
  FixedString<64> out{};
  auto sink = out.sink();
  sink.cat("vy=", reading_text(LinkField::Vy, r, full), " hs=",
           reading_text(LinkField::Hs, r, full));
  return out;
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

template <typename E>
struct NamedValue {
  std::string_view word;
  E value;
};

// The value named by `word` (case-insensitive), or nullopt when the table doesn't name it.
template <typename E, usize N>
constexpr std::optional<E> lookup_word(std::string_view word,
                                       const std::array<NamedValue<E>, N>& names) noexcept {
  for (const NamedValue<E>& n : names) {
    if (iequals(word, n.word))
      return n.value;
  }
  return std::nullopt;
}

Until until_kind(std::string_view w) noexcept {
  static constexpr std::array<NamedValue<Until>, 15> kNames{{
      {"control", Until::Control}, {"dialog", Until::Dialog},     {"nodialog", Until::NoDialog},
      {"choice", Until::Choice},   {"event", Until::Event},       {"noevent", Until::NoEvent},
      {"paused", Until::Paused},   {"unpaused", Until::Unpaused}, {"map", Until::Map},
      {"moved", Until::Moved},     {"zr", Until::Zr},             {"still", Until::Still},
      {"actor", Until::Actor},     {"value", Until::Value},       {"wheel", Until::Wheel},
  }};
  return lookup_word(w, kNames).value_or(Until::None);
}

bool starts_with_digit(std::string_view s) noexcept {
  return !s.empty() && ((s.front() >= '0' && s.front() <= '9') || s.front() == '.');
}

// A number condition's field: the word, or nullopt if it isn't one of Link's readings.
std::optional<LinkField> link_field_of(std::string_view word) noexcept {
  for (usize i = 0; i < kReadings.size(); ++i) {
    if (iequals(word, kReadings[i].name))
      return static_cast<LinkField>(i);
  }
  return std::nullopt;
}

// A number condition's comparison: the word, or nullopt if it isn't one.
std::optional<Compare> compare_of(std::string_view word) noexcept {
  static constexpr std::array<NamedValue<Compare>, 5> kNames{{
      {"<", Compare::Lt}, {"<=", Compare::Le}, {">", Compare::Gt},
      {">=", Compare::Ge}, {"=", Compare::Eq},
  }};
  return lookup_word(word, kNames);
}

bool compare_met(f64 now, Compare op, f64 want) noexcept {
  switch (op) {
    case Compare::Lt: return now < want;
    case Compare::Le: return now <= want;
    case Compare::Gt: return now > want;
    case Compare::Ge: return now >= want;
    case Compare::Eq: return now == want;
  }
  return false;
}

bool reading_met(LinkField field, Compare op, f64 want) noexcept {
  const LinkReadings r = read_link_readings();
  const auto now = kReadings[std::to_underlying(field)].now(r);
  return now.has_value() && compare_met(*now, op, want);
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
  const auto s = game::read_link_state();
  return s.has_link && s.action != 0;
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
    // <field> <op> <number>: Link's own number, as status shows it (100.5, -20). "zr <item>"
    // without an operator stays the older condition.
    std::string_view probe = rest;
    if (const auto op = compare_of(next_token(probe)); op.has_value()) {
      const auto value = parse_decimal(next_token(probe));
      if (!value)
        return false;
      c.kind = Until::Link;
      c.field = *field;
      c.op = *op;
      c.value = *value;
      rest = probe;
    } else if (!iequals(what, "zr")) {
      return false;
    }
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
    case Until::Zr: return reading_met(LinkField::Zr, Compare::Eq, static_cast<f64>(c.zr));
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
    case Until::Link: return reading_met(c.field, c.op, c.value);
    case Until::None: break;
  }
  return true;
}

void condition_usage(StringSink& out, std::string_view max_what) noexcept {
  out.append(
      "control, dialog, nodialog, choice, event, noevent, paused, unpaused, wheel (the item wheel "
      "open, taking the stick), moved [metres] (somewhere else, with control), still (control and "
      "at rest for 8 frames), zr <item number>, value <menu path> = <value>, map <name> (loaded), "
      "actor <name> [within <metres>], or x, y, z, facing, vy, hs, hand, zr, lock, ground, act, "
      "wpn, frame with < <= > >= = and a number (the readings status shows), then max <");
  out.cat(max_what, ">\n");
}

void trace_text(StringSink& out, bool full) noexcept {
  const LinkReadings r = read_link_readings();
  const auto y = reading_text(LinkField::Y, r, full);
  const auto x = reading_text(LinkField::X, r, full);
  const auto z = reading_text(LinkField::Z, r, full);
  const auto hand = reading_text(LinkField::Hand, r, full);
  const auto zr = reading_text(LinkField::Zr, r, full);
  const auto lock = reading_text(LinkField::Lock, r, full);
  const auto ground = reading_text(LinkField::Ground, r, full);
  const auto act = reading_text(LinkField::Act, r, full);
  const auto wpn = reading_text(LinkField::Wpn, r, full);
  const auto motion = motion_text(r, full);
  reply_printf(out, true,
               "t y=%s %s x=%s z=%s hand=%s zr=%s paused=%d lock=%s ground=%s act=%s wpn=%s",
               y.c_str(), motion.c_str(), x.c_str(), z.c_str(), hand.c_str(), zr.c_str(),
               game_paused() ? 1 : 0, lock.c_str(), ground.c_str(), act.c_str(), wpn.c_str());
}

void status_text(StringSink& out, bool held, bool full) noexcept {
  const LinkReadings r = read_link_readings();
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
  const auto motion = motion_text(r, full);
  game::Dialog d;
  (void)game::read_dialog(d);
  FixedString<24> dialog{};
  if (d.state == game::DialogState::Choice)
    dialog.cat("choice:", d.cursor);
  else if (d.state == game::DialogState::Other)
    dialog.cat("other:", d.raw);
  else
    dialog.assign(game::dialog_state_name(d.state));
  FixedString<64> event = game::current_event_flow_name();
  if (event.empty())
    event.assign(game::event_running() ? "?" : "-");
  std::string_view screen = gd.has_value() ? gd->menu_screen_name() : std::string_view{};
  if (screen.empty())
    screen = "-";
  static constexpr std::array<const char*, 3> kWheel{"closed", "opening", "open"};
  const i32 wheel = game::wheel_phase();
  const auto x = reading_text(LinkField::X, r, full);
  const auto y = reading_text(LinkField::Y, r, full);
  const auto z = reading_text(LinkField::Z, r, full);
  const auto facing = reading_text(LinkField::Facing, r, full);
  const auto frame = reading_text(LinkField::Frame, r, full);
  const auto hand = reading_text(LinkField::Hand, r, full);
  const auto zr = reading_text(LinkField::Zr, r, full);
  const auto lock = reading_text(LinkField::Lock, r, full);
  const auto ground = reading_text(LinkField::Ground, r, full);
  const auto act = reading_text(LinkField::Act, r, full);
  const auto wpn = reading_text(LinkField::Wpn, r, full);
  reply_printf(out, true,
               "screen=%.*s wheel=%s dialog=%s msg=%s event=%s frame=%s map=%s link=%s x=%s "
               "y=%s z=%s facing=%s %s hand=%s zr=%s lock=%s ground=%s act=%s wpn=%s "
               "held=%d menu=%d game_paused=%d warp=%s",
               pf_len(screen), screen.data(), wheel >= 0 && wheel <= 2 ? kWheel[wheel] : "-",
               dialog.c_str(), d.msg.empty() ? "-" : d.msg.c_str(), event.c_str(), frame.c_str(),
               map.c_str(), r.pos ? "yes" : "no", x.c_str(), y.c_str(), z.c_str(), facing.c_str(),
               motion.c_str(), hand.c_str(), zr.c_str(), lock.c_str(), ground.c_str(), act.c_str(),
               wpn.c_str(), held ? 1 : 0, menu_system().is_open() ? 1 : 0, game_paused() ? 1 : 0,
               warp.c_str());
}

}  // namespace gz::app::remote
