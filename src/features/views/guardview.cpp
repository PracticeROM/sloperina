#include "features/views/guardview.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

#include "app/lang.hpp"
#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "features/debug/placer.hpp"
#include "game/actors.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "game/phive.hpp"
#include "platform/log.hpp"
#include "render/overlay3d.hpp"
#include "render/overlay_palette.hpp"

#include "game/generated/data.h"

// A guard is any actor whose parameter table has a SecurityGuardParam of its own. While on duty
// its AI finds Link with one of two sights, chosen by AlertMode.UseCustomLOS:
//   - the custom line of sight from the Head bone: Link's distance across the ground under a
//     range, the angle off the head's front under AngleInFront either way, his height inside a
//     band round the head's. Range, angle and band come from the game's own functions for the
//     guard as it is now, an Alert and a Find set; the alert set's further band is drawn fainter.
//   - otherwise the engine's sight with the "SecurityGuard" custom param: 7.5 m across, 7.5 m up
//     or down, DiscoverAngle 90 (drawn as that either way of the front).
// Either way Link is found closer than AlertMode.CloseToPlayer's threshold: the ring.
//
// Rays from the head across each sight stop each where it hits the scene (a few guards a frame).
// The colour is the guard's state, its BSA brain verb: green searching, blue alerted, red caught
// or seeing Link now, grey off duty. The paths are the map's Guide rails a guard is on or near,
// with a ring where guards stop and a tick the way they face there.

