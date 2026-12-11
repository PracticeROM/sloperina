#include "features/views/watches.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <limits>

#include "app/binds.hpp"
#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/hash.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "features/scene/timeofday.hpp"
#include "features/views/airwall.hpp"
#include "features/views/drownview.hpp"
#include "features/views/interactview.hpp"
#include "game/offsets.hpp"
#include "game/actors.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/phive.hpp"
#include "platform/input.hpp"
#include "platform/time.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constinit WatchesStore g_watches_store{};

constexpr std::array<std::string_view, kBuiltinWatchCount> kBuiltinNames = {{
    "X",          "Y",          "Z",          "speed",      "y speed",
    "facing",     "health",     "rupees",     "magic",      "map",
    "age",        "frame",      "timer",      "lag",        "action",
    "on ground",  "airwall",    "js height",  "safety",     "safety flg",
    "time",       "door close", "drown",      "fade out",   "respawn",
    "drown st",   "respawn X",  "respawn Y",  "respawn Z",
}};

constexpr std::array<std::string_view, 3> kInputStyles = {{"row", "controller", "minimal"}};
constexpr std::array<std::string_view, 3> kInputSizes = {{"small", "medium", "large"}};
constexpr std::array<std::string_view, 5> kCornerLabels = {
    {"top-left", "top-right", "bottom-left", "bottom-right", "custom"}};
constexpr std::array<std::string_view, 3> kAttachLabels = {
    {"off", "above watches", "below watches"}};

BuiltinWatchEntry* builtin_entry(BuiltinWatch id) noexcept {
  const usize idx = std::to_underlying(id);
  return idx < kBuiltinWatchCount ? &g_watches_store.builtins[idx] : nullptr;
}

}  // namespace

constinit WatchesFeature g_watches{};
WatchesStore& WatchesFeature::store() noexcept { return g_watches_store; }

std::string_view WatchesFeature::builtin_default_name(BuiltinWatch id) noexcept {
  const usize idx = std::to_underlying(id);
  return idx < kBuiltinWatchCount ? kBuiltinNames[idx] : std::string_view{"?"};
}

void WatchesFeature::ensure_builtins_init() noexcept {
  if (builtins_ready_)
    return;
  for (usize i = 0; i < kBuiltinWatchCount; ++i) {
    store().builtins[i] = BuiltinWatchEntry{};
    store().builtins[i].id = static_cast<BuiltinWatch>(i);
  }
  // Default visible watches: X, Y, Z, Facing, Speed, JsHeight.
  for (const auto id : {BuiltinWatch::X, BuiltinWatch::Y, BuiltinWatch::Z, BuiltinWatch::Facing,
                        BuiltinWatch::Speed, BuiltinWatch::JsHeight})
    store().builtins[std::to_underlying(id)].enabled = true;
  builtins_ready_ = true;
}

void WatchesFeature::on_init() noexcept { ensure_builtins_init(); }

bool WatchesFeature::builtin_enabled(BuiltinWatch id) const noexcept {
  const auto* e = builtin_entry(id);
  return e && e->enabled;
}

void WatchesFeature::set_builtin_enabled(BuiltinWatch id, bool on) noexcept {
  ensure_builtins_init();
  if (auto* e = builtin_entry(id))
    e->enabled = on;
}

void WatchesFeature::set_builtin_label(BuiltinWatch id, std::string_view label) noexcept {
  ensure_builtins_init();
  if (auto* e = builtin_entry(id))
    e->custom_label.assign(label);
}

std::string_view WatchesFeature::builtin_label(BuiltinWatch id) const noexcept {
  const auto* e = builtin_entry(id);
  if (!e)
    return "?";
  return e->custom_label.empty() ? kBuiltinNames[std::to_underlying(id)] : e->custom_label.view();
}

