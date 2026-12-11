#include "features/views/savepos.hpp"

#include <array>
#include <cmath>
#include <optional>

#include "app/lang.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "platform/log.hpp"
#include "render/overlay3d.hpp"
#include "render/overlay_palette.hpp"

// AutoSaveMgr is entry 12 of the current scene's components. It holds two slots: B (+0x178), which
// Link's restart point is handed on to, and A (+0x198), which wins when it is valid. Each frame the
// game copies the winner to PlayerStatus.SavePos, and a save stores that. Each is drawn as a ring
// on the ground, an arrow the way Link will face and a pole; the one a save keeps has a cross on
// its pole.
//
// A load runs a search round SavePos for a safe place (safety_search). It is run here with Link's
// actor and the kept slot and its answer drawn in yellow. Link's own body is part of the scene the
// search tests, so the answer is exact only when run while he stands on the point (as on a load);
// that answer is kept when he walks off, and a point he isn't on is searched as it is and marked
// approximate until he stands there.

namespace gz::features {

namespace {

enum Slot : usize { kSlotA, kSlotB, kSlots };

constexpr u32 kSceneAutoSave = 12;
constexpr std::array<u32, kSlots> kSlotOffset = {0x198u, 0x178u};
constexpr u32 kSlotSize = 0x14u;  // f32 yaw, f32 x, y, z, u8 valid
constexpr u32 kSlotValid = 0x10u;

constexpr f32 kLineW = 2.4f;
constexpr f32 kRingR = 0.4f;
constexpr int kRingSegments = 12;
constexpr f32 kRingLift = 0.02f;
constexpr f32 kArrowLen = 0.75f;
constexpr f32 kArrowHead = 0.22f;
constexpr f32 kCrossR = 0.15f;
constexpr std::array<f32, kSlots> kPoleHeight = {1.8f, 1.4f};
constexpr f32 kLoadPole = 2.2f;
constexpr f32 kMovedMin = 0.01f;   // closer than this the load puts him where he saved
constexpr u32 kSearchGap = 4;      // frames between searches while SavePos moves
constexpr u32 kSearchRefresh = 60; // and while it doesn't and he's on it
constexpr f32 kOnPoint = 0.15f;    // Link this close to the point stands on it, as on a load
constexpr f32 kOcarinaPole = 1.0f;
constexpr u32 kActorPos = 0x31Cu;

// What the restart point update reads: Link's player component is [[actor+0x270]+0x358].
constexpr u32 kComponentsPlayer = 0x358u;
constexpr u32 kComponentsBody = 0x3A8u;  // +0x38 == 1: standing on a body
constexpr u32 kActorFacingX = 0x330u;
constexpr u32 kActorFacingZ = 0x348u;
constexpr u32 kPlayerGround = 0x13D0u;
constexpr u32 kPlayerForced = 0x1948u;   // f32, NaN unless an area sensor forces the point
constexpr u32 kNanBits = 0x7FC00000u;
constexpr u32 kEventRunning = 0x68u;     // [main+event_state_ptr] +this

constexpr u32 kGroundStanding = 1u << 2;
constexpr u32 kGroundNoValidNear = 1u << 24;
constexpr u32 kGroundMarkedNotKept = 1u << 20;
constexpr u32 kGroundHoldsOtherwise = 0x0082A02u;

struct SlotPos {
  f32 yaw = 0.0f;  // radians, 0 = +z (atan2(x, z))
  Vec3 pos{};
  bool valid = false;
};

struct Search {
  const char* name;
  bool done = false;
  bool found = false;
  bool exact = false;  // Link stood on `from` when it ran
  Vec3 from{}, to{};
  u32 frame = 0;
};

struct State {
  Search load{"load"};
  Search ocarina_load{"load after the ocarina"};
  u32 frames = 0;
  bool search_logged = false;
  uptr cached_scene = 0;
  uptr cached_mgr = 0;
  bool ocarina_shown = false;
  bool ocarina_no_valid_ground = false;
  SlotPos ocarina{};
};

constinit State g{};

// The current scene's AutoSaveMgr, or 0; kept while the scene stays the same.
uptr autosave_mgr(const game::GameEnv& env) noexcept {
  const auto comps = game::scene_components(env);
  if (!comps)
    return 0;
  if (comps->scene == g.cached_scene && g.cached_mgr &&
      env.has_vtable(g.cached_mgr, env.build->vt_autosave))
    return g.cached_mgr;
  g.cached_scene = comps->scene;
  g.cached_mgr = 0;
  const uptr m = comps->at(env, kSceneAutoSave);
  if (env.has_vtable(m, env.build->vt_autosave)) {
    g.cached_mgr = m;
    platform::log_printf("save position: AutoSaveMgr %#lx (scene entry %u)",
                         static_cast<unsigned long>(m), static_cast<unsigned>(kSceneAutoSave));
  }
  return g.cached_mgr;
}

bool read_slots(const game::GameEnv& env, std::array<SlotPos, kSlots>& slots) noexcept {
  const uptr mgr = autosave_mgr(env);
  if (!mgr || !env.mem->is_mapped(mgr + kSlotOffset[kSlotB],
                                  kSlotOffset[kSlotA] + kSlotSize - kSlotOffset[kSlotB],
                                  platform::MemPerm::Read))
    return false;
  for (usize s = 0; s < kSlots; ++s) {
    const uptr at = mgr + kSlotOffset[s];
    slots[s].yaw = env.read_or<f32>(at);
    slots[s].pos = env.read_or<Vec3>(at + 4u);
    slots[s].valid = env.read_or<u8>(at + kSlotValid) != 0;
  }
  return true;
}

// --- markers ----------------------------------------------------------------------------------

void ring(render::Overlay3D& ov, Vec3 c, u32 rgb) noexcept {
  const f32 y = c.y + kRingLift;
  for (int j = 0; j < kRingSegments; ++j) {
    const f32 a0 = kTwoPi * static_cast<f32>(j) / kRingSegments;
    const f32 a1 = kTwoPi * static_cast<f32>(j + 1) / kRingSegments;
    ov.line({c.x + kRingR * std::sin(a0), y, c.z + kRingR * std::cos(a0)},
            {c.x + kRingR * std::sin(a1), y, c.z + kRingR * std::cos(a1)}, rgb, false, kLineW);
  }
}

void marker(render::Overlay3D& ov, const SlotPos& s, f32 pole, bool taken, u32 rgb) noexcept {
  const Vec3 p = s.pos;
  const f32 y = p.y + kRingLift;
  ring(ov, p, rgb);
  const f32 dx = std::sin(s.yaw);
  const f32 dz = std::cos(s.yaw);
  const Vec3 tip{p.x + kArrowLen * dx, y, p.z + kArrowLen * dz};
  ov.line({p.x, y, p.z}, tip, rgb, false, kLineW);
  for (int side = -1; side <= 1; side += 2) {
    const f32 sd = static_cast<f32>(side);
    ov.line(tip, {tip.x - kArrowHead * (dx + sd * dz), y, tip.z - kArrowHead * (dz - sd * dx)}, rgb,
            false, kLineW);
  }
  const Vec3 top{p.x, p.y + pole, p.z};
  ov.line(p, top, rgb, false, kLineW);
  if (taken) {
    ov.line({top.x - kCrossR, top.y, top.z}, {top.x + kCrossR, top.y, top.z}, rgb, false, kLineW);
    ov.line({top.x, top.y, top.z - kCrossR}, {top.x, top.y, top.z + kCrossR}, rgb, false, kLineW);
  }
}

// --- the load's search ------------------------------------------------------------------------

bool search_moves_link(const Search& s) noexcept {
  return s.done && s.found && dist(s.from, s.to) > kMovedMin;
}

void run_search(const game::GameEnv& env, Search& s, uptr actor, Vec3 from, bool on_point,
                Vec3 link) noexcept {
  if (!g.search_logged)
    platform::log_printf("save position: first search from (%.2f, %.2f, %.2f)",
                         static_cast<double>(from.x), static_cast<double>(from.y),
                         static_cast<double>(from.z));
  Vec3 out = from;
  const bool found =
      env.call<bool(uptr, const Vec3*, Vec3*, const void*, bool, int)>(
             env.build->safety_search, actor, &from, &out, nullptr, false, 0)
          .value_or(false);
  const bool moved = found && dist(from, out) > kMovedMin;
  if (!g.search_logged || moved != search_moves_link(s) || on_point != s.exact)
    platform::log_printf(
        "save position: %s %s (%.2f, %.2f, %.2f)%s; from (%.2f, %.2f, %.2f), link %s (%.2f, %.2f, "
        "%.2f)",
        s.name, moved ? "moves link to" : "keeps link at", static_cast<double>(out.x),
        static_cast<double>(out.y), static_cast<double>(out.z), found ? "" : ", nothing found",
        static_cast<double>(from.x), static_cast<double>(from.y), static_cast<double>(from.z),
        on_point ? "on it" : "away", static_cast<double>(link.x), static_cast<double>(link.y),
        static_cast<double>(link.z));
  g.search_logged = true;
  s.done = true;
  s.found = found;
  s.exact = on_point;
  s.from = from;
  s.to = out;
  s.frame = g.frames;
}

// The search for `from`: a new point at once (then at most every kSearchGap frames while it
// moves); the same point again only with Link on it (at once if the answer was approximate, then
// every kSearchRefresh frames).
void update_search(const game::GameEnv& env, Search& s, Vec3 from) noexcept {
  const uptr actor = game::link_actor();
  const auto link = actor ? env.read_opt<Vec3>(actor + kActorPos) : std::nullopt;
  if (!link) {
    s.done = false;
    return;
  }
  const bool on_point = dist(*link, from) < kOnPoint;
  const u32 since = g.frames - s.frame;
  const bool same = s.done && s.from.x == from.x && s.from.y == from.y && s.from.z == from.z;
  if (!s.done || (!same && since >= kSearchGap) ||
      (same && on_point && (!s.exact || since >= kSearchRefresh)))
    run_search(env, s, actor, from, on_point, *link);
}

void load_marker(render::Overlay3D& ov, const Search& s, u32 rgb) noexcept {
  ring(ov, s.to, rgb);
  ov.line(s.to, {s.to.x, s.to.y + kLoadPole, s.to.z}, rgb, false, kLineW);
  if (search_moves_link(s))
    ov.line({s.from.x, s.from.y + kRingLift, s.from.z}, {s.to.x, s.to.y + kRingLift, s.to.z}, rgb,
            false, kLineW);
}

// --- where the ocarina would put slot B ------------------------------------------------------

// Link's state id ([[components+0x188]+0x1C0] +0x28, or +0x4C when that is 0x11A), or -1.
int link_state(const game::GameEnv& env, uptr components) noexcept {
  const uptr holder = env.read_ptr(components + 0x188u);
  const uptr state = holder ? env.read_ptr(holder + 0x1C0u) : 0;
  auto id = state ? env.read_opt<u32>(state + 0x28u) : std::nullopt;
  if (id && *id == 0x11Au)
    id = env.read_opt<u32>(state + 0x4Cu);
  return id ? static_cast<int>(*id) : -1;
}

bool standing_on_body(const game::GameEnv& env, uptr components) noexcept {
  const uptr body = env.read_ptr(components + kComponentsBody);
  return body && env.read_or<u32>(body + 0x38u) == 1u;
}

bool event_running(const game::GameEnv& env) noexcept {
  const uptr events = env.read_ptr(env.main_base + env.build->event_state_ptr);
  return !events || env.read_ptr(events + kEventRunning) != 0;
}

bool state_holds_point(int state) noexcept {
  return state < 0 || state == 0x22 || state == 0x23 || state == 0x24 || state == 0x56 ||
         state == 0x9C || state == 0xFF;
}

// The game would move the restart point to Link now but for the ground not being valid.
bool only_ground_holds_point(const game::GameEnv& env, uptr components, u32 ground,
                             u32 forced) noexcept {
  if (!(ground & (kGroundNoValidNear | kGroundMarkedNotKept)))
    return false;
  if (!(ground & kGroundStanding) || (ground & kGroundHoldsOtherwise))
    return false;
  if (forced != kNanBits)
    return false;
  return !event_running(env) && !standing_on_body(env, components) &&
         !state_holds_point(link_state(env, components));
}

void note_ocarina(const game::GameEnv& env) noexcept {
  g.ocarina_shown = false;
  const uptr actor = game::link_actor();
  const uptr components = actor ? env.read_ptr(actor + game::off::kActorComponents) : 0;
  const uptr player = components ? env.read_ptr(components + kComponentsPlayer) : 0;
  if (!player)
    return;
  const auto ground = env.read_opt<u32>(player + kPlayerGround);
  const auto forced = env.read_opt<u32>(player + kPlayerForced);
  const auto pos = env.read_opt<Vec3>(actor + kActorPos);
  const auto fx = env.read_opt<f32>(actor + kActorFacingX);
  const auto fz = env.read_opt<f32>(actor + kActorFacingZ);
  if (!ground || !forced || !pos || !fx || !fz ||
      !only_ground_holds_point(env, components, *ground, *forced))
    return;
  g.ocarina_shown = true;
  g.ocarina_no_valid_ground = (*ground & kGroundNoValidNear) != 0;
  g.ocarina = SlotPos{std::atan2(*fx, *fz), *pos, true};
}

// --- menu text -------------------------------------------------------------------------------

void slot_text(usize slot, StringSink& out) noexcept {
  static constexpr std::array<const char*, kSlots> kNames = {"a", "b"};
  const auto& env = game::active_env();
  std::array<SlotPos, kSlots> slots{};
  if (!env || !read_slots(env, slots)) {
    app::trf(out, "%s  not found", kNames[slot]);
    return;
  }
  const SlotPos& s = slots[slot];
  if (!s.valid) {
    app::trf(out, "%s  not set", kNames[slot]);
    return;
  }
  const bool taken = slot == kSlotA || !slots[kSlotA].valid;
  app::trf(out, "%s  %.2f  %.2f  %.2f  yaw %.0f%s", kNames[slot], static_cast<double>(s.pos.x),
           static_cast<double>(s.pos.y), static_cast<double>(s.pos.z),
           static_cast<double>(s.yaw * kRadToDeg), taken ? "  *" : "");
}

void load_text(StringSink& out) noexcept {
  const Search& s = g.load;
  if (!g_savepos.shown || !g_savepos.load || !s.done) {
    out.cat(app::tr("load  not searched"));
    return;
  }
  const FixedString<24> approx(s.exact ? std::string_view{} : app::tr("  (approx.)"));
  if (!search_moves_link(s)) {
    app::trf(out, "load  stays%s", approx.c_str());
  } else {
    app::trf(out, "load  %.2f  %.2f  %.2f  moved %.2f%s", static_cast<double>(s.to.x),
             static_cast<double>(s.to.y), static_cast<double>(s.to.z),
             static_cast<double>(dist(s.from, s.to)), approx.c_str());
  }
}

void here_text(StringSink& out) noexcept {
  if (!g.ocarina_shown)
    out.cat(app::tr("here  kept by the game"));
  else if (g.ocarina_no_valid_ground)
    out.cat(app::tr("here  not kept: no valid ground near (ocarina keeps it)"));
  else
    out.cat(app::tr("here  not kept: ground marked not to keep (ocarina keeps it)"));
}

}  // namespace

constinit SavePosFeature g_savepos{};

bool savepos_link_state(FixedString<48>& out) noexcept {
  constexpr u32 kLinkState = 0x1DC;
  out.clear();
  const auto& env = game::active_env();
  const uptr mgr = env ? autosave_mgr(env) : 0;
  if (!mgr)
    return false;
  FixedString<48> text{};
  for (usize i = 0; i < 32; ++i) {
    const auto c = env.mem->read<char>(mgr + kLinkState + i);
    if (!c || *c < 0x21 || *c > 0x7E) {
      if (c && *c == 0 && i > 0) {
        out = text;
        return true;
      }
      return false;
    }
    text.push_back(*c);
  }
  return false;
}

void SavePosFeature::on_frame(bool /*menu_open*/) noexcept {
  const auto& env = game::active_env();
  if (!env) {
    g.ocarina_shown = false;
    return;
  }
  note_ocarina(env);
}

void SavePosFeature::on_overlay(render::Overlay3D& ov) noexcept {
  ov.set_source(render::OverlaySource::SavePos);
  ++g.frames;
  const auto& env = game::active_env();
  std::array<SlotPos, kSlots> slots{};
  if (!shown || !env || !read_slots(env, slots))
    return;
  static constexpr std::array<u32, kSlots> kColour = {render::palette::kSlotA,
                                                      render::palette::kSlotB};
  const usize taken = slots[kSlotA].valid ? kSlotA : kSlotB;
  for (usize s = 0; s < kSlots; ++s)
    if (slots[s].valid)
      marker(ov, slots[s], kPoleHeight[s], s == taken, kColour[s]);

  if (load && slots[taken].valid) {
    update_search(env, g.load, slots[taken].pos);
    if (g.load.done)
      load_marker(ov, g.load, render::palette::kLoad);
  } else {
    g.load.done = false;
  }

  if (g.ocarina_shown)
    marker(ov, g.ocarina, kOcarinaPole, taken == kSlotB, render::palette::kOcarina);
  if (g.ocarina_shown && load && taken == kSlotB) {
    update_search(env, g.ocarina_load, g.ocarina.pos);
    if (g.ocarina_load.done)
      load_marker(ov, g.ocarina_load, render::palette::kOcarinaLoad);
  } else {
    g.ocarina_load.done = false;
  }
}

void SavePosFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("scene", [this](app::MenuBuilder& v) {
    v.heading("save and load").submenu("save position", [this](app::MenuBuilder& m) {
      m.setting_toggle("show slots", shown)
          .hint("pink: slot a  green: slot b  cross: the one a save keeps  dark green: where the "
                "ocarina would move b")
          .log_label("save slots:")
          .setting_toggle("where a load puts link", load)
          .hint("yellow: the game's search round the kept slot, run now")
          .log_label("load position:")
          .indent(2)
          .back("return")
          .dynamic_value("", [](StringSink& out) noexcept { slot_text(kSlotA, out); }, false)
          .dynamic_value("", [](StringSink& out) noexcept { slot_text(kSlotB, out); }, false)
          .dynamic_value("", [](StringSink& out) noexcept { load_text(out); }, false)
          .dynamic_value("", [](StringSink& out) noexcept { here_text(out); }, false)
          .footer_rows(4);
    }).end_group();
  });
}

void SavePosFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("savepos_shown", shown);
  s.visit("savepos_load", load);
}

}  // namespace gz::features