namespace gz::features {

namespace {

constexpr f32 kRange = 60.0f;         // guards further from Link aren't looked at
constexpr usize kMaxGuards = 16;
constexpr usize kMaxChoices = 16;
constexpr int kScanFrames = 20;
constexpr int kLogFrames = 600;
constexpr f32 kGroundLift = 0.05f;
constexpr int kSlices = 24;
constexpr int kRingSlices = 20;
constexpr int kRays = 25;
constexpr int kRayBudget = 75;        // rays cast a frame
constexpr f32 kTargetUp = 0.8f;       // the rays aim this far over the guard's feet
constexpr f32 kPathNear = 4.0f;
constexpr f32 kPathLift = 0.1f;
constexpr f32 kStopRing = 0.4f;
constexpr f32 kStopTick = 1.2f;
constexpr f32 kLineW = 2.4f;

constexpr f32 kSightRange = 7.5f;
constexpr f32 kSightBelow = -7.5f;
constexpr f32 kSightAbove = 7.5f;
constexpr f32 kSightAngle = 90.0f;

constexpr u32 kComponentsParamTable = 0xA8u;
constexpr u32 kTableCount = 0x30u;
constexpr u32 kTableEntries = 0x38u;
constexpr u32 kEntryHolder = 0x08u;
constexpr u32 kHolderParam = 0x150u;
constexpr u32 kHashSecurityGuardParam = 0x6160B32Au;
constexpr u32 kAlertClose = 0x58u;
constexpr u32 kAlertUseCustomLos = 0xFDu;
constexpr u32 kCloseLight = 0x3Cu;
constexpr u32 kCloseDark = 0x38u;
constexpr u32 kComponentsBsa = 0x188u;
constexpr u32 kBsaBrainVerb = 0x28u;
constexpr u32 kVerbAlerted = 5;
constexpr u32 kVerbDiscovered = 51;
constexpr u32 kVerbNotice = 54;
constexpr u32 kVerbVeryClose = 59;

struct Sight {
  f32 range = 0.0f, angle = 0.0f, below = 0.0f, above = 0.0f;  // metres, degrees either way
};

enum Status : u8 { kOff, kSearch, kAlerted, kCaught };
constexpr std::array<std::string_view, 4> kStatusNames = {"off duty", "searching", "alerted",
                                                          "caught"};
constexpr std::array<u32, 4> kStatusColour = {render::palette::kGuardOff, render::palette::kGuardSearch,
                                              render::palette::kGuardAlerted,
                                              render::palette::kGuardCaught};

struct Guard {
  uptr actor = 0;
  FixedString<48> name{};
  bool on_duty = false, custom = false, dark = false, head_known = false;
  Vec3 feet{};
  Vec3 head{};
  std::array<f32, 9> rows{};  // the head's rotation, rows
  f32 front_x = 0.0f, front_z = 0.0f;
  Sight find{}, alert{};
  f32 close = 0.0f;
  u32 verb = 0;
  Status status = kOff;
  bool sees_link = false;
  int logged = 0;
  f32 ray_half = 0.0f;
  std::array<f32, kRays> reach{};
  bool rays_known = false;
};

// An actor's own switches (the actor browser's options), off until turned on.
struct Choice {
  uptr actor = 0;
  u64 instance = 0;
  std::array<bool, 2> shown{};
};

struct State {
  game::PerActorSet<Choice, kMaxChoices> choices{};
  uptr selected_before = 0;
  FixedVec<Guard, kMaxGuards> guards{};
  FixedVec<uptr, kMaxGuards> found{};
  int scan_wait = 0;
  usize ray_next = 0;
};

constinit State g{};

// What is read here: a 4-aligned address, mapped for `size` bytes.
bool readable(const game::GameEnv& env, uptr addr, usize size) noexcept {
  return addr && (addr & 3u) == 0 && env.mem->is_mapped(addr, size, platform::MemPerm::Read);
}
uptr ptr_at(const game::GameEnv& env, uptr addr) noexcept {
  return readable(env, addr, 8) ? env.read_or<uptr>(addr) : 0;
}

// Whether the actor has a SecurityGuardParam of its own (not the getter's shared default).
bool is_guard(const game::GameEnv& env, uptr actor) noexcept {
  const uptr components = ptr_at(env, actor + game::off::kActorComponents);
  const uptr table = ptr_at(env, components + kComponentsParamTable);
  if (!readable(env, table + kTableEntries, 8))
    return false;
  const i32 count = env.read_or<i32>(table + kTableCount);
  const uptr entries = env.read_or<uptr>(table + kTableEntries);
  if (count <= 0 || count > 4096 || !readable(env, entries, static_cast<usize>(count) * 8u))
    return false;
  for (i32 i = 0; i < count; ++i) {
    const uptr e = env.read_or<uptr>(entries + static_cast<uptr>(i) * 8u);
    if (!readable(env, e, kEntryHolder + 8) || env.read_or<u32>(e) != kHashSecurityGuardParam)
      continue;
    const uptr holder = env.read_or<uptr>(e + kEntryHolder);
    return ptr_at(env, holder + kHolderParam) != 0;
  }
  return false;
}

Sight custom_sight(const game::GameEnv& env, uptr actor, bool alert) noexcept {
  using LosValue = f32(uptr, const bool*);
  const auto value = [&](u32 off) noexcept {
    return game::call_game<LosValue>(env.main_base, off, actor, &alert);
  };
  return Sight{value(env.build->guard_los_range), value(env.build->guard_los_angle),
               value(env.build->guard_los_below), value(env.build->guard_los_above)};
}

bool read_guard(const game::GameEnv& env, uptr actor, std::string_view name, Guard& gd) noexcept {
  const uptr param = game::call_game<uptr(uptr)>(env.main_base, env.build->guard_param, actor);
  if (!param)
    return false;
  const uptr alert_mode = game::call_game<uptr(uptr)>(env.main_base, env.build->guard_alert_mode, param);
  const auto pos = env.read_opt<Vec3>(actor + game::off::kActorPos);
  if (!pos)
    return false;
  gd = Guard{};
  gd.actor = actor;
  gd.name.assign(name);
  gd.feet = *pos;
  gd.on_duty = game::call_game<bool(uptr)>(env.main_base, env.build->guard_on_duty, actor);
  gd.dark = game::call_game<bool(uptr)>(env.main_base, env.build->guard_in_dark, actor);
  gd.custom = readable(env, alert_mode, kAlertUseCustomLos + 1) &&
              env.read_or<u8>(alert_mode + kAlertUseCustomLos) != 0;
  const uptr close = ptr_at(env, alert_mode + kAlertClose);
  const uptr close_at = close + (gd.dark ? kCloseDark : kCloseLight);
  gd.close = close && readable(env, close_at, 4) ? env.read_or<f32>(close_at) : 0.0f;
  if (!(gd.close >= 0.0f && gd.close < 50.0f))
    gd.close = 0.0f;
  const uptr components = ptr_at(env, actor + game::off::kActorComponents);
  const uptr bsa = ptr_at(env, components + kComponentsBsa);
  gd.verb = readable(env, bsa + kBsaBrainVerb, 4) ? env.read_or<u32>(bsa + kBsaBrainVerb) : 0;

  if (const auto m = game::actor_bone_matrix(actor, "Head")) {
    gd.head_known = true;
    gd.head = {(*m)[3], (*m)[7], (*m)[11]};
    for (usize r = 0; r < 3; ++r)
      for (usize c = 0; c < 3; ++c)
        gd.rows[r * 3 + c] = (*m)[r * 4 + c];
  } else {
    gd.rows = env.read_or<std::array<f32, 9>>(actor + game::off::kActorRot);
    gd.head = {pos->x, pos->y + 1.6f, pos->z};
  }
  // The front: the head's +Y; the body's +Z without a head.
  f32 fx = gd.head_known ? gd.rows[1] : gd.rows[2];
  f32 fz = gd.head_known ? gd.rows[7] : gd.rows[8];
  f32 len = fast_sqrtf(fx * fx + fz * fz);
  if (len < 1e-3f) {
    fx = 0.0f;
    fz = 1.0f;
    len = 1.0f;
  }
  gd.front_x = fx / len;
  gd.front_z = fz / len;

  if (gd.custom) {
    gd.find = custom_sight(env, actor, false);
    gd.alert = custom_sight(env, actor, true);
  } else {
    gd.find = Sight{kSightRange, kSightAngle, kSightBelow, kSightAbove};
  }
  const f32 widest = std::max(gd.find.angle, gd.alert.angle);
  gd.ray_half = std::min(widest, 180.0f) * kDegToRad;
  return true;
}

// --- the rays -----------------------------------------------------------------------------

f32 max_range(const Guard& gd) noexcept { return std::max(gd.find.range, gd.alert.range); }

// The direction `a` radians round from the front, as (x, z).
Vec2 turned(const Guard& gd, f32 a) noexcept { return turned_xz({gd.front_x, gd.front_z}, a); }

f32 ray_angle(const Guard& gd, int i) noexcept {
  return -gd.ray_half + 2.0f * gd.ray_half * static_cast<f32>(i) / (kRays - 1);
}

void cast_rays(Guard& gd) noexcept {
  const f32 range = max_range(gd);
  for (int i = 0; i < kRays; ++i) {
    const Vec2 d = turned(gd, ray_angle(gd, i));
    const Vec3 to{gd.head.x + d.x * range, gd.feet.y + kTargetUp, gd.head.z + d.y * range};
    gd.reach[static_cast<usize>(i)] = range;
    if (const auto hit = game::phive_ground_cast(gd.head, to)) {
      gd.reach[static_cast<usize>(i)] = dist_xz(hit->pos, gd.head);
    }
  }
  gd.rays_known = true;
}

// How far across the sight goes `a` radians round from the front before something is in the way.
f32 reach_at(const Guard& gd, f32 a) noexcept {
  if (!gd.rays_known || gd.ray_half <= 0.0f)
    return 1e9f;
  const f32 t = (a + gd.ray_half) / (2.0f * gd.ray_half) * (kRays - 1);
  if (t <= 0.0f)
    return gd.reach[0];
  if (t >= kRays - 1)
    return gd.reach[kRays - 1];
  const auto i = static_cast<usize>(t);
  const f32 f = t - static_cast<f32>(i);
  return gd.reach[i] + (gd.reach[i + 1] - gd.reach[i]) * f;
}

// --- Link in a sight ----------------------------------------------------------------------

bool in_sight(const Guard& gd, const Sight& s, Vec3 link) noexcept {
  if (s.range <= 0.0f || s.angle <= 0.0f)
    return false;
  const f32 dx = link.x - gd.head.x, dz = link.z - gd.head.z;
  const f32 across = dist_xz(link, gd.head);
  if (across >= s.range)
    return false;
  // Link's way round from the front, as turned() goes (the rays' reach is looked up by it)
  f32 off = 0.0f;
  if (across > 1e-3f) {
    off = angle_xz({gd.front_x, gd.front_z}, {dx, dz});
    if (std::abs(off) >= s.angle * kDegToRad)
      return false;
  }
  if (across >= reach_at(gd, off))
    return false;
  const f32 up = gd.head_known ? gd.rows[3] : 1.0f;
  const f32 tilt = gd.head_known ? gd.rows[4] : 0.0f;
  const f32 low = gd.head.y + up * s.below + tilt * across;
  const f32 high = gd.head.y + up * s.above + tilt * across;
  return link.y >= low && link.y <= high;
}

bool too_close(const Guard& gd, Vec3 link) noexcept {
  const Vec3 d = link - gd.head;
  return gd.close > 0.0f && d.x * d.x + d.y * d.y + d.z * d.z < gd.close * gd.close;
}

Status status_of(const Guard& gd) noexcept {
  if (!gd.on_duty)
    return kOff;
  if (gd.verb == kVerbDiscovered || gd.sees_link)
    return kCaught;
  if (gd.verb == kVerbAlerted || gd.verb == kVerbNotice || gd.verb == kVerbVeryClose)
    return kAlerted;
  return kSearch;
}

void log_guard(const Guard& gd) noexcept {
  platform::log_printf(
      "guard vision: %s %#lx %s (verb %u)%s%s head %s (%.2f %.2f %.2f) front (%.2f %.2f) close %.1f",
      gd.name.c_str(), static_cast<unsigned long>(gd.actor), kStatusNames[gd.status].data(),
      static_cast<unsigned>(gd.verb), gd.custom ? ", custom sight" : ", standard sight",
      gd.dark ? ", dark" : "", gd.head_known ? "bone" : "guessed", static_cast<double>(gd.head.x),
      static_cast<double>(gd.head.y), static_cast<double>(gd.head.z),
      static_cast<double>(gd.front_x), static_cast<double>(gd.front_z),
      static_cast<double>(gd.close));
  platform::log_printf(
      "guard vision:   find %.1f m %.0f deg %.1f..%.1f   alert %.1f m %.0f deg %.1f..%.1f   rays %s "
      "%.1f %.1f %.1f",
      static_cast<double>(gd.find.range), static_cast<double>(gd.find.angle),
      static_cast<double>(gd.find.below), static_cast<double>(gd.find.above),
      static_cast<double>(gd.alert.range), static_cast<double>(gd.alert.angle),
      static_cast<double>(gd.alert.below), static_cast<double>(gd.alert.above),
      gd.rays_known ? "left/mid/right" : "not yet", static_cast<double>(gd.reach[0]),
      static_cast<double>(gd.reach[kRays / 2]), static_cast<double>(gd.reach[kRays - 1]));
}

u64 instance_of(uptr actor) noexcept {
  const u64 id = game::actor_instance_id(actor).value_or(0);
  return id == ~0ull || id == 0xFFFFFFFFull ? 0 : id;
}

bool own_of(uptr actor, int what) noexcept {
  const Choice* c = g.choices.find(actor);
  return c && c->shown[what];
}

bool shows(uptr actor, int what) noexcept {
  const auto& gv = guardview_feature();
  return own_of(actor, what) || (gv.shown && (what == GuardViewFeature::kVision || gv.show_rails));
}

std::span<const railowner_t> owners_of(u64 instance) noexcept {
  const auto all = game::data::rail_owners();
  if (!instance)
    return {};
  const auto lo = std::lower_bound(all.begin(), all.end(), instance,
                                   [](const railowner_t& o, u64 id) noexcept { return o.instance < id; });
  auto hi = lo;
  while (hi != all.end() && hi->instance == instance)
    ++hi;
  return {lo, hi};
}


// The NPC actors near Link (or the actor browser's spot) that are guards; the one the browser is
// on first, and those with a choice of their own wherever they are.
void scan(const game::GameEnv& env, Vec3 link) noexcept {
  g.found.clear();
  const auto& placer = placer_feature();
  const uptr selected = placer.selected();
  const std::optional<Vec3> spot = placer.spot();
  if (selected && is_guard(env, selected))
    (void)g.found.push_back(selected);
  game::for_each_actor([&](const game::ActorInfo& a) noexcept {
    if (g.found.full())
      return false;
    if (!game::actor_alive(a) || !a.name.view().starts_with("Npc_") || a.ptr == selected)
      return true;
    const bool near_link = (a.pos - link).len_sq() <= kRange * kRange;
    const bool near_spot = spot && (a.pos - *spot).len_sq() <= kRange * kRange;
    if ((near_link || near_spot) && is_guard(env, a.ptr))
      (void)g.found.push_back(a.ptr);
    return true;
  });
  g.choices.drop_gone();
  for (const Choice& c : g.choices) {
    if (g.found.full())
      break;
    bool listed = false;
    for (usize k = 0; k < g.found.size(); ++k)
      listed |= g.found[k] == c.actor;
    if (!listed && is_guard(env, c.actor))
      (void)g.found.push_back(c.actor);
  }
}

// --- drawing ------------------------------------------------------------------------------

Vec3 apex_of(const Guard& gd) noexcept { return {gd.head.x, gd.feet.y + kGroundLift, gd.head.z}; }

Vec3 at(const Guard& gd, f32 r, f32 a) noexcept {
  const Vec3 p = apex_of(gd);
  const Vec2 d = turned(gd, a);
  return {p.x + d.x * r, p.y, p.z + d.y * r};
}

// How far sight `s` goes at slice k across its angle (short of the rays' hits), and its angle.
f32 sight_edge(const Guard& gd, const Sight& s, int k, f32& a) noexcept {
  const f32 half = std::min(s.angle, 180.0f) * kDegToRad;
  a = -half + 2.0f * half * static_cast<f32>(k) / kSlices;
  return std::min(s.range, reach_at(gd, a));
}

// The find sight's reach at angle `a`, or 0 outside its angle.
f32 find_reach(const Guard& gd, f32 a) noexcept {
  return a >= -gd.find.angle * kDegToRad && a <= gd.find.angle * kDegToRad
             ? std::min(gd.find.range, reach_at(gd, a))
             : 0.0f;
}

void sight_lines(render::Overlay3D& ov, const Guard& gd, const Sight& s, u32 rgb) noexcept {
  if (s.range <= 0.0f || s.angle <= 0.0f)
    return;
  const Vec3 apex = apex_of(gd);
  Vec3 prev{};
  for (int k = 0; k <= kSlices; ++k) {
    f32 a = 0.0f;
    const Vec3 p = at(gd, sight_edge(gd, s, k, a), a);
    if ((k == 0 || k == kSlices) && s.angle < 179.5f)
      ov.line(apex, p, rgb, true, kLineW);
    if (k > 0)
      ov.line(prev, p, rgb, true, kLineW);
    prev = p;
  }
}

void band_lines(render::Overlay3D& ov, const Guard& gd, u32 rgb) noexcept {
  Vec3 prev{};
  for (int k = 0; k <= kSlices; ++k) {
    f32 a = 0.0f;
    const f32 r = sight_edge(gd, gd.alert, k, a);
    const Vec3 p = at(gd, r, a);
    if ((k == 0 || k == kSlices) && gd.alert.angle < 179.5f) {
      const f32 in = find_reach(gd, a);
      if (r > in)
        ov.line(at(gd, in, a), p, rgb, true, kLineW);
    }
    if (k > 0)
      ov.line(prev, p, rgb, true, kLineW);
    prev = p;
  }
}

void ring_lines(render::Overlay3D& ov, const Guard& gd, u32 rgb) noexcept {
  Vec3 prev{};
  for (int k = 0; k <= kRingSlices; ++k) {
    const Vec3 p = at(gd, gd.close, kTwoPi * static_cast<f32>(k) / kRingSlices);
    if (k > 0)
      ov.line(prev, p, rgb, true, kLineW);
    prev = p;
  }
}

void sight_faces(render::Overlay3D& ov, const Guard& gd) noexcept {
  const u32 near = render::palette::with_alpha(kStatusColour[gd.status],
                                               render::palette::kGuardFaceAlpha);
  const u32 far = render::palette::with_alpha(kStatusColour[gd.status],
                                              render::palette::kGuardFarAlpha);
  const Vec3 apex = apex_of(gd);
  if (gd.find.range > 0.0f && gd.find.angle > 0.0f) {
    for (int k = 0; k < kSlices; ++k) {
      f32 a = 0.0f, b = 0.0f;
      const Vec3 p = at(gd, sight_edge(gd, gd.find, k, a), a);
      const Vec3 q = at(gd, sight_edge(gd, gd.find, k + 1, b), b);
      ov.tri(apex, p, q, near, true);
    }
  }
  if (gd.custom && gd.alert.range > 0.0f && gd.alert.angle > 0.0f) {
    for (int k = 0; k < kSlices; ++k) {
      f32 a = 0.0f, b = 0.0f;
      const f32 ra = sight_edge(gd, gd.alert, k, a);
      const f32 rb = sight_edge(gd, gd.alert, k + 1, b);
      const f32 fa = find_reach(gd, a);
      const f32 fb = find_reach(gd, b);
      if (ra <= fa && rb <= fb)
        continue;
      const Vec3 ia = at(gd, std::min(fa, ra), a);
      const Vec3 ib = at(gd, std::min(fb, rb), b);
      const Vec3 p = at(gd, ra, a);
      const Vec3 q = at(gd, rb, b);
      ov.tri(ia, p, q, far, true);
      ov.tri(ia, q, ib, far, true);
    }
  }
  if (gd.close > 0.0f) {
    for (int k = 0; k < kRingSlices; ++k) {
      const Vec3 p = at(gd, gd.close, kTwoPi * static_cast<f32>(k) / kRingSlices);
      const Vec3 q = at(gd, gd.close, kTwoPi * static_cast<f32>(k + 1) / kRingSlices);
      ov.tri(apex, p, q, near, true);
    }
  }
}

const railmap_t* rail_map() noexcept {
  const auto map = game::current_map();
  if (map.empty())
    return nullptr;
  for (const railmap_t& m : game::data::railmaps())
    if (std::string_view(m.map) == map.view())
      return &m;
  return nullptr;
}

// A guard's feet within kPathNear across (and a few metres up or down) of the rail's run.
bool rail_has_guard(const rail_t& rail) noexcept {
  const int segments = rail.closed ? rail.n : rail.n - 1;
  for (const Guard& gd : g.guards) {
    if (!shows(gd.actor, GuardViewFeature::kPath))
      continue;
    const Vec3 f = gd.feet;
    for (int s = 0; s < segments; ++s) {
      const f32* a = data_rail_points[rail.first + s].t;
      const f32* b = data_rail_points[rail.first + (s + 1) % rail.n].t;
      const f32 ux = b[0] - a[0], uz = b[2] - a[2], len2 = ux * ux + uz * uz;
      f32 t = len2 > 1e-6f ? ((f.x - a[0]) * ux + (f.z - a[2]) * uz) / len2 : 0.0f;
      t = std::clamp(t, 0.0f, 1.0f);
      const f32 dx = a[0] + ux * t - f.x, dz = a[2] + uz * t - f.z;
      const f32 dy = a[1] + (b[1] - a[1]) * t - f.y;
      if (dx * dx + dz * dz < kPathNear * kPathNear && dy > -3.0f && dy < 3.0f)
        return true;
    }
  }
  return false;
}

// An actor whose own path switch is on walks this rail (the layout links them).
bool rail_chosen(int r) noexcept {
  for (const Choice& c : g.choices) {
    if (!c.shown[GuardViewFeature::kPath])
      continue;
    for (const railowner_t& o : owners_of(c.instance))
      if (o.rail == r)
        return true;
  }
  return false;
}

void path_lines(render::Overlay3D& ov) noexcept {
  const railmap_t* map = rail_map();
  if (!map)
    return;
  const u32 rgb = render::palette::kGuardPath;
  for (int r = map->first; r < map->first + map->n; ++r) {
    const rail_t& rail = data_rails[r];
    if (!rail_chosen(r) && !rail_has_guard(rail))
      continue;
    for (int i = 0; i < rail.n; ++i) {
      const railpoint_t& p = data_rail_points[rail.first + i];
      const Vec3 a{p.t[0], p.t[1] + kPathLift, p.t[2]};
      if (i + 1 < rail.n || rail.closed) {
        const railpoint_t& q = data_rail_points[rail.first + (i + 1) % rail.n];
        ov.line(a, {q.t[0], q.t[1] + kPathLift, q.t[2]}, rgb, false, kLineW);
      }
      if (p.wait > 0) {
        Vec3 prev{};
        for (int k = 0; k <= 12; ++k) {
          const f32 ang = kTwoPi * static_cast<f32>(k) / 12.0f;
          const Vec3 c{a.x + std::sin(ang) * kStopRing, a.y, a.z + std::cos(ang) * kStopRing};
          if (k > 0)
            ov.line(prev, c, rgb, false, kLineW);
          prev = c;
        }
        const f32 sx = std::sin(p.yaw), sz = std::cos(p.yaw);
        ov.line({a.x + sx * kStopRing, a.y, a.z + sz * kStopRing},
                {a.x + sx * kStopTick, a.y, a.z + sz * kStopTick}, rgb, false, kLineW);
      } else {
        ov.line({a.x - 0.2f, a.y, a.z}, {a.x + 0.2f, a.y, a.z}, rgb, false, kLineW);
        ov.line({a.x, a.y, a.z - 0.2f}, {a.x, a.y, a.z + 0.2f}, rgb, false, kLineW);
      }
    }
  }
}

}  // namespace

constinit GuardViewFeature g_guardview{};

void GuardViewFeature::on_frame(bool /*menu_open*/) noexcept {
  const auto& env = game::active_env();
  const auto link = game::link_drawn_pos();
  if (!active() || !env || !link) {
    g.guards.clear();
    g.found.clear();
    g.scan_wait = 0;
    return;
  }
  const uptr selected = placer_feature().selected();
  if (--g.scan_wait <= 0 || selected != g.selected_before) {
    scan(env, *link);
    g.scan_wait = kScanFrames;
    g.selected_before = selected;
  }
  const auto was = g.guards;
  const auto before_of = [&](uptr actor) noexcept -> const Guard* {
    return was.find([actor](const Guard& w) { return w.actor == actor; });
  };
  g.guards.clear();
  for (usize i = 0; i < g.found.size(); ++i) {
    game::ActorInfo a{};
    if (!game::actor_read(g.found[i], a) || !game::actor_alive(a))
      continue;
    Guard* slot = g.guards.emplace_back();
    if (!slot)
      break;
    Guard& gd = *slot;
    if (!read_guard(env, g.found[i], a.name.view(), gd)) {
      g.guards.pop_back();
      continue;
    }
    const Guard* before = before_of(gd.actor);
    if (before && before->rays_known) {
      gd.reach = before->reach;
      gd.rays_known = true;
    }
    gd.logged = before ? before->logged + 1 : 0;
  }
  // The rays: a few guards a frame, in turn (a new one first).
  int budget = kRayBudget;
  for (usize i = 0; i < g.guards.size() && budget >= kRays; ++i) {
    if (!g.guards[i].rays_known && shows(g.guards[i].actor, kVision)) {
      cast_rays(g.guards[i]);
      budget -= kRays;
    }
  }
  for (usize tries = 0; tries < g.guards.size() && budget >= kRays; ++tries) {
    g.ray_next = (g.ray_next + 1) % g.guards.size();
    if (!shows(g.guards[g.ray_next].actor, kVision))
      continue;
    cast_rays(g.guards[g.ray_next]);
    budget -= kRays;
  }
  for (usize i = 0; i < g.guards.size(); ++i) {
    Guard& gd = g.guards[i];
    gd.sees_link = gd.on_duty && (in_sight(gd, gd.find, *link) ||
                                  (gd.custom && in_sight(gd, gd.alert, *link)) || too_close(gd, *link));
    gd.status = status_of(gd);
    const Guard* before = before_of(gd.actor);
    if (!before || gd.logged >= kLogFrames) {
      log_guard(gd);
      gd.logged = 0;
    } else if (before->status != gd.status) {
      platform::log_printf("guard vision: %s %#lx %s -> %s (verb %u)", gd.name.c_str(),
                           static_cast<unsigned long>(gd.actor), kStatusNames[before->status].data(),
                           kStatusNames[gd.status].data(), static_cast<unsigned>(gd.verb));
    }
  }
}

void GuardViewFeature::on_overlay(render::Overlay3D& ov) noexcept {
  ov.set_source(render::OverlaySource::Guards);
  if (!active())
    return;
  for (usize i = 0; i < g.guards.size(); ++i)
    if (shows(g.guards[i].actor, kVision))
      sight_faces(ov, g.guards[i]);
  for (usize i = 0; i < g.guards.size(); ++i) {
    const Guard& gd = g.guards[i];
    if (!shows(gd.actor, kVision))
      continue;
    const u32 rgb = kStatusColour[gd.status];
    if (gd.custom && gd.alert.range > 0.0f)
      band_lines(ov, gd, rgb);
    sight_lines(ov, gd, gd.find, rgb);
    if (gd.close > 0.0f)
      ring_lines(ov, gd, rgb);
  }
  path_lines(ov);
}

bool GuardViewFeature::is_guard(uptr actor) const noexcept {
  const auto& env = game::active_env();
  return env && actor && ::gz::features::is_guard(env, actor);
}

bool GuardViewFeature::has_path(uptr actor) const noexcept {
  return is_guard(actor) || !owners_of(instance_of(actor)).empty();
}

usize GuardViewFeature::rails_of(uptr actor) const noexcept {
  return actor ? owners_of(instance_of(actor)).size() : 0;
}

bool GuardViewFeature::own(uptr actor, Part what) const noexcept { return own_of(actor, what); }

void GuardViewFeature::toggle(uptr actor, Part what) noexcept {
  const bool now = !own(actor, what);
  g.choices.find_or_add(Choice{actor, instance_of(actor), {}}).shown[what] = now;
  g.scan_wait = 0;
  platform::log_printf("guard vision: %#lx %s %s (%d rails its own)", static_cast<unsigned long>(actor),
                       what == kVision ? "vision" : "path", now ? "on" : "off",
                       static_cast<int>(owners_of(instance_of(actor)).size()));
}

bool GuardViewFeature::active() const noexcept {
  if (shown)
    return true;
  for (const Choice& c : g.choices)
    if (c.shown[kVision] || c.shown[kPath])
      return true;
  return false;
}

void GuardViewFeature::status_text(StringSink& out) const noexcept {
  if (!shown) {
    out.cat(app::tr("off"));
    return;
  }
  int on = 0, alerted = 0, caught = 0;
  for (usize i = 0; i < g.guards.size(); ++i) {
    on += g.guards[i].on_duty;
    alerted += g.guards[i].status == kAlerted;
    caught += g.guards[i].status == kCaught;
  }
  const int n = static_cast<int>(g.guards.size());
  if (n == 0)
    out.cat(app::tr("no guards near"));
  else if (caught)
    app::trf(out, "%d guards, %d on duty   CAUGHT by %d", n, on, caught);
  else if (alerted)
    app::trf(out, "%d guards, %d on duty   %d alerted", n, on, alerted);
  else
    app::trf(out, "%d guards, %d on duty", n, on);
}

void GuardViewFeature::on_menu(app::MenuBuilder& root) noexcept {
  app::environment_page(
      root, "guards", "where guards catch link, and the paths they walk",
      [this](app::MenuBuilder& m) {
        m.setting_toggle("guard vision", shown)
            .hint("where guards catch link   green searching, blue alerted, red caught")
            .log_label("guard vision:")
            .setting_toggle("patrol paths", show_rails)
            .hint("the paths they walk; a ring where they stop and look round")
            .log_label("patrol paths:")
            .indent(2);
      },
      [this](StringSink& out) noexcept { status_text(out); });
}

void GuardViewFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("guard_vision", shown);
  s.visit("guard_patrol_paths", show_rails);
}

bool GuardViewFeature::remote_guardview(std::string_view args, StringSink& out) noexcept {
  (void)app::remote_toggle_flag("guardview", args, shown, out);
  return true;
}

std::span<const app::FeatureVerb> GuardViewFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "guardview", &GuardViewFeature::remote_guardview, "guardview [on|off]",
          "The guards' sight and path view on or off; flips it when neither is given.")};
  return kVerbs;
}

}  // namespace gz::features