void WatchesFeature::set_builtin_locked(BuiltinWatch id, bool on) noexcept {
  ensure_builtins_init();
  auto* e = builtin_entry(id);
  if (!e)
    return;
  e->locked = on;
  const bool drown = id == BuiltinWatch::Drown || id == BuiltinWatch::DrownState ||
                     id == BuiltinWatch::FadeOut || id == BuiltinWatch::Respawn;
  if (drown) {
    e->locked = drownview_feature().lock_set(on) && on;
  } else if (on && id == BuiltinWatch::TimeOfDay) {
    e->locked_u32 = timeofday_feature().get_seconds().value_or(0u);
  } else if (on && id == BuiltinWatch::DoorClose) {
    const auto addr = interactview_feature().door_close_address();
    const auto v = addr ? to_optional(game::active_env().mem->read<f32>(*addr)) : std::nullopt;
    if (v)
      e->locked_val = *v;
    else
      e->locked = false;
  } else if (on && id == BuiltinWatch::YSpeed) {
    e->locked_val = y_speed_;
  } else if (on && id == BuiltinWatch::Facing) {
    e->locked_val = facing_deg_;
  }
}

bool WatchesFeature::builtin_locked(BuiltinWatch id) const noexcept {
  if (id == BuiltinWatch::Drown || id == BuiltinWatch::DrownState || id == BuiltinWatch::FadeOut ||
      id == BuiltinWatch::Respawn)
    return drownview_feature().is_locked();
  const auto* e = builtin_entry(id);
  return e && e->locked;
}

namespace {

// Address of the player component's JS height slot, or nullopt if any link in the chain is bad.
std::optional<uptr> js_height_addr(uptr link_actor, platform::IMemory& mem) noexcept {
  const uptr player = game::actor_component(mem, link_actor, game::off::kCompPlayer);
  if (!player)
    return std::nullopt;
  return player + game::off::kPlayerJsHeight;
}

}  // namespace

std::optional<f32> WatchesFeature::read_js_height(uptr link_actor,
                                                  platform::IMemory& mem) noexcept {
  const auto addr = js_height_addr(link_actor, mem);
  if (!addr)
    return std::nullopt;
  auto v = mem.read<f32>(*addr);
  if (!v || !(*v == *v))
    return std::nullopt;
  return *v;
}

bool WatchesFeature::reset_js_height(uptr link_actor, platform::IMemory& mem) noexcept {
  const auto addr = js_height_addr(link_actor, mem);
  return addr && mem.write<f32>(*addr, std::numeric_limits<f32>::max()).has_value();
}

void WatchesFeature::format_js_height(std::optional<f32> height, StringSink& out) noexcept {
  if (!height)
    out.cat("N/A");
  else if (*height == std::numeric_limits<f32>::max())
    out.cat("Max");
  else
    out.cat(Fixed{*height, 2});
}

bool WatchesFeature::add_watch(uptr addr, WatchType type, std::string_view label) noexcept {
  if (store().custom.full())
    return false;
  MemoryWatch w{};
  w.addr = addr;
  w.type = type;
  w.label.assign(label);
  return store().custom.push_back(w);
}

void WatchesFeature::apply_locks(platform::IMemory& mem) noexcept {
  for (usize i = 0; i < store().custom.size(); ++i) {
    const auto& w = store().custom[i];
    if (!w.locked || w.addr == 0)
      continue;
    switch (w.type) {
      case WatchType::U8:
      case WatchType::I8:
        (void)mem.write<u8>(w.addr, static_cast<u8>(w.locked_raw));
        break;
      case WatchType::U16:
      case WatchType::I16:
        (void)mem.write<u16>(w.addr, static_cast<u16>(w.locked_raw));
        break;
      case WatchType::U32:
      case WatchType::I32:
      case WatchType::F32:
      case WatchType::Hex32:
        (void)mem.write<u32>(w.addr, static_cast<u32>(w.locked_raw));
        break;
      case WatchType::Hex64:
        (void)mem.write<u64>(w.addr, w.locked_raw);
        break;
    }
  }
}

