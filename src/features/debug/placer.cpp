#include "features/debug/placer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/remote_args.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "features/debug/actors_menu.hpp"
#include "features/debug/freecam.hpp"
#include "features/link/position.hpp"
#include "features/views/drownview.hpp"
#include "features/views/guardview.hpp"
#include "features/views/hitview.hpp"
#include "features/views/interactview.hpp"
#include "features/views/trail.hpp"
#include "features/views/watches.hpp"
#include "game/actors.hpp"
#include "game/camera.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/phive.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"
#include "render/overlay3d.hpp"
#include "render/overlay_palette.hpp"

#include "game/generated/actornames.h"
#include "game/generated/data.h"

// The spot is kept on the ground with the game's raycast: from a little above it down, so it
// climbs steps and drops off ledges, and failing that from high above, for a cliff it's been pushed
// into. Where there's no ground it keeps its height and turns orange.
//
// The camera looks at the spot from `dist` away, `tilt` above level, along `yaw`. With the menu
// closed (the game sees none of the controls):
//   left stick   the spot, across the screen as the camera faces       X held   faster
//   d-up/down    the spot up and down: it keeps that height across     L3  back to Link
//   right stick  the camera round the spot, and up and down            ZL / ZR  further, nearer
//   d-left/right the next actor (or place) near the spot; the camera glides to it and follows it
//   R3           hide the guide, the beam and the panel
//   B            done: the camera as it was (exploring: Link back where he was)
//   placing:     L / R the actor's facing, A make it here, Y kill the actor under the beam
//   looking:     L / R the kind shown, A take Link to the actor or the spot, Y kill it,
//                minus its options
//   exploring:   L / R the kind of place, A go to, Y take Link into rooms on / off

namespace gz::features {

namespace {

constexpr i32 kDeadzone = 4000;
constexpr f32 kMoveRate = 0.012f;
constexpr f32 kFast = 4.0f;
constexpr f32 kSwingSpeed = 0.045f;
constexpr f32 kTiltMin = 0.17f;
constexpr f32 kTiltMax = 1.45f;
constexpr f32 kTiltStart = 0.75f;
constexpr f32 kDistMin = 2.0f;
constexpr f32 kDistMax = 60.0f;
constexpr f32 kDistStart = 10.0f;
constexpr f32 kZoomRate = 1.03f;
constexpr f32 kTurnStep = 15.0f;
constexpr f32 kRaiseSpeed = 0.05f;
constexpr f32 kLookAbove = 0.8f;
constexpr f32 kStartAhead = 3.0f;
constexpr f32 kStartLook = 120.0f;
constexpr f32 kStepUp = 2.5f;
constexpr f32 kDrop = 80.0f;
constexpr f32 kClimb = 80.0f;
constexpr f32 kLinkNear = 0.65f;
constexpr f32 kFlatNy = 0.35f;
constexpr f32 kFollow = 0.2f;
constexpr f32 kGlide = 0.45f;
constexpr f32 kCycleRadius = 40.0f;
constexpr usize kCycleMax = 48;
constexpr usize kCycleRead = 160;
constexpr f32 kHoverAcross = 1.0f;
constexpr f32 kHoverUp = 2.5f;
constexpr usize kHoverRead = 24;
constexpr f32 kRingOut = 0.55f;
constexpr f32 kRingIn = 0.36f;
constexpr int kRingSegments = 24;
constexpr f32 kRingLift = 0.03f;
constexpr f32 kBeamHeight = 5.0f;
constexpr f32 kBeamWidth = 0.035f;
constexpr f32 kArrowBase = 0.66f;
constexpr f32 kArrowTip = 0.98f;
constexpr f32 kArrowHalf = 0.20f;
constexpr f32 kLineW = 2.0f;

constexpr u32 kColour = 0xFFFFF01Au;        // yellow: on the ground
constexpr u32 kColourAir = 0xFFFF8C1Au;     // orange: no ground under it
constexpr u32 kColourTarget = 0xFFFF3838u;  // red: on an actor

enum ExploreKind : int { kExploreAll = 0, kExploreRooms, kExploreGrottos, kExploreInteriors, kExplores };
constexpr std::array<std::string_view, kExplores> kExploreNames = {"places", "rooms", "grottos",
                                                                   "interiors"};
constexpr usize kPlacesMax = 256;
constexpr f32 kInsideDist = 2.5f;
constexpr f32 kInsideTilt = 0.6f;
constexpr f32 kRoomDist = 6.0f;

constexpr int kWakeTries = 3;
constexpr f32 kWakeNear = 1.5f;

struct State {
  Vec3 spot{};
  Vec3 normal{};
  bool grounded = false;
  bool raised = false;
  f32 below_y = 0.0f;
  bool below_known = false;
  f32 facing = 0.0f;
  f32 yaw = 0.0f, tilt = 0.0f, dist = 0.0f;
  u32 held_before = 0;
  int made = 0;
  Vec3 focus{};
  int show = kPlacerAll;  // the kind browsed: the menu's choice at the start, then L / R

  uptr target = 0;
  FixedString<64> target_name{};
  uptr hover = 0;
  FixedString<64> hover_name{};
  std::array<game::ActorNear, kHoverRead> hover_read{};
  std::array<game::ActorNear, kCycleMax> cycle{};
  std::array<game::ActorNear, kCycleRead> cycle_read{};
  usize n_cycle = 0;
  int cycle_at = 0;
  bool cycle_made = false;

  int explore_kind = kExploreAll;
  int place_at = 0;
  std::array<u16, kPlacesMax> places{};
  usize n_places = 0;
  int places_at = 0;
  bool places_made = false;
  const airmap_t* places_map = nullptr;