FixedString<48> WatchesFeature::format_watch(const MemoryWatch& w,
                                             platform::IMemory& mem) noexcept {
  FixedString<48> out{};
  if (!w.label.empty()) {
    out.cat(w.label.view(), ": ");
  }
  auto sink = out.sink();
  const usize before = sink.size();
  switch (w.type) {
    case WatchType::U8:
      if (auto v = mem.read<u8>(w.addr))
        sink.cat(*v);
      break;
    case WatchType::I8:
      if (auto v = mem.read<i8>(w.addr))
        sink.cat(*v);
      break;
    case WatchType::U16:
      if (auto v = mem.read<u16>(w.addr))
        sink.cat(*v);
      break;
    case WatchType::I16:
      if (auto v = mem.read<i16>(w.addr))
        sink.cat(*v);
      break;
    case WatchType::U32:
      if (auto v = mem.read<u32>(w.addr))
        sink.cat(*v);
      break;
    case WatchType::I32:
      if (auto v = mem.read<i32>(w.addr))
        sink.cat(*v);
      break;
    case WatchType::F32:
      if (auto v = mem.read<f32>(w.addr))
        sink.cat(Fixed{static_cast<f64>(*v), 3});
      break;
    case WatchType::Hex32:
      if (auto v = mem.read<u32>(w.addr)) {
        sink.cat("0x", Hex{*v, 8});
      }
      break;
    case WatchType::Hex64:
      if (auto v = mem.read<u64>(w.addr)) {
        sink.cat("0x", Hex{*v, 16});
      }
      break;
  }
  if (sink.size() == before)
    sink.cat("?");
  return out;
}

void WatchesFeature::on_frame(bool menu_open) noexcept {
  ensure_builtins_init();

  if (!menu_open) {
    auto& b = app::binds();
    if (b.triggered(app::Command::Watches)) {
      show_hud = !show_hud;
      render::post_notice(show_hud ? "watches shown" : "watches hidden");
    }
    if (b.triggered(app::Command::Timer)) {
      toggle_timer();
      render::post_notice("timer started/stopped");
    }
    if (b.triggered(app::Command::ResetTimer)) {
      reset_timer();
      render::post_notice("timer reset");
    }
    if (b.triggered(app::Command::ResetLag)) {
      reset_lag();
      render::post_notice("lag counter reset");
    }
    if (b.triggered(app::Command::ResetJs)) {
      const auto env = game::active_env();
      const uptr link = game::link_actor();
      const bool ok = env.valid() && link && reset_js_height(link, *env.mem);
      render::post_notice(ok ? "jump height reset to maximum" : "jump height unavailable or read-only");
    }
  }

  // Wall-clock cntpct timer + 60 Hz lag counter.
  const u64 now = platform::monotonic_ticks();
  const u64 freq = platform::tick_frequency();
  if (last_cntpct_ != 0 && now > last_cntpct_ && freq > 0) {
    const u64 dt = now - last_cntpct_;
    if (timer_running) {
      timer_ticks_ += dt;
      ++timer_frames_;
    }
    const u64 frame_ticks = freq / 60u;
    if (frame_ticks > 0 && dt > frame_ticks + frame_ticks / 2u) {
      const u32 missed = static_cast<u32>((dt - frame_ticks / 2u) / frame_ticks);
      if (missed > 1u && missed < 60u)
        lag_frames_ += (missed - 1u);
    }
  }
  last_cntpct_ = now;
  ++game_frame_;

  const auto env = game::active_env();
  if (env.valid())
    apply_locks(*env.mem);

  if (auto gd = game::active_gamedata(); gd.has_value()) {
    if (auto m = gd->get_str(game::field::kCurrentMap); m.has_value())
      map_name_ = *m;
    rupees_ = gd->get_int(game::field::kRupees).value_or(0);
    magic_ = gd->get_int(game::field::kMagic.hash).value_or(0);
    is_child_ = gd->get_bool(game::field::kIsChildhood).value_or(true);
  }

  const auto drawn = game::link_drawn_pos();
  has_pos_ = drawn.has_value();
  if (has_pos_)
    pos_ = *drawn;

  const uptr link = game::link_actor();
  if (link) {
    if (auto v = game::cct_velocity(link); v.has_value()) {
      h_speed_ = fast_sqrtf(v->x * v->x + v->z * v->z);
      y_speed_ = v->y;
    }
    if (env.valid()) {
      auto jsh = read_js_height(link, *env.mem);
      has_js_height_ = jsh.has_value();
      js_height_ = jsh.value_or(0.0f);
    }
  }
  if (auto f = game::link_facing(); f.has_value()) {
    facing_deg_ =
        std::atan2(static_cast<f32>(f->fx), static_cast<f32>(f->fz)) * kRadToDeg;
  }
  const auto hp = game::link_health();
  has_hp_ = hp.has_value();
  if (has_hp_) {
    hp_cur_ = hp->cur.read().value_or(0);
    hp_max_ = hp->max.read().value_or(0);
  }

  const auto& tod = store().builtins[std::to_underlying(BuiltinWatch::TimeOfDay)];
  if (tod.locked)
    timeofday_feature().set_seconds(tod.locked_u32);
  const auto& door = store().builtins[std::to_underlying(BuiltinWatch::DoorClose)];
  if (door.locked)
    if (const auto addr = interactview_feature().door_close_address())
      (void)game::active_env().mem->write<f32>(*addr, static_cast<f32>(door.locked_val));
  const auto& ys = store().builtins[std::to_underlying(BuiltinWatch::YSpeed)];
  if (ys.locked && link)
    (void)game::cct_set_vertical_velocity(link, static_cast<f32>(ys.locked_val));
}

void WatchesFeature::format_builtin_value(BuiltinWatch id, StringSink& out) const noexcept {
  const usize before = out.size();
  auto& drown = drownview_feature();
  Vec3 respawn{};
  switch (id) {
    case BuiltinWatch::X:
      if (has_pos_)
        out.cat(Fixed{pos_.x, 2});
      break;
    case BuiltinWatch::Y:
      if (has_pos_)
        out.cat(Fixed{pos_.y, 2});
      break;
    case BuiltinWatch::Z:
      if (has_pos_)
        out.cat(Fixed{pos_.z, 2});
      break;
    case BuiltinWatch::Speed:
      out.cat(Fixed{h_speed_, 2});
      break;
    case BuiltinWatch::YSpeed:
      out.cat(Fixed{y_speed_, 2});
      break;
    case BuiltinWatch::Facing:
      out.cat(Fixed{facing_deg_, 1});
      break;
    case BuiltinWatch::Health:
      if (has_hp_) {
        out.cat(hp_cur_, '/', hp_max_);
      }
      break;
    case BuiltinWatch::Rupees:
      out.cat(rupees_);
      break;
    case BuiltinWatch::Magic:
      out.cat(magic_);
      break;
    case BuiltinWatch::Map:
      out.cat(map_name_.view());
      return;
    case BuiltinWatch::Age:
      out.cat(is_child_ ? "child" : "adult");
      return;
    case BuiltinWatch::Frame:
      out.cat(game_frame_);
      break;
    case BuiltinWatch::Timer: {
      const u32 total_cs = (timer_frames_ * 100u) / 60u;
      out.cat(total_cs / 6000u, ':', Pad{(total_cs / 100u) % 60u, 2, '0'}, '.');
      out.cat(Pad{total_cs % 100u, 2, '0'});
      break;
    }
    case BuiltinWatch::Lag:
      out.cat(lag_frames_);
      break;
    case BuiltinWatch::Airwall:
      if (auto q = airwall_feature().query_link()) {
        out.cat(Fixed{q->penetration, 2});
        if (q->inside)
          out.cat(" IN");
      }
      break;
    case BuiltinWatch::JsHeight:
      if (has_js_height_)
        format_js_height(js_height_, out);
      break;
    case BuiltinWatch::TimeOfDay:
      if (auto sec = timeofday_feature().get_seconds()) {
        const u32 s_int = static_cast<u32>(*sec);
        out.cat(Pad{(s_int / 3600u) % 24u, 2, '0'}, ':', Pad{(s_int / 60u) % 60u, 2, '0'});
      }
      break;
    case BuiltinWatch::DoorClose:
      interactview_feature().door_text(out);
      break;
    case BuiltinWatch::Drown:
      drown.text(kDwDrown, out);
      break;
    case BuiltinWatch::FadeOut:
      drown.text(kDwFade, out);
      break;
    case BuiltinWatch::Respawn:
      drown.text(kDwRespawn, out);
      break;
    case BuiltinWatch::DrownState:
      drown.text(kDwState, out);
      break;
    case BuiltinWatch::RespawnX:
      if (drown.respawn_point(respawn))
        out.cat(Fixed{respawn.x, 3});
      break;
    case BuiltinWatch::RespawnY:
      if (drown.respawn_point(respawn))
        out.cat(Fixed{respawn.y, 3});
      break;
    case BuiltinWatch::RespawnZ:
      if (drown.respawn_point(respawn))
        out.cat(Fixed{respawn.z, 3});
      break;
    default:
      break;
  }
  if (out.size() == before)
    out.cat("--");
}