  Vec3 home{};
  bool home_known = false;
  bool away = false;
  Vec3 wake_at{};
  bool wake_wanted = false;
  int wake_tries = 0;
};

constinit State g{};

f32 axis(i32 v) noexcept {
  return v > kDeadzone || v < -kDeadzone ? static_cast<f32>(v) / 32767.0f : 0.0f;
}

bool near_xyz(Vec3 a, Vec3 b, f32 d) noexcept {
  return std::abs(a.x - b.x) < d && std::abs(a.y - b.y) < d && std::abs(a.z - b.z) < d;
}


std::optional<game::RaycastHit> cast(Vec3 from, Vec3 to) noexcept {
  return game::phive_ground_cast(from, to);
}

// The ground under (x, z) near height y: the spot moves there, grounded; or keeps y, not grounded.
void settle(f32 x, f32 y, f32 z) noexcept {
  auto hit = cast({x, y + kStepUp, z}, {x, y - kDrop, z});
  if (!hit)
    hit = cast({x, y + kClimb, z}, {x, y + kStepUp, z});
  if (hit) {
    if (const auto link = game::link_drawn_pos();
        link && (x - link->x) * (x - link->x) + (z - link->z) * (z - link->z) < kLinkNear * kLinkNear &&
        hit->pos.y > link->y + 0.25f) {
      // On Link's head: the ground under him, or his feet.
      const auto under = cast({x, link->y + 0.15f, z}, {x, link->y - kDrop, z});
      hit = under ? *under : game::RaycastHit{{x, link->y, z}, {0.0f, 1.0f, 0.0f}};
    }
  }
  g.spot.x = x;
  g.spot.z = z;
  g.grounded = hit.has_value();
  g.spot.y = hit ? hit->pos.y : y;
  g.normal = hit ? hit->normal : Vec3{0.0f, 1.0f, 0.0f};
}

void view() noexcept {
  const f32 k = g.target || g.place_at >= 0 ? kFollow : kGlide;
  g.focus += (g.spot - g.focus) * k;
  const std::array<f64, 3> at{g.focus.x, g.focus.y + kLookAbove, g.focus.z};
  const f32 level = std::cos(g.tilt) * g.dist;
  const std::array<f64, 3> eye{at[0] - std::sin(g.yaw) * level, at[1] + std::sin(g.tilt) * g.dist,
                               at[2] - std::cos(g.yaw) * level};
  freecam_feature().steer(eye, at);
}

// --- the actors near the spot ---

bool kind_of(std::string_view n, int kind) noexcept {
  if (n.starts_with("Npc_Navi") || n.starts_with("Item_Ocarina") || n.starts_with("Npc_Equipment"))
    return false;
  const bool enemy = n.starts_with("Enemy_");
  const bool npc = n.starts_with("Npc_") || n.starts_with("Animal_");
  const bool object = n.starts_with("Obj_") || n.starts_with("Item_") || n.starts_with("TBox_");
  return kind == kPlacerEnemies ? enemy
         : kind == kPlacerNpcs  ? npc
         : kind == kPlacerObjects ? object
                                  : enemy || npc || object;
}

int listed() noexcept {
  return g_placer.mode == PlacerMode::Look ? g.show : kPlacerAll;
}

void find_hover() noexcept {
  g.hover = 0;
  const usize n = game::actors_near_point(g.spot, kHoverUp, g.hover_read);
  f32 best = kHoverAcross * kHoverAcross;
  for (usize i = 0; i < n; ++i) {
    const auto& a = g.hover_read[i];
    if (!kind_of(a.name.view(), kPlacerAll))
      continue;
    const f32 d2 = dist_sq_xz(a.pos, g.spot);
    if (d2 < best) {
      best = d2;
      g.hover = a.ptr;
      g.hover_name.assign(a.name.view());
    }
  }
}

void make_cycle() noexcept {
  const usize n = game::actors_near_point(g.spot, kCycleRadius, g.cycle_read);
  g.n_cycle = 0;
  for (usize i = 0; i < n && g.n_cycle < kCycleMax; ++i)
    if (kind_of(g.cycle_read[i].name.view(), listed()))
      g.cycle[g.n_cycle++] = g.cycle_read[i];
  g.cycle_at = -1;
  g.cycle_made = true;
  platform::log_printf("placer: %u actors (%.*s) to step through within %.0f m (of %u running)",
                       static_cast<unsigned>(g.n_cycle),
                       static_cast<int>(kPlacerKindNames[static_cast<usize>(listed())].size()),
                       kPlacerKindNames[static_cast<usize>(listed())].data(),
                       static_cast<double>(kCycleRadius), static_cast<unsigned>(n));
  for (usize i = 0; i < g.n_cycle; ++i)
    platform::log_printf("placer:   %u %s %.1f m", static_cast<unsigned>(i + 1), g.cycle[i].name.c_str(),
                         static_cast<double>(g.cycle[i].distance));
}

void let_go() noexcept {
  if (g.target)
    platform::log_printf("placer: let go of %s", g.target_name.c_str());
  g.target = 0;
}

// The next (dir 1) or previous (-1) actor of the list that's still running, locked on to.
void step(int dir) noexcept {
  if (!g.cycle_made)
    make_cycle();
  const int n = static_cast<int>(g.n_cycle);
  if (!n) {
    let_go();
    return;
  }
  for (int tries = 0; tries < n; ++tries) {
    g.cycle_at = g.cycle_at < 0 ? (dir > 0 ? 0 : n - 1) : (g.cycle_at + dir + n) % n;
    game::ActorInfo a{};
    if (!game::actor_read(g.cycle[static_cast<usize>(g.cycle_at)].ptr, a) || !game::actor_alive(a))
      continue;
    g.target = a.ptr;
    g.raised = false;
    g.target_name.assign(a.name.view());
    g.spot = a.pos;
    g.normal = {0.0f, 1.0f, 0.0f};
    g.grounded = true;
    g.hover = 0;
    platform::log_printf("placer: locked on to %s %#lx at %.2f %.2f %.2f", g.target_name.c_str(),
                         static_cast<unsigned long>(g.target), static_cast<double>(a.pos.x),
                         static_cast<double>(a.pos.y), static_cast<double>(a.pos.z));
    return;
  }
  let_go();
  g.n_cycle = 0;
}

// --- the explorer's places ---

const airmap_t* map_places() noexcept {
  const auto map = game::current_map();
  if (map.empty())
    return nullptr;
  for (const airmap_t& m : game::data::placemaps())
    if (std::string_view(m.map) == map.view())
      return &m;
  return nullptr;
}

f32 place_distance_sq(u16 index) noexcept {
  const f32* p = data_places[index].pos;
  const f32 dx = p[0] - g.spot.x, dy = p[1] - g.spot.y, dz = p[2] - g.spot.z;
  return dx * dx + dy * dy + dz * dz;
}

bool of_kind(u16 index, int kind) noexcept {
  return kind == kExploreAll || data_places[index].kind == kind - 1;
}

int kind_count(const airmap_t* map, int kind) noexcept {
  int n = 0;
  for (u16 i = 0; map && i < map->n; ++i)
    n += of_kind(static_cast<u16>(map->first + i), kind);
  return n;
}

// The map's places of the kind chosen: its rooms in their numbers' order, then the rest nearest
// the spot first.
void make_places() noexcept {
  g.places_map = map_places();
  g.n_places = 0;
  g.places_at = -1;
  g.places_made = true;
  if (!g.places_map)
    return;
  usize n_rooms = 0;
  for (u16 i = 0; i < g.places_map->n && g.n_places < kPlacesMax; ++i) {
    const u16 index = static_cast<u16>(g.places_map->first + i);
    if (!of_kind(index, g.explore_kind))
      continue;
    if (data_places[index].kind == PLACE_ROOM) {
      for (usize k = g.n_places; k > n_rooms; --k)
        g.places[k] = g.places[k - 1];
      g.places[n_rooms++] = index;
      ++g.n_places;
      continue;
    }
    usize at = g.n_places++;
    const f32 d = place_distance_sq(index);
    for (; at > n_rooms && place_distance_sq(g.places[at - 1]) > d; --at)
      g.places[at] = g.places[at - 1];
    g.places[at] = index;
  }
  platform::log_printf("placer: %d %s in %s", static_cast<int>(g.n_places),
                       kExploreNames[static_cast<usize>(g.explore_kind)].data(),
                       static_cast<const char*>(g.places_map->map));
}

void wake_room() noexcept {
  g.wake_at = g.spot;
  g.wake_wanted = true;
  g.wake_tries = 0;
}

// The next (dir 1) or previous (-1) place: the spot on its floor, the camera gliding there.
void place_step(int dir) noexcept {
  if (!g.places_made || g.places_map != map_places())
    make_places();
  const int n = static_cast<int>(g.n_places);
  if (!n) {
    g.place_at = -1;
    return;
  }
  g.places_at = g.places_at < 0 ? (dir > 0 ? 0 : n - 1) : (g.places_at + dir + n) % n;
  g.place_at = g.places[static_cast<usize>(g.places_at)];
  g.raised = false;
  const place_t& p = data_places[g.place_at];
  settle(p.pos[0], p.pos[1], p.pos[2]);
  if (p.kind == PLACE_ROOM && g_placer.take_link) {
    wake_room();
    platform::log_printf("placer: Link into %s, to wake it", static_cast<const char*>(p.label));
  }
  if (p.kind == PLACE_INTERIOR || p.kind == PLACE_GROTTO) {
    g.dist = kInsideDist;
    g.tilt = kInsideTilt;
  } else if (p.kind == PLACE_ROOM) {
    g.dist = kRoomDist;
    g.tilt = kInsideTilt;
  }
  platform::log_printf("placer: on %s at %.2f %.2f %.2f", static_cast<const char*>(p.label),
                       static_cast<double>(p.pos[0]),
                       static_cast<double>(p.pos[1]), static_cast<double>(p.pos[2]));
}

// A dungeon wakes its rooms only for where Link is: he's moved into the room once no load is under
// way, by way of home when a straight move didn't take.
void wake_frame() noexcept {
  auto& pos = position_feature();
  if (!g.wake_wanted || pos.busy())
    return;
  const auto link = game::link_drawn_pos();
  if (link && near_xyz(*link, g.wake_at, kWakeNear)) {
    g.wake_wanted = false;
    return;
  }
  if (g.wake_tries >= kWakeTries) {
    g.wake_wanted = false;
    platform::log_printf("placer: Link couldn't be moved into the room after %d tries", g.wake_tries);
    render::post_notice("couldn't take Link into the room to wake it");
    return;
  }
  ++g.wake_tries;
  if (g.wake_tries % 2 == 0 && g.home_known && link &&
      !(std::abs(link->x - g.home.x) < kWakeNear && std::abs(link->z - g.home.z) < kWakeNear)) {
    platform::log_printf("placer: by way of home into the room");
    (void)pos.goto_pos_quiet(g.home.x, g.home.y, g.home.z);
    return;
  }
  if (pos.goto_pos_quiet(g.wake_at.x, g.wake_at.y, g.wake_at.z))
    g.away = true;
}

// --- drawing ---

Vec3 on_ground(f32 dx, f32 dz) noexcept {
  const bool flat = g.normal.y > kFlatNy;
  const f32 ny = flat ? g.normal.y : 1.0f, nx = flat ? g.normal.x : 0.0f, nz = flat ? g.normal.z : 0.0f;
  return {g.spot.x + dx, g.spot.y + kRingLift - (nx * dx + nz * dz) / ny, g.spot.z + dz};
}

void panel_row(render::TextPanel& p, usize row, render::RowKind kind, std::string_view text,
               bool plain) noexcept {
  p.set_row_meta(row, kind, 0, false, text);
  p.row_meta[row].plain = plain;
}

// --- an actor's options (minus while browsing) ---------------------------------------------------
// Its own switches, each for it alone whatever scene > environment says: a guard's vision and
// path, its interaction ranges' parts, a door's close timer watch, a drowning animal's watches
// and respawn point, a cucco's teleport trail, and the kinds of hitboxes it has. A door also gets
// "open door" / "close door" in the menu.

enum OptKind : u8 {
  kOptVision,
  kOptPath,
  kOptInteract,
  kOptDoorWatch,
  kOptDrownWatch,
  kOptRespawn,
  kOptTrail,
  kOptHit,
};

struct Opt {
  OptKind kind = kOptVision;
  u8 part = 0;
};

constexpr usize kMaxOpts = 2 + InteractViewFeature::kParts + 1 + 3 + kHitParts;

constexpr std::array<std::string_view, kHitParts> kHitLabels = {"attack hitboxes", "bump boxes", "invincibility",
                                                                "hurtboxes", "collectables"};
constexpr std::array<std::string_view, kHitParts> kHitHints = {
    "its attacks while they can hit (red), as scene > environment > hitboxes draws them",
    "the bodies it bumps into link with (white)",
    "where it's hit while it's invincible (purple)",
    "where it can be hit (blue)",
    "where link picks it up or catches it (gold)",
};
constexpr std::array<std::string_view, InteractViewFeature::kParts> kInteractHints = {
    "where link can talk to it (facing it)",
    "how far it reaches while z-targeting",
    "dashed: where each breaks as link walks away",
    "where it's held open: leave it and it closes 135 frames later",
};
constexpr std::array<BuiltinWatch, 7> kDrownWatches = {
    BuiltinWatch::DrownState, BuiltinWatch::Drown,    BuiltinWatch::FadeOut,  BuiltinWatch::Respawn,
    BuiltinWatch::RespawnX,   BuiltinWatch::RespawnY, BuiltinWatch::RespawnZ,
};

bool door_watched(uptr actor) noexcept {
  return actor && interactview_feature().door_watched() == actor &&
         watches_feature().builtin_enabled(BuiltinWatch::DoorClose);
}

void set_door_watch(uptr actor, bool on) noexcept {
  auto& w = watches_feature();
  w.set_builtin_enabled(BuiltinWatch::DoorClose, on);
  interactview_feature().door_watch(on ? actor : 0);
  if (on)
    w.show_hud = true;
  platform::log_printf("placer: door close watch %s", on ? "on" : "off");
}

bool drown_watched(uptr actor) noexcept {
  if (!actor || drownview_feature().watched() != actor)
    return false;
  for (const BuiltinWatch w : kDrownWatches)
    if (watches_feature().builtin_enabled(w))
      return true;
  return false;
}

void set_drown_watch(uptr actor, bool on) noexcept {
  auto& w = watches_feature();
  for (const BuiltinWatch id : kDrownWatches)
    w.set_builtin_enabled(id, on);
  drownview_feature().watch(on ? actor : 0);
  if (on)
    w.show_hud = true;
  platform::log_printf("placer: drown timer watches %s", on ? "on" : "off");
}

// Its options, in the order the menu lists them.
usize options_of(uptr actor, std::span<Opt> out) noexcept {
  usize n = 0;
  if (!actor)
    return 0;
  const auto& gv = guardview_feature();
  if (gv.is_guard(actor)) {
    out[n++] = {kOptVision, 0};
    out[n++] = {kOptPath, 0};
  } else if (gv.has_path(actor)) {
    out[n++] = {kOptPath, 0};
  }
  const auto& iv = interactview_feature();
  if (iv.has(actor))
    for (u8 p = 0; p < InteractViewFeature::kParts; ++p) {
      const auto part = static_cast<InteractViewFeature::Part>(p);
      if (iv.has_part(actor, part) || iv.own(actor, part))
        out[n++] = {kOptInteract, p};
    }
  if (iv.is_door(actor))
    out[n++] = {kOptDoorWatch, 0};
  auto& dv = drownview_feature();
  const DrownKind dk = dv.kind(actor);
  if (dk != kDrownNone || dv.own(actor)) {
    out[n++] = {kOptDrownWatch, 0};
    out[n++] = {kOptRespawn, 0};
  }
  if (dk == kDrownCucco || trail_feature().own(actor))
    out[n++] = {kOptTrail, 0};
  auto& hv = hitview_feature();
  const u8 has = hv.parts_of(actor);
  for (u8 p = 0; p < kHitParts; ++p)
    if (((has >> p) & 1u) || hv.own(actor, p))
      out[n++] = {kOptHit, p};
  return n;
}

bool option_on(uptr actor, Opt o) noexcept {
  switch (o.kind) {
    case kOptVision:
      return guardview_feature().own(actor, GuardViewFeature::kVision);
    case kOptPath:
      return guardview_feature().own(actor, GuardViewFeature::kPath);
    case kOptInteract:
      return interactview_feature().own(actor, static_cast<InteractViewFeature::Part>(o.part));
    case kOptDoorWatch:
      return door_watched(actor);
    case kOptDrownWatch:
      return drown_watched(actor);
    case kOptRespawn:
      return drownview_feature().own(actor);
    case kOptTrail:
      return trail_feature().own(actor);
    case kOptHit:
      return hitview_feature().own(actor, o.part);
  }
  return false;
}

void option_set(uptr actor, Opt o, bool on) noexcept {
  if (option_on(actor, o) == on)
    return;
  switch (o.kind) {
    case kOptVision:
      guardview_feature().toggle(actor, GuardViewFeature::kVision);
      break;
    case kOptPath:
      guardview_feature().toggle(actor, GuardViewFeature::kPath);
      break;
    case kOptInteract:
      interactview_feature().toggle(actor, static_cast<InteractViewFeature::Part>(o.part));
      break;
    case kOptDoorWatch:
      set_door_watch(actor, on);
      break;
    case kOptDrownWatch:
      set_drown_watch(actor, on);
      break;
    case kOptRespawn:
      drownview_feature().toggle(actor);
      break;
    case kOptTrail:
      trail_feature().toggle(actor);
      break;
    case kOptHit:
      hitview_feature().toggle(actor, o.part);
      break;
  }
}

void option_label(uptr actor, Opt o, StringSink& out) noexcept {
  switch (o.kind) {
    case kOptVision:
      out.cat(app::tr("vision"));
      break;
    case kOptPath:
      out.cat(app::tr(guardview_feature().is_guard(actor) ? "patrol path" : "path"));
      break;
    case kOptInteract:
      interactview_feature().part_label(actor, static_cast<InteractViewFeature::Part>(o.part), out);
      break;
    case kOptDoorWatch:
      out.cat(app::tr("close timer watch"));
      break;
    case kOptDrownWatch:
      out.cat(app::tr("drown timer watches"));
      break;
    case kOptRespawn:
      out.cat(app::tr("respawn point"));
      break;
    case kOptTrail:
      out.cat(app::tr("teleport trail"));
      break;
    case kOptHit:
      out.cat(app::tr(kHitLabels[o.part]));
      break;
  }
}

std::string_view option_hint(uptr actor, Opt o) noexcept {
  switch (o.kind) {
    case kOptVision:
      return "this guard's sight: where it catches link";
    case kOptPath:
      return guardview_feature().is_guard(actor) ? "the path this guard walks"
                                                 : "the path it walks (the rail the map gives it)";
    case kOptInteract:
      return kInteractHints[o.part];
    case kOptDoorWatch:
      return "door closes in the watches: frames until it shuts (135 while held open)";
    case kOptDrownWatch:
      return "in the watches: what it's doing in deep water, and in frames until it fades out, its fade, "
             "until it's back";
    case kOptRespawn:
      return drownview_feature().kind(actor) == kDrownHorse
                 ? "where it comes back after drowning (pink): where it last landed"
                 : "where it comes back after drowning (pink)";
    case kOptTrail:
      return trail_feature().available()
                 ? "link's path through each physics substep when it teleports him, 8 frames"
                 : "link's path when it teleports him: not on this game version or patch";
    case kOptHit:
      return kHitHints[o.part];
  }
  return {};
}

// The name in the change notice ("": the feature posts its own).
std::string_view option_log_label(uptr actor, Opt o) noexcept {
  switch (o.kind) {
    case kOptVision:
      return "its vision:";
    case kOptPath:
      return guardview_feature().is_guard(actor) ? "its patrol path:" : "its path:";
    case kOptHit:
      return "its hitboxes:";
    default:
      return "";
  }
}

// "open door" while it's shut, "close door" while it's open.
void act_door(uptr door) noexcept {
  auto& iv = interactview_feature();
  const bool open = iv.door_is_open(door) == 1;
  platform::log_printf("placer: %s (turned %.1f deg)", open ? "close door" : "open door",
                       static_cast<double>(iv.door_angle(door)));
  if (open)
    iv.door_close_now(door);
  else if (iv.door_open(door))
    render::post_notice("opening the door");
}

struct Options {
  u16 page = app::MenuBuilder::kNoPage;
  uptr actor = 0;
  FixedString<64> title{};
  std::array<Opt, kMaxOpts> opts{};
  std::array<FixedString<40>, kMaxOpts> labels{};
  usize n = 0;
};

constinit Options g_opts{};

// The actor's own switches as a menu page of their own: return or B closes the menu, back to the
// browser.
void open_options(uptr actor) noexcept {
  game::ActorInfo a{};
  auto& menu = app::menu_system();
  if (g_opts.page == app::MenuBuilder::kNoPage || !game::actor_read(actor, a))
    return;
  g_opts.actor = actor;
  g_opts.title.assign(a.name.view());
  g_opts.n = options_of(actor, g_opts.opts);
  for (usize i = 0; i < g_opts.n; ++i) {
    g_opts.labels[i].clear();
    auto sink = g_opts.labels[i].sink();
    option_label(actor, g_opts.opts[i], sink);
  }
  menu.rebuild_page(g_opts.page, [](app::MenuBuilder& b) noexcept {
    for (usize i = 0; i < g_opts.n; ++i) {
      b.check(
           g_opts.labels[i].view(),
           [i]() noexcept { return option_on(g_opts.actor, g_opts.opts[i]); },
           [i](bool on) noexcept { option_set(g_opts.actor, g_opts.opts[i], on); })
          .hint(option_hint(g_opts.actor, g_opts.opts[i]))
          .log_label(option_log_label(g_opts.actor, g_opts.opts[i]));
      if (g_opts.opts[i].kind == kOptDoorWatch)
        b.dynamic_value(
             "",
             [](StringSink& out) noexcept {
               out.cat(app::tr(interactview_feature().door_is_open(g_opts.actor) == 1 ? "close door"
                                                                                       : "open door"));
             },
             true, []() noexcept { act_door(g_opts.actor); })
            .hint("L: it opens by itself, or it shuts at once, even with link holding it open");
    }
    b.back("return");
  });
  if (auto* p = menu.page(g_opts.page))
    p->title = g_opts.title.view();
  menu.open_alone(g_opts.page);
  platform::log_printf("placer: %s's options", a.name.c_str());
}

}  // namespace

constinit PlacerFeature g_placer{};

const char* PlacerFeature::mode_text() const noexcept {
  return mode == PlacerMode::Explore ? "exploring"
         : mode == PlacerMode::Look  ? "looking"
                                     : spawn_actor.c_str();
}

uptr PlacerFeature::selected() const noexcept {
  return mode == PlacerMode::Look ? (g.target ? g.target : g.hover) : 0;
}

std::optional<Vec3> PlacerFeature::spot() const noexcept {
  return mode != PlacerMode::Off ? std::optional<Vec3>(g.spot) : std::nullopt;
}

bool PlacerFeature::start(PlacerMode m, std::string_view actor_name) noexcept {
  // From one mode straight to the other: the first is stopped (the view back on Link, unless the free
  // camera was flying before it), and the second starts from there.
  if (mode != PlacerMode::Off)
    stop();
  const bool flying = freecam_feature().enabled;
  std::array<f64, 3> eye_now{}, at_now{};
  if (!freecam_feature().steer_begin(eye_now, at_now))  // says why
    return false;
  mode = m;
  spawn_actor.assign(actor_name);

  const Vec3 eye{static_cast<f32>(eye_now[0]), static_cast<f32>(eye_now[1]),
                 static_cast<f32>(eye_now[2])};
  Vec3 d{static_cast<f32>(at_now[0] - eye_now[0]), static_cast<f32>(at_now[1] - eye_now[1]),
         static_cast<f32>(at_now[2] - eye_now[2])};
  f32 len = d.length();
  if (len < 1e-4f) {
    d = {0.0f, -1.0f, 0.0f};
    len = 1.0f;
  }
  d *= 1.0f / len;

  bool start_set = false;
  if (flying)
    if (const auto hit = cast(eye, eye + d * kStartLook)) {
      settle(hit->pos.x, hit->pos.y, hit->pos.z);
      start_set = true;
    }
  if (!start_set)
    if (const auto link = game::link_drawn_pos()) {
      const auto f = game::link_facing().value_or(game::LinkFacing{0.0, 1.0});
      settle(link->x + static_cast<f32>(f.fx) * kStartAhead, link->y,
             link->z + static_cast<f32>(f.fz) * kStartAhead);
      start_set = true;
    }
  if (!start_set)
    settle(eye.x, eye.y, eye.z);

  // The camera as it was, swung round the spot; from the game's camera, higher, looking down.
  const Vec3 e = eye - g.spot - Vec3{0.0f, kLookAbove, 0.0f};
  const f32 across = e.length_xz();
  g.yaw = across > 0.01f ? std::atan2(-e.x, -e.z) : std::atan2(d.x, d.z);
  g.tilt = std::clamp(std::atan2(e.y, across), kTiltMin, kTiltMax);
  g.dist = std::clamp(e.length(), kDistMin, kDistMax);
  if (!flying) {
    g.tilt = g.tilt < kTiltStart ? kTiltStart : g.tilt;
    g.dist = kDistStart;
  }
  g.facing = g.yaw * (180.0f / kPi) + 180.0f;
  g.held_before = ~0u;
  g.made = 0;
  g.target = g.hover = 0;
  g.raised = false;
  g.cycle_made = false;
  g.place_at = -1;
  g.places_made = false;
  g.n_cycle = 0;
  g.focus = g.spot;
  freecam_feature().ui_hidden = false;  // everything shown at first
  view();
  platform::log_printf("placer: %s at %.2f %.2f %.2f (%s), camera %.1f m away", mode_text(),
                       static_cast<double>(g.spot.x), static_cast<double>(g.spot.y),
                       static_cast<double>(g.spot.z), g.grounded ? "on the ground" : "no ground",
                       static_cast<double>(g.dist));
  return true;
}

bool PlacerFeature::explore() noexcept {
  g.explore_kind = kExploreAll;
  const auto link = game::link_drawn_pos();
  g.home_known = link.has_value();
  g.home = link.value_or(Vec3{});
  g.away = false;
  g.wake_wanted = false;
  return start(PlacerMode::Explore);
}

bool PlacerFeature::look(int kind) noexcept {
  // The menu's choice each time, not the last one's.
  g.show = kind >= 0 && kind < kPlacerKinds ? kind : kPlacerAll;
  return start(PlacerMode::Look);
}

void PlacerFeature::stop() noexcept {
  if (mode == PlacerMode::Off)
    return;
  const char* what = mode_text();
  mode = PlacerMode::Off;
  freecam_feature().steer_end();
  platform::log_printf("placer: done %s (%d made)", what, g.made);
}

// The buttons pressed this frame; false when B ended the placer.
bool PlacerFeature::press_frame(u32 pressed) noexcept {
  namespace btn = app::btn;
  if (pressed & btn::B) {
    const bool give_back = mode == PlacerMode::Explore && g.away && g.home_known;
    g.wake_wanted = false;
    stop();
    auto& pos = position_feature();
    if (give_back && !pos.busy() && pos.goto_pos(g.home.x, g.home.y, g.home.z))
      platform::log_printf("placer: Link back to %.3f %.3f %.3f", static_cast<double>(g.home.x),
                           static_cast<double>(g.home.y), static_cast<double>(g.home.z));
    return false;
  }

  if (mode == PlacerMode::Explore && (pressed & btn::Y)) {
    take_link = !take_link;
    platform::log_printf("placer: take Link into rooms %s", take_link ? "on" : "off");
    if (take_link && g.place_at >= 0 && data_places[g.place_at].kind == PLACE_ROOM) {
      wake_room();
    } else if (!take_link) {
      g.wake_wanted = false;
      auto& pos = position_feature();
      if (g.away && g.home_known && !pos.busy() && pos.goto_pos_quiet(g.home.x, g.home.y, g.home.z))
        g.away = false;
    }
  }
  if (mode == PlacerMode::Look && (pressed & btn::Minus)) {
    const uptr actor = g.target ? g.target : g.hover;
    std::array<Opt, kMaxOpts> opts{};
    if (options_of(actor, opts) > 0)
      open_options(actor);
  }
  if (mode != PlacerMode::Explore && (pressed & btn::Y)) {
    const uptr victim = g.target ? g.target : g.hover;
    if (!victim) {
      render::post_notice("nothing under the beam");
    } else if (actors_menu_feature().kill(victim)) {
      let_go();
      g.hover = 0;
    }
  }

  if (pressed & btn::DRight) {
    if (mode == PlacerMode::Explore)
      place_step(1);
    else
      step(1);
  } else if (pressed & btn::DLeft) {
    if (mode == PlacerMode::Explore)
      place_step(-1);
    else
      step(-1);
  }

  if (mode == PlacerMode::Explore && (pressed & (btn::L | btn::R))) {
    const airmap_t* map = map_places();
    for (int tries = 0; tries < kExplores; ++tries) {
      g.explore_kind = (g.explore_kind + ((pressed & btn::R) ? 1 : kExplores - 1)) % kExplores;
      if (kind_count(map, g.explore_kind))
        break;
    }
    g.place_at = -1;
    g.places_made = false;
    place_step(1);
  }
  if (mode == PlacerMode::Look && (pressed & (btn::L | btn::R))) {
    g.show = (g.show + ((pressed & btn::R) ? 1 : kPlacerKinds - 1)) % kPlacerKinds;
    let_go();
    g.cycle_made = false;
    step(1);
  }
  return true;
}

// The sticks and held buttons: camera swing and zoom, the spot's height and position, and the
// facing. True when the spot was moved.
bool PlacerFeature::move_frame(const platform::StickState& st, u32 held, u32 pressed) noexcept {
  namespace btn = app::btn;
  g.yaw -= axis(st.rx) * kSwingSpeed;
  g.tilt = std::clamp(g.tilt - axis(st.ry) * kSwingSpeed, kTiltMin, kTiltMax);
  if (held & btn::ZR)
    g.dist = std::clamp(g.dist / kZoomRate, kDistMin, kDistMax);
  if (held & btn::ZL)
    g.dist = std::clamp(g.dist * kZoomRate, kDistMin, kDistMax);

  const f32 boost = (held & btn::X) ? kFast : 1.0f;
  const f32 rise = ((held & btn::DUp) ? 1.0f : 0.0f) - ((held & btn::DDown) ? 1.0f : 0.0f);
  if (rise != 0.0f) {
    let_go();
    g.place_at = -1;
    g.raised = true;
    g.grounded = false;
    g.spot.y += rise * kRaiseSpeed * boost;
    g.normal = {0.0f, 1.0f, 0.0f};
  }
  if (pressed & btn::R3)
    freecam_feature().ui_hidden = !freecam_feature().ui_hidden;
  if (pressed & btn::L3)
    if (const auto link = game::link_drawn_pos()) {
      let_go();
      g.place_at = -1;
      g.raised = false;
      g.cycle_made = g.places_made = false;
      settle(link->x, link->y, link->z);
    }

  const f32 speed = g.dist * kMoveRate * boost;
  const f32 fwd = axis(st.ly) * speed, side = axis(st.lx) * speed;
  if (fwd != 0.0f || side != 0.0f) {
    let_go();
    g.cycle_made = false;
    g.place_at = -1;
    g.places_made = false;
    const f32 sy = std::sin(g.yaw), cy = std::cos(g.yaw);
    const f32 nx = g.spot.x + sy * fwd - cy * side, nz = g.spot.z + cy * fwd + sy * side;
    if (g.raised) {
      g.spot.x = nx;
      g.spot.z = nz;
    } else {
      settle(nx, g.spot.y, nz);
    }
  } else if (!g.grounded && !g.target && !g.raised) {
    settle(g.spot.x, g.spot.y, g.spot.z);
  }

  if (mode == PlacerMode::Place && (pressed & btn::L))
    g.facing += kTurnStep;
  if (mode == PlacerMode::Place && (pressed & btn::R))
    g.facing -= kTurnStep;
  g.facing = g.facing >= 360.0f ? g.facing - 360.0f : g.facing < 0.0f ? g.facing + 360.0f : g.facing;
  return fwd != 0.0f || side != 0.0f || rise != 0.0f;
}

// What lies under the beam, locking on to a resting actor, and A.
void PlacerFeature::aim_frame(u32 pressed, bool moved) noexcept {
  namespace btn = app::btn;
  g.below_known = false;
  if (g.raised)
    if (const auto hit = cast(g.spot, {g.spot.x, g.spot.y - kDrop, g.spot.z})) {
      g.below_known = true;
      g.below_y = hit->pos.y;
    }

  if (mode == PlacerMode::Explore)
    g.hover = 0;
  else if (!g.target)
    find_hover();

  // Browsing: the beam left resting on an actor locks on to it, so the camera follows it.
  if (mode == PlacerMode::Look && !g.target && g.hover && !moved) {
    game::ActorInfo a{};
    if (game::actor_read(g.hover, a) && game::actor_alive(a)) {
      g.target = g.hover;
      g.raised = false;
      g.target_name = g.hover_name;
      g.hover = 0;
      platform::log_printf("placer: locked on to %s %#lx under the beam", g.target_name.c_str(),
                           static_cast<unsigned long>(g.target));
    }
  }

  if (mode != PlacerMode::Place && (pressed & btn::A)) {
    const uptr there = g.target ? g.target : g.hover;
    game::ActorInfo a{};
    const bool on_actor = there && game::actor_read(there, a);
    const Vec3 to = on_actor ? a.pos : g.spot;
    if (position_feature().goto_pos(to.x, to.y, to.z)) {
      platform::log_printf("placer: go to %s at %.3f %.3f %.3f", on_actor ? a.name.c_str() : "the beam",
                           static_cast<double>(to.x), static_cast<double>(to.y), static_cast<double>(to.z));
      g.home = to;
      g.home_known = true;
      g.away = false;
      g.wake_wanted = false;
    }
  }
  if (mode == PlacerMode::Place && (pressed & btn::A) && !spawn_actor.empty())
    if (actors_menu_feature().spawn_at(spawn_actor.view(), g.spot, g.facing))
      ++g.made;
}

void PlacerFeature::on_frame(bool menu_open) noexcept {
  if (mode == PlacerMode::Off)
    return;
  if (!freecam_feature().steering()) {  // the free camera was turned off (its bind or the menu)
    mode = PlacerMode::Off;
    platform::log_printf("placer: the free camera was turned off (%d made)", g.made);
    return;
  }
  if (!game::link_drawn_pos()) {
    stop();
    return;
  }
  if (menu_open) {
    g.held_before = ~0u;
    view();
    return;
  }

  const auto& inp = platform::npad_input();
  const auto st = platform::sticks_with_remote(inp);
  const u32 held = platform::held_with_remote(inp);
  const u32 pressed = held & ~g.held_before;
  g.held_before = held;

  if (g.target) {
    game::ActorInfo a{};
    if (game::actor_read(g.target, a) && game::actor_alive(a)) {
      g.spot = a.pos;
    } else {
      platform::log_printf("placer: %s has gone", g.target_name.c_str());
      g.target = 0;
    }
  }
  if (mode == PlacerMode::Explore)
    wake_frame();

  if (!press_frame(pressed))
    return;
  const bool moved = move_frame(st, held, pressed);
  aim_frame(pressed, moved);
  view();
}

void PlacerFeature::on_overlay(render::Overlay3D& ov) noexcept {
  ov.set_source(render::OverlaySource::Placer);
  if (mode == PlacerMode::Off || freecam_feature().ui_hidden)
    return;
  const u32 colour = g.target || g.hover ? kColourTarget : g.grounded ? kColour : kColourAir;
  for (int i = 0; i < 3; ++i) {
    const f32 a = static_cast<f32>(i) * (2 * kPi / 3);
    const Vec3 bottom{g.spot.x + std::sin(a) * kBeamWidth, g.spot.y, g.spot.z + std::cos(a) * kBeamWidth};
    ov.line(bottom, {bottom.x, g.spot.y + kBeamHeight, bottom.z}, colour, false, kLineW);
  }
  if (g.raised && g.below_known) {
    ov.line(g.spot, {g.spot.x, g.below_y, g.spot.z}, kColourAir, false, kLineW);
    ov.line({g.spot.x - kRingIn, g.below_y, g.spot.z}, {g.spot.x + kRingIn, g.below_y, g.spot.z},
            kColourAir, false, kLineW);
    ov.line({g.spot.x, g.below_y, g.spot.z - kRingIn}, {g.spot.x, g.below_y, g.spot.z + kRingIn},
            kColourAir, false, kLineW);
  }
  for (int r = 0; r < 2; ++r) {
    const f32 radius = r ? kRingIn : kRingOut;
    Vec3 prev = on_ground(0.0f, radius);
    for (int i = 1; i <= kRingSegments; ++i) {
      const f32 a = static_cast<f32>(i % kRingSegments) * (2 * kPi / kRingSegments);
      const Vec3 p = on_ground(std::sin(a) * radius, std::cos(a) * radius);
      ov.line(prev, p, colour, false, kLineW);
      prev = p;
    }
  }
  if (mode != PlacerMode::Place)
    return;
  const f32 f = g.facing * (kPi / 180.0f), fx = std::sin(f), fz = std::cos(f);
  const Vec3 tip = on_ground(fx * kArrowTip, fz * kArrowTip);
  const Vec3 left = on_ground(fx * kArrowBase - fz * kArrowHalf, fz * kArrowBase + fx * kArrowHalf);
  const Vec3 right = on_ground(fx * kArrowBase + fz * kArrowHalf, fz * kArrowBase - fx * kArrowHalf);
  ov.line(left, tip, colour, false, kLineW);
  ov.line(right, tip, colour, false, kLineW);
  ov.line(left, right, colour, false, kLineW);
}

// The panel's text lines.
struct PlacerFeature::PanelText {
  FixedString<96> title, under, stats, list, holds, instead, count;
};

// What is under the beam into t.under, t.stats, t.holds and t.instead; the actor locked on to or
// under the beam (0 exploring).
uptr PlacerFeature::describe_under(PanelText& t) noexcept {
  uptr at = g.target ? g.target : g.hover;
  game::ActorInfo a{};
  if (mode == PlacerMode::Explore) {
    // "room 3: deku baba x2, chest x2": its name, and what's in it under it.
    const std::string_view label = app::tr(
        g.place_at >= 0 ? std::string_view(data_places[g.place_at].label) : "no place chosen");
    const usize cut = label.find(": ");
    t.under.assign(cut == std::string_view::npos ? label : std::string_view(label.data(), cut));
    if (cut != std::string_view::npos)
      t.stats.assign(std::string_view(label.data() + cut + 2, label.size() - cut - 2));
    at = 0;
  } else if (at && game::actor_read(at, a)) {
    t.under.assign(a.name.view());
    if (a.killable) {  // none for one that can't be killed: its life is the default 100
      auto ss = t.stats.sink();
      if (a.invincible)
        app::trf(ss, "life %d/%d, invincible", static_cast<int>(a.hp), static_cast<int>(a.max_hp));
      else
        app::trf(ss, "life %d/%d", static_cast<int>(a.hp), static_cast<int>(a.max_hp));
    }
    const bool chest = a.name.view().contains("TBox");
    FixedString<64> drop, check;
    if (game::actor_layout_string(at, "Drop__DropActor", drop)) {
      auto hs = t.holds.sink();
      if (chest)
        app::trf(hs, "contains %s", drop.c_str());
      else
        app::trf(hs, "drops %s", drop.c_str());
    } else if (chest) {
      t.holds.assign(app::tr("contents not in its layout"));
    }
    if (game::actor_layout_string(at, "Drop__DropActor_Substitute", drop)) {  // Link has it already
      auto is = t.instead.sink();
      if (game::actor_layout_string(at, "Drop__CheckActor", check))
        app::trf(is, "%s if Link has %s", drop.c_str(), check.c_str());
      else
        app::trf(is, "or %s", drop.c_str());
    }
  } else {  // (an actor that can't be read this frame stays the one shown)
    t.under.assign(app::tr(g.grounded ? "nothing under the beam" : "no ground under the beam"));
  }
  return at;
}

// Which kind is being stepped through, and where in it, into t.list and t.count.
void PlacerFeature::describe_list(PanelText& t) noexcept {
  const FixedString<32> kind_name(app::tr(kPlacerKindNames[static_cast<usize>(listed())]));
  auto ls = t.list.sink();
  if (mode == PlacerMode::Explore) {
    const FixedString<32> type(app::tr(g.explore_kind == kExploreAll
                                           ? std::string_view("all")
                                           : kExploreNames[static_cast<usize>(g.explore_kind)]));
    app::trf(ls, "type: %s", type.c_str());
    auto cs = t.count.sink();
    if (g.places_made && !g.n_places)
      cs.cat(app::tr("none in this map"));
    else if (g.place_at >= 0 && g.places_at >= 0)
      app::trf(cs, "%d of %d", static_cast<int>(g.places_at + 1), static_cast<int>(g.n_places));
  } else if (g.cycle_made && !g.n_cycle) {
    app::trf(ls, "no %s within %d m", kind_name.c_str(), static_cast<int>(kCycleRadius));
  } else if (g.target && g.cycle_at >= 0 && listed() == kPlacerAll) {
    app::trf(ls, "%d of %d near", static_cast<int>(g.cycle_at + 1), static_cast<int>(g.n_cycle));
  } else if (g.target && g.cycle_at >= 0) {
    app::trf(ls, "%d of %d %s near", static_cast<int>(g.cycle_at + 1), static_cast<int>(g.n_cycle),
             kind_name.c_str());
  } else {
    ls.cat(kind_name.view());
  }
}

// Fills the panel's rows for `at`; returns how many actor options it shows.
usize PlacerFeature::fill_panel(render::UiFrame& ui, const PanelText& t, uptr at) noexcept {
  auto& p = ui.menu;
  p.clear();
  p.visible = true;
  p.cols = render::kPanelCols;
  p.scale_units = app::core_settings().menu_scale;
  p.menu_opacity = app::core_settings().menu_opacity;
  p.set_crumb(t.title.view());
  usize row = 0;
  panel_row(p, row++, render::RowKind::Title, t.title.view(), true);
  panel_row(p, row++, render::RowKind::Gap, {}, true);
  panel_row(p, row++, render::RowKind::Line, t.under.view(), at != 0);
  std::array<Opt, kMaxOpts> opts{};
  const usize n_opts = mode == PlacerMode::Look ? options_of(at, opts) : 0;
  // Its stats (an empty line kept for one with none and no switches: the panel doesn't jump).
  if (!t.stats.empty() || (n_opts == 0 && t.holds.empty()))
    panel_row(p, row++, render::RowKind::Line, t.stats.empty() ? std::string_view(" ") : t.stats.view(), true);
  if (!t.holds.empty())
    panel_row(p, row++, render::RowKind::Line, t.holds.view(), true);
  if (!t.instead.empty())
    panel_row(p, row++, render::RowKind::Line, t.instead.view(), false);
  for (usize i = 0; i < n_opts; ++i) {
    FixedString<40> label;
    auto sink = label.sink();
    option_label(at, opts[i], sink);
    panel_row(p, row++, option_on(at, opts[i]) ? render::RowKind::ToggleOn : render::RowKind::ToggleOff,
              label.view(), true);
  }
  panel_row(p, row++, render::RowKind::Line, t.list.view(), false);
  if (mode == PlacerMode::Explore)
    panel_row(p, row++, render::RowKind::Line, t.count.empty() ? std::string_view(" ") : t.count.view(), false);

  game::ActorInfo pa{};
  const bool on_actor = mode != PlacerMode::Explore && at && game::actor_read(at, pa);
  const Vec3 where = on_actor ? pa.pos : g.spot;
  // Where it is, under a heading of its own: x, y, z one width each, so the panel doesn't jump.
  const std::string_view heading = app::tr(on_actor ? "position" : "cursor");
  p.set_row_meta(row, render::RowKind::Heading, 0, false, heading);
  ++row;
  const f32 axes[3] = {where.x, where.y, where.z};
  for (usize i = 0; i < 3; ++i) {
    FixedString<24> num;
    num.sink().cat(Fixed{axes[i], 2});
    FixedString<32> line;
    line.push_back("xyz"[i]);
    line.push_back(' ');
    for (usize w = num.size(); w < 9; ++w)
      line.push_back(' ');
    line.cat(num.view());
    p.set_row_meta(row, render::RowKind::Line, 1, false, line.view());
    p.row_meta[row].plain = true;
    p.row_meta[row].shifted = true;  // under its heading, as the menu's items are
    ++row;
  }
  p.rows = row;
  return n_opts;
}

void PlacerFeature::fill_guide(render::UiFrame& ui, bool has_opts) const noexcept {
  // The controls, in the game's control guide across the bottom.
  static constexpr std::array<const char*, 3> kGuides = {
      "LS move  d-up/down height  RS camera  ZL/ZR zoom  X faster  L3 back to Link\n"
      "d-left/right next  L/R turn  A spawn  Y kill/despawn  R3 hide controls  B done",
      "LS move  d-up/down height  RS camera  ZL/ZR zoom  X faster  L3 back to Link\n"
      "d-left/right next  L/R kind  A go to  Y kill/despawn  R3 hide controls  B done",
      "LS move  d-up/down height  RS camera  ZL/ZR zoom  X faster  L3 back to Link\n"
      "d-left/right next  L/R kind  A go to  Y take Link: %s  R3 hide controls  B done",  // on / off
  };
  // browsing, on one with options: minus opens them
  static constexpr const char* kOptionsGuide =
      "LS move  d-up/down height  RS camera  ZL/ZR zoom  X faster  L3 back to Link\n"
      "d-left/right next  L/R kind  A go to  Y kill/despawn  minus actor options  "
      "R3 hide controls  B done";
  FixedString<192> guide;
  auto gs = guide.sink();
  if (mode == PlacerMode::Explore) {
    const FixedString<8> take(app::tr(take_link ? "on" : "off"));  // exploring: Y take Link, as it is now
    app::trf(gs, kGuides[2], take.c_str());
  } else {
    gs.cat(app::tr(mode == PlacerMode::Look && has_opts ? kOptionsGuide
                                                         : kGuides[mode == PlacerMode::Look ? 1 : 0]));
  }
  ui.guide.visible = true;
  ui.guide.alpha = 1.0f;
  copy_to_array(ui.guide.text, guide.view());
}

void PlacerFeature::on_ui_frame(render::UiFrame& ui) noexcept {
  if (mode == PlacerMode::Off || freecam_feature().ui_hidden || app::menu_system().is_open())
    return;

  PanelText t;
  if (mode == PlacerMode::Explore) {
    t.title.assign(app::tr("explorer"));
  } else if (mode == PlacerMode::Look) {
    t.title.assign(app::tr("browse actors"));
  } else {
    auto ts = t.title.sink();
    app::trf(ts, "place %s", spawn_actor.c_str());
  }
  const uptr at = describe_under(t);
  describe_list(t);
  fill_guide(ui, fill_panel(ui, t, at) > 0);
}

void PlacerFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("scene", [this](app::MenuBuilder& s) {
    s.action("explorer", [this]() noexcept {
      if (explore())
        app::menu_system().set_open(false);
    });
  });
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("actors", [this](app::MenuBuilder& m) {
      g_opts.page = app::menu_system().create_page("actor options").value_or(app::MenuBuilder::kNoPage);
    });
  });
}

void PlacerFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("explorer_take_link", take_link);
}

bool PlacerFeature::remote_placer(std::string_view args, StringSink& out) noexcept {
  if (args == "off") {
    stop();
    out.cat("off");
  } else if (args == "explore") {
    if (!explore())
      return app::reply_err(out, "placer explore failed");
    out.cat("explore");
  } else if (args == "look") {
    if (!look(look_kind))
      return app::reply_err(out, "placer look failed");
    out.cat("look");
  } else if (!args.empty()) {
    // Only the names the game has: one it has no ActorInfo row for would take a template slot for
    // good.
    std::string_view rest = args;
    const std::string_view name = next_token(rest);
    const std::string_view actor = ActorsMenuFeature::known_actor(name);
    if (actor.empty())
      return app::reply_printf(out, false, "placer: %.*s isn't one of the %d actors the game has",
                               app::pf_len(name), name.data(), actor_names_count);
    if (!actors_menu_feature().place(actor, false))
      return app::reply_err(out, "placer place failed");
    out.cat("place");
  } else {
    out.cat(mode == PlacerMode::Off ? "off" : "active");
  }
  return true;
}

std::span<const app::FeatureVerb> PlacerFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "placer", &PlacerFeature::remote_placer, "placer [off | explore | look | <actor>]",
          "The actor placer: `explore` and `look` start those modes, an actor's name starts "
          "placing that actor (only the names the game has), `off` stops it. Without a word it "
          "says `off` or `active`.")};
  return kVerbs;
}

}  // namespace gz::features