void WatchesFeature::on_ui_frame(render::CpuUiFrame& ui) noexcept {
  ensure_builtins_init();

  if (show_hud) {
    auto& wf = ui.watches;
    wf.count = 0;
    wf.corner = watches_corner;
    wf.x = watches_x;
    wf.y = watches_y;
    for (usize i = 0; i < kBuiltinWatchCount && wf.count < wf.rows.size(); ++i) {
      if (!store().builtins[i].enabled)
        continue;
      const auto id = static_cast<BuiltinWatch>(i);
      auto& row = wf.rows[wf.count++];
      copy_to_array(row.label, builtin_label(id));
      std::array<char, 40> vbuf{};
      StringSink vs(vbuf);
      format_builtin_value(id, vs);
      copy_to_array(row.value, vs.view());
      row.locked = store().builtins[i].locked;
      row.rgb = row.locked ? 0xFFE090u : 0xECE8DEu;
    }
    const auto env = game::active_env();
    if (env.valid()) {
      for (usize i = 0; i < store().custom.size() && wf.count < wf.rows.size(); ++i) {
        if (store().custom[i].hidden)
          continue;
        auto& row = wf.rows[wf.count++];
        copy_to_array(row.label, store().custom[i].label.view());
        auto txt = format_watch(store().custom[i], *env.mem);
        copy_to_array(row.value, txt.view());
        row.locked = store().custom[i].locked;
        row.rgb = row.locked ? 0xFFE090u : 0xECE8DEu;
      }
    }
    wf.visible = wf.count > 0;
  }

  if (input_display_show) {
    auto& idf = ui.input_display;
    idf.visible = true;
    idf.show_background = input_display_bg;
    idf.show_lstick = input_display_lstick;
    idf.show_rstick = input_display_rstick;
    idf.show_buttons = input_display_buttons;
    idf.style = input_display_style;
    idf.size = input_display_size;
    switch (input_display_attach) {
      case WatchAttach::AboveWatches:
        idf.attach = render::InputDisplayAttach::AboveWatches;
        break;
      case WatchAttach::BelowWatches:
        idf.attach = render::InputDisplayAttach::BelowWatches;
        break;
      default:
        idf.attach = render::InputDisplayAttach::Free;
        break;
    }
    idf.corner = input_display_corner;
    idf.x = input_display_x;
    idf.y = input_display_y;
    const auto& inp = platform::npad_input();
    const auto st = inp.sticks();
    idf.buttons = inp.held();
    idf.lx = st.lx;
    idf.ly = st.ly;
    idf.rx = st.rx;
    idf.ry = st.ry;
    idf.controller = static_cast<u8>(inp.controller());
  }
}

namespace {

// Moves a panel's custom position with the d-pad (L: faster) until the edit is closed.
void start_move_edit(i32& x, i32& y) noexcept {
  app::menu_system().start_edit(
      [px = &x, py = &y](u32 held, u32 /*pressed*/, u32 /*fired*/) noexcept {
        const i32 step = (held & app::btn::L) ? 16 : 4;
        if (held & app::btn::DLeft)
          *px -= step;
        if (held & app::btn::DRight)
          *px += step;
        if (held & app::btn::DUp)
          *py -= step;
        if (held & app::btn::DDown)
          *py += step;
        *px = *px < 0 ? 0 : *px;
        *py = *py < 0 ? 0 : *py;
        app::core_settings().dirty = true;
        return true;
      },
      "d-pad: move   L: faster   {bind_return}: done", true);
}

}  // namespace

void WatchesFeature::on_menu(app::MenuBuilder& root) noexcept {
  ensure_builtins_init();
  root.submenu("watches", [this](app::MenuBuilder& m) {
    m.setting_toggle("show on screen", show_hud)
        .hint("display the watches box on screen")
        .setting_toggle("show while exploring", app::core_settings().watches_while_exploring)
        .hint("keep watches visible in free camera / placer")
        .heading("watches box")
        .setting_choice("position", watches_corner, kCornerLabels)
        .action("move watches position",
                [this]() noexcept {
                  watches_corner = render::PanelCorner::Custom;
                  start_move_edit(watches_x, watches_y);
                })
        .hint("move the watches box with the d-pad")
        .heading("watches")
        .submenu("known watches",
                 [this](app::MenuBuilder& bm) {
                   for (usize i = 0; i < kBuiltinWatchCount; ++i)
                     bm.setting_toggle(kBuiltinNames[i], store().builtins[i].enabled);
                 })
        .gfx_icon(render::gfx_icon::kFolder)
        .hint("choose built-in watches to show")
        .heading("timer")
        .action("start/stop timer", [this]() noexcept { toggle_timer(); })
        .hint("{bind_timer}: start or stop the timer")
        .action("reset timer", [this]() noexcept { reset_timer(); })
        .hint("{bind_reset_timer}: reset the timer to zero")
        .action("reset lag counter", [this]() noexcept { reset_lag(); })
        .hint("{bind_reset_lag}: reset the lag counter")
        .end_group();
  });

  root.submenu("settings", [this](app::MenuBuilder& settings) {
    settings.submenu("input display", [this](app::MenuBuilder& sub) {
      sub.heading("display options")
          .setting_toggle("show", input_display_show)
          .hint("the sticks and the buttons held (hidden while the menu is open)")
          .setting_toggle("background", input_display_bg)
          .indent(2)
          .hint("behind the whole input display, as the watches have")
          .setting_toggle("left stick", input_display_lstick)
          .indent(2)
          .setting_toggle("right stick", input_display_rstick)
          .indent(2)
          .setting_toggle("buttons", input_display_buttons)
          .indent(2)
          .setting_choice("style", input_display_style, kInputStyles)
          .indent(2)
          .hint("row: gz's line   controller: a Pro Controller   minimal: its outlines in one short line")
          .setting_choice("size", input_display_size, kInputSizes)
          .indent(2)
          .hint("small, medium, large: half, three quarters or all of the menu's text size")
          .setting_choice("attach to watches", input_display_attach, kAttachLabels)
          .indent(2)
          .hint("join it to the watches box, just above or below it at the same width: the two go "
                "where the watches go (while the watches show)")
          .setting_choice("position", input_display_corner, kCornerLabels)
          .indent(2)
          .hint("where it goes on its own (not attached, or with the watches hidden)")
          .action("move input display position",
                  [this]() noexcept {
                    input_display_attach = WatchAttach::Off;
                    input_display_corner = render::PanelCorner::Custom;
                    start_move_edit(input_display_x, input_display_y);
                  })
          .indent(2)
          .hint("L: move the input display around the screen")
          .end_group();
    });
  });
}

namespace {

// settings.ini's watch ids (0.0.18's watch list, append only) and the built-in each one is, if any.
constexpr usize kFileWatches = 29;
constexpr u8 kFileJsHeight = 17;
constexpr u8 kFileFirstActorBound = 21;  // door closes, drown timer...: an actor's, never kept
constexpr i8 kNoBuiltin = -1;
constexpr std::array<i8, kFileWatches> kFileBuiltin = {{
    0, 1, 2, 5, kNoBuiltin /* move angle */, 3, 4, kNoBuiltin /* camera angle */,
    kNoBuiltin /* camera pitch */, kNoBuiltin /* camera dist */, kNoBuiltin /* input */,
    kNoBuiltin /* stick */, 13, 12, 11, 9, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28,
}};

// 0.0.18's places, by number: top-centre (4) and bottom-centre (5) have no PanelCorner.
constexpr i32 kFilePlaces = 7;
constexpr std::array<i8, kFilePlaces> kFilePlace = {{
    static_cast<i8>(render::PanelCorner::TopLeft), static_cast<i8>(render::PanelCorner::TopRight),
    static_cast<i8>(render::PanelCorner::BottomLeft),
    static_cast<i8>(render::PanelCorner::BottomRight), -1, -1,
    static_cast<i8>(render::PanelCorner::Custom),
}};

constexpr i32 kPermilleMax = 1000;  // custom places, thousandths of the picture

// watch_list=<id>:<display type>:<hidden>,... as last read or written, so watches the built-ins
// don't have keep their place, type and label.
struct FileWatchList {
  usize count = 0;
  std::array<u8, kFileWatches> ids{};
  std::array<bool, kFileWatches> hidden{};  // by id
  std::array<u8, kFileWatches> types{};     // by id
  std::array<FixedString<kWatchLabelMax + 1>, kFileWatches> labels{};  // by id
};
constinit FileWatchList g_file_watches{};

bool file_list_has(const FileWatchList& l, u8 id) noexcept {
  for (usize i = 0; i < l.count; ++i) {
    if (l.ids[i] == id)
      return true;
  }
  return false;
}

void file_list_add(FileWatchList& l, u8 id) noexcept {
  if (id < kFileWatches && id < kFileFirstActorBound && !file_list_has(l, id) && l.count < kFileWatches)
    l.ids[l.count++] = id;
}

void visit_place(app::SettingsVisitor& v, std::string_view key, render::PanelCorner& corner) noexcept {
  i32 file = 2;
  for (i32 i = 0; i < kFilePlaces; ++i) {
    if (kFilePlace[static_cast<usize>(i)] == static_cast<i8>(corner))
      file = i;
  }
  v.visit(key, file, 0, kFilePlaces - 1);
  if (v.is_loading() && kFilePlace[static_cast<usize>(file)] >= 0)
    corner = static_cast<render::PanelCorner>(kFilePlace[static_cast<usize>(file)]);
}

// x and y are taken together, both in 0..1000.
void visit_permille(app::SettingsVisitor& v, std::string_view key_x, std::string_view key_y, i32& x,
                    i32& y) noexcept {
  i32 fx = x, fy = y;
  v.visit(key_x, fx);
  v.visit(key_y, fy);
  if (fx >= 0 && fx <= kPermilleMax && fy >= 0 && fy <= kPermilleMax) {
    x = fx;
    y = fy;
  }
}

}  // namespace

void WatchesFeature::load_watch_list(app::SettingsVisitor& v) noexcept {
  FileWatchList& l = g_file_watches;
  const auto list = v.read("watch_list");
  const auto bits = v.read("watches");  // before watch_list: a bit per watch
  if (list) {
    l.count = 0;
    std::string_view p = *list;
    auto digits = [&p]() noexcept {
      const i64 n = app::settings_int(p);
      usize k = 0;
      while (k < p.size() && p[k] >= '0' && p[k] <= '9')
        ++k;
      p = sv_slice(p, k);
      return n;
    };
    while (!p.empty() && p[0] >= '0' && p[0] <= '9') {
      const i64 id = digits();
      i64 type = 0, hidden = 0;
      if (!p.empty() && p[0] == ':') {
        p = sv_slice(p, 1);
        type = digits();
      }
      if (!p.empty() && p[0] == ':') {
        p = sv_slice(p, 1);
        hidden = digits();
      }
      if (id < static_cast<i64>(kFileWatches)) {
        const auto w = static_cast<u8>(id);
        file_list_add(l, w);
        l.types[w] = static_cast<u8>(type < 0 || type > 15 ? 0 : type);
        l.hidden[w] = hidden != 0;
      }
      if (!p.empty() && p[0] == ',')
        p = sv_slice(p, 1);
    }
  } else if (bits) {
    l.count = 0;
    const auto mask = static_cast<u32>(app::settings_int(*bits));
    for (u8 w = 0; w < kFileWatches; ++w) {
      if ((mask >> w & 1u) != 0)
        file_list_add(l, w);
    }
  } else {
    return;
  }
  file_list_add(l, kFileJsHeight);  // always in the list (hide it to keep it off)
  for (u8 w = 0; w < kFileWatches; ++w) {
    FixedString<24> key("watch_label_");
    key.cat(static_cast<int>(w));
    const auto label = v.read(key.view());
    l.labels[w].assign(label ? *label : std::string_view{});
    if (kFileBuiltin[w] == kNoBuiltin || w >= kFileFirstActorBound)
      continue;
    BuiltinWatchEntry& b = store().builtins[static_cast<usize>(kFileBuiltin[w])];
    b.enabled = file_list_has(l, w) && !l.hidden[w];
    b.custom_label.assign(file_list_has(l, w) ? l.labels[w].view() : std::string_view{});
  }
}

void WatchesFeature::save_watch_list(app::SettingsVisitor& v) noexcept {
  FileWatchList& l = g_file_watches;
  for (u8 w = 0; w < kFileWatches; ++w) {  // shown ones the list lacks go at its end
    if (kFileBuiltin[w] != kNoBuiltin &&
        store().builtins[static_cast<usize>(kFileBuiltin[w])].enabled)
      file_list_add(l, w);
  }
  file_list_add(l, kFileJsHeight);
  FixedString<kFileWatches * 9 + 1> text;
  for (usize i = 0; i < l.count; ++i) {
    const u8 w = l.ids[i];
    if (kFileBuiltin[w] != kNoBuiltin) {
      const BuiltinWatchEntry& b = store().builtins[static_cast<usize>(kFileBuiltin[w])];
      l.hidden[w] = !b.enabled;
      l.labels[w].assign(b.custom_label.view());
    }
    text.cat(i ? "," : "", static_cast<int>(w), ':', static_cast<int>(l.types[w]), ':',
             static_cast<int>(l.hidden[w]));
  }
  v.write("watch_list", text.view());
  for (u8 w = 0; w < kFileWatches; ++w) {
    if (!file_list_has(l, w) || l.labels[w].empty())
      continue;
    FixedString<24> key("watch_label_");
    key.cat(static_cast<int>(w));
    v.write(key.view(), l.labels[w].view());
  }
}

void WatchesFeature::on_settings(app::SettingsVisitor& v) noexcept {
  ensure_builtins_init();
  if (v.is_loading())
    load_watch_list(v);
  else
    save_watch_list(v);
  v.visit("watches_shown", show_hud);
  visit_place(v, "watch_position", watches_corner);
  visit_permille(v, "watch_x", "watch_y", watches_x, watches_y);
  v.visit("input_display", input_display_show);
  v.visit("input_display_background", input_display_bg);
  i32 parts = static_cast<i32>(input_display_lstick) | static_cast<i32>(input_display_rstick) << 1 |
              static_cast<i32>(input_display_buttons) << 2;
  v.visit("input_display_parts", parts);
  input_display_lstick = (parts & 1) != 0;
  input_display_rstick = (parts >> 1 & 1) != 0;
  input_display_buttons = (parts >> 2 & 1) != 0;
  i32 style = static_cast<i32>(input_display_style);
  v.visit("input_display_style", style);
  // row, controller, minimal; another number: row
  input_display_style = static_cast<render::InputDisplayStyle>(style >= 0 && style <= 2 ? style : 0);
  v.visit("input_display_size", input_display_size, 0, 2);
  visit_place(v, "input_display_position", input_display_corner);
  v.visit("input_display_attach", input_display_attach, 0, 2);
  visit_permille(v, "input_display_x", "input_display_y", input_display_x, input_display_y);
}

bool WatchesFeature::remote_watch(std::string_view /*args*/, StringSink& out) noexcept {
  out.cat("map=", map_name_.view());
  if (has_pos_) {
    out.cat(" pos=(", Fixed{static_cast<f64>(pos_.x), 2}, ',');
    out.cat(Fixed{static_cast<f64>(pos_.y), 2}, ',', Fixed{static_cast<f64>(pos_.z), 2}, ')');
  }
  if (has_hp_) {
    out.cat(" hp=", hp_cur_, '/', hp_max_);
  }
  return true;
}

bool WatchesFeature::remote_watches(std::string_view args, StringSink& out) noexcept {
  (void)app::remote_toggle_flag("watches", args, show_hud, out);
  return true;
}

bool WatchesFeature::remote_timer(std::string_view args, StringSink& out) noexcept {
  if (args == "start")
    timer_running = true;
  else if (args == "stop")
    timer_running = false;
  else if (args == "reset")
    reset_timer();
  else
    toggle_timer();
  out.cat(timer_running ? "running" : "stopped");
  return true;
}

std::span<const app::FeatureVerb> WatchesFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb("watch", &WatchesFeature::remote_watch),
      app::feature_verb("watches", &WatchesFeature::remote_watches),
      app::feature_verb("timer", &WatchesFeature::remote_timer)};
  return kVerbs;
}

}  // namespace gz::features
