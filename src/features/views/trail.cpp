#include "core/binary.hpp"
#include "features/views/trail.hpp"

#include <array>
#include <atomic>
#include <cmath>

#include "features/saves/memfile.hpp"
#include "features/views/drownview.hpp"
#include "game/actors.hpp"
#include "game/env.hpp"
#include "game/offsets.hpp"
#include "game/patch_abi.hpp"
#include "game/phive.hpp"
#include "platform/log.hpp"
#include "render/overlay3d.hpp"
#include "render/overlay_palette.hpp"

namespace gz::features {

namespace off = game::off;

// While the slot is set, the stub calls trail_step for every character body's every substep
// (maybe on a physics thread). It is set while a switched-on cucco fades out or is hidden after
// drowning (before it's put back: the teleport) and kGraceFrames after. trail_step keeps nothing
// until Link's first substep in that window faster than kTriggerSpeed or longer than
// kTriggerStep (the pull); from it, kTrailFrames game frames of substeps are kept.

namespace {

using platform::MemPerm;

constexpr u32 kTrailFrames = 8;
constexpr f32 kTriggerSpeed = 50.0f;
constexpr f64 kTriggerStep = 0.5;
constexpr int kMaxSteps = 128;
constexpr f32 kNodeSize = 0.06f;
constexpr f64 kJumpMin = 0.01;
constexpr int kGraceFrames = 30;
constexpr int kRebindFrames = 60;
constexpr usize kOwnMax = 4;
constexpr f32 kContactMin = 20.0f;
constexpr f32 kDiscR = 0.08f;
constexpr int kDiscSides = 12;
constexpr f32 kDiscAlpha = 0.85f;  // the discs nearly solid
constexpr f32 kNormalLen = 0.25f;
constexpr usize kMaxContacts = 32;
constexpr f32 kTargetR = 0.25f;

constexpr u32 kMaxBodies = 20000;

constexpr u32 kEven = 0xFFFF8C1Au;    // orange: the trail's frames 1, 3, 5...
constexpr u32 kOdd = 0xFF33D9FFu;     // cyan: its frames 2, 4, 6...
constexpr u32 kJump = 0xFFFF2626u;    // red: where a step didn't start where the last ended
constexpr u32 kNode = 0xFFF5F5F5u;    // white: the points between the steps
constexpr u32 kBounce = 0xFFFFEB26u;  // yellow: a bounce in a frame, along its normal
constexpr u32 kTarget = 0xFF4DFF66u;  // green: the cucco's own body, which the hold pulls toward

enum TrailState : int { kIdle, kArmed, kCapturing, kDone };

struct Step {
  f64 from[3];
  f64 to[3];
  f32 v[3];
  u32 frame;  // 0: the pull's first
};

// A bounce: the velocity changed between two steps of a frame (at the end of the first).
struct Contact {
  int step = 0;
  Vec3 n{};
  f32 in = 0, out = 0;  // the velocity along the normal before and after
  Vec3 at{};
};

struct Own {
  uptr actor = 0;  // 0 while it's being found again after a memfile load
  u64 id = 0;
  FixedString<64> pack{};
  int rebind = 0;
};

struct Shared {
  std::array<Step, kMaxSteps> steps{};
  std::atomic<int> n_steps{0};
  std::atomic<int> state{kIdle};
  std::atomic<uptr> armed_motion{0};
  std::atomic<u32> start_frame{0};
  std::atomic<uptr> cucco_body{0};
  std::atomic<u32> last_step_frame{0};
  std::array<std::array<f32, 3>, kTrailFrames + 1> cucco_at{};
  std::atomic<u32> bodies_ok{0};
  std::atomic<u32> n_calls{0}, n_link{0};
  std::atomic<f32> fastest2{0}, longest2{0};
  std::atomic<uptr> other_motion{0};
  uptr frame_addr = 0;  // main + frame_counter
};

struct Local {
  bool hooked = false;
  uptr slot = 0;
  uptr slot_now = 0;
  uptr armed_cucco = 0;
  uptr capture_cucco = 0;
  u64 capture_id = 0;
  std::array<Own, kOwnMax> own{};
  usize n_own = 0;
  bool was_loading = false;
  u32 last_frame = 0;
  int last_logged = kIdle;
  int grace = 0;
  bool caught = false;
};

constinit Shared s{};
constinit Local l{};
constinit std::array<u8, off::kHknpBodiesPerBlock * off::kHknpBodySize> g_block{};

u32 raw_frame() noexcept { return *reinterpret_cast<const volatile u32*>(s.frame_addr); }

// The stub's, at each capture frame's first substep: the cucco's body as the solver left it.
void copy_body(u32 f) noexcept {
  const uptr c = s.cucco_body.load(std::memory_order_acquire);
  if (f > kTrailFrames || !c)
    return;
  // On the physics thread: asks the kernel directly (SafeMem's cache belongs to the game thread).
  const auto r = platform::region_at(c + off::kHknpBodyPos);
  if (!r || !r->perm.has(MemPerm::Read) || c + off::kHknpBodyPos.end() > r->end())
    return;
  const auto* p = reinterpret_cast<const volatile f32*>(c + off::kHknpBodyPos);
  s.cucco_at[f] = {p[0], p[1], p[2]};
  s.bodies_ok.fetch_or(1u << f, std::memory_order_release);
}

void atomic_max(std::atomic<f32>& a, f32 v) noexcept {
  if (v > a.load(std::memory_order_relaxed))
    a.store(v, std::memory_order_relaxed);
}

// Called by the patch's stub with a body's hknpMotion and its new position.
void trail_step(uptr motion, f64 x, f64 y, f64 z) noexcept {
  s.n_calls.fetch_add(1, std::memory_order_relaxed);
  if (motion == 0 || motion != s.armed_motion.load(std::memory_order_relaxed)) {
    s.other_motion.store(motion, std::memory_order_relaxed);
    return;
  }
  s.n_link.fetch_add(1, std::memory_order_relaxed);
  int st = s.state.load();
  if (st != kArmed && st != kCapturing)
    return;
  const auto* p = reinterpret_cast<const volatile f64*>(motion + off::kHknpMotionRecord);
  const auto* v = reinterpret_cast<const volatile f32*>(motion + off::kHknpMotionRecord +
                                                       off::kMotionRecCollidedVel);  // z, x, y
  const f32 vx = v[1], vy = v[2], vz = v[0];
  if (st == kArmed) {
    const f32 sp2 = vx * vx + vy * vy + vz * vz;
    const f64 dx = x - p[0], dy = y - p[1], dz = z - p[2];
    const f32 d2 = static_cast<f32>(dx * dx + dy * dy + dz * dz);
    atomic_max(s.fastest2, sp2);
    atomic_max(s.longest2, d2);
    if (sp2 < kTriggerSpeed * kTriggerSpeed && d2 < static_cast<f32>(kTriggerStep * kTriggerStep))
      return;
    s.start_frame.store(raw_frame());
    int expected = kArmed;
    if (!s.state.compare_exchange_strong(expected, kCapturing))
      return;
    s.n_steps.store(0, std::memory_order_release);
    s.bodies_ok.store(0, std::memory_order_release);
    s.last_step_frame.store(~0u);
  }
  const u32 f = raw_frame() - s.start_frame.load();
  if (f != s.last_step_frame.load()) {
    s.last_step_frame.store(f);
    copy_body(f);
  }
  const int i = s.n_steps.load(std::memory_order_relaxed);
  if (i >= kMaxSteps)
    return;
  Step& out = s.steps[i];
  out.from[0] = p[0], out.from[1] = p[1], out.from[2] = p[2];
  out.to[0] = x, out.to[1] = y, out.to[2] = z;
  out.v[0] = vx, out.v[1] = vy, out.v[2] = vz;
  out.frame = f;
  s.n_steps.store(i + 1, std::memory_order_release);
}

// The cucco's own hknpBody: its first in the first world (the second world's are its sensors).
uptr find_cucco_body(const game::GameEnv& env, uptr actor) noexcept {
  uptr found = 0;
  int shown = 0;
  for (u32 w = 0; w < 2; ++w) {
    const uptr world = game::phive_world_ptr(w);
    const u32 capacity = world ? env.read_or(world, off::kHknpWorldBodyCap) : 0;
    if (!capacity || capacity > kMaxBodies)
      continue;
    const uptr blocks = env.read_ptr(world, off::kHknpWorldBodies);
    const u32 n_blocks = (capacity + off::kHknpBodiesPerBlock - 1) / off::kHknpBodiesPerBlock;
    if (!blocks || !env.mem->is_mapped(blocks, n_blocks * 8u, MemPerm::Read))
      continue;
    for (u32 b = 0; b < n_blocks; ++b) {
      const uptr block = env.read_ptr(blocks + b * 8u);
      if (!block || !env.mem->read_bytes(block, g_block))
        continue;
      for (u32 i = 0; i < off::kHknpBodiesPerBlock && b * off::kHknpBodiesPerBlock + i < capacity; ++i) {
        const u8* body = g_block.data() + i * off::kHknpBodySize;
        const uptr owner = game::load(body, off::kHknpBodyOwner);
        if (!owner || env.read_ptr(env.read_ptr(owner, off::kPhiveBodyActorRef), off::kActorRefActor) != actor)
          continue;
        const Vec3 p = game::load(body, off::kHknpBodyPos);
        if (shown++ < 8)
          platform::log_printf("trail: cucco body %#lx world %u motion %u at (%.3f, %.3f, %.3f)",
                               static_cast<unsigned long>(block + i * off::kHknpBodySize), w,
                               static_cast<unsigned>(game::load(body, off::kHknpBodyMotion)),
                               static_cast<double>(p.x), static_cast<double>(p.y),
                               static_cast<double>(p.z));
        if (w == 0 && !found)
          found = block + i * off::kHknpBodySize;
      }
    }
  }
  if (!found)
    platform::log_printf("trail: cucco %#lx: no body found", static_cast<unsigned long>(actor));
  return found;
}

void set_slot(const game::GameEnv& env, uptr fn) noexcept {
  if (fn == l.slot_now || !l.slot)
    return;
  if (env.mem->write<uptr>(l.slot, fn))
    l.slot_now = fn;
}

uptr find_again(u64 id, std::string_view pack) noexcept {
  if (id)
    return game::actor_find_instance(id);
  if (pack.empty())
    return 0;
  std::array<game::ActorNear, 16> near{};
  const usize n = game::actors_near(15.0f, near);
  for (const game::ActorNear& a : std::span(near).first(n)) {
    FixedString<64> p{};
    if (game::actor_pack_name(a.ptr, p) && p.view() == pack)
      return a.ptr;
  }
  return 0;
}

// Gone ones dropped, or found again after a memfile load.
void keep_own() noexcept {
  const bool loading = memfile_feature().loading(), in_load = loading || l.was_loading;
  for (usize i = 0; i < l.n_own; ++i) {
    Own& o = l.own[i];
    if (o.actor) {
      game::ActorInfo a{};
      if (!game::actor_read(o.actor, a) || a.state >= 7u) {
        if (in_load && (o.id || !o.pack.empty())) {
          o.actor = 0;
          o.rebind = kRebindFrames;
        } else {
          l.own[i--] = l.own[--l.n_own];
        }
      }
    } else if (!loading) {
      const uptr found = find_again(o.id, o.pack.view());
      if (found && drownview_feature().kind(found) == kDrownCucco) {
        o.actor = found;
        o.rebind = 0;
        platform::log_printf("trail: rebound %#lx (id %#lx)", static_cast<unsigned long>(found),
                             static_cast<unsigned long>(o.id));
      } else if (--o.rebind <= 0) {
        l.own[i--] = l.own[--l.n_own];
      }
    }
  }
  l.was_loading = loading;
}

Vec3 to_vec(const f64 p[3]) noexcept {
  return {static_cast<f32>(p[0]), static_cast<f32>(p[1]), static_cast<f32>(p[2])};
}

Vec3 to_vec(const f32 p[3]) noexcept { return {p[0], p[1], p[2]}; }

usize find_contacts(int n, std::span<Contact> out) noexcept {
  usize count = 0;
  for (int i = 0; i < n && count < out.size(); ++i) {
    const Step& st = s.steps[i];
    if (i + 1 >= n || s.steps[i + 1].frame != st.frame)
      continue;
    const Vec3 v1 = to_vec(st.v), v2 = to_vec(s.steps[i + 1].v);
    const Vec3 dv = v2 - v1;
    const f32 len = dv.length();
    if (len < kContactMin)
      continue;
    Contact& c = out[count++];
    c.step = i;
    c.n = {dv.x / len, dv.y / len, dv.z / len};
    c.at = to_vec(st.to);
    c.in = v1.dot(c.n);
    c.out = v2.dot(c.n);
  }
  return count;
}

void log_capture() noexcept {
  const int n = s.n_steps.load(std::memory_order_acquire);
  platform::log_printf("trail: %d substeps over %u frames", n, kTrailFrames);
  for (int i = 0; i < n; ++i) {
    const Step& st = s.steps[i];
    platform::log_printf("trail: F%u (%.3f, %.3f, %.3f) -> (%.3f, %.3f, %.3f) v (%.1f, %.1f, %.1f)",
                         st.frame + 1, st.from[0], st.from[1], st.from[2], st.to[0], st.to[1], st.to[2],
                         static_cast<double>(st.v[0]), static_cast<double>(st.v[1]),
                         static_cast<double>(st.v[2]));
  }
  const u32 ok = s.bodies_ok.load(std::memory_order_acquire);
  for (u32 f = 0; f <= kTrailFrames; ++f)
    if (ok & (1u << f))
      platform::log_printf("trail: F%u cucco body (%.3f, %.3f, %.3f)", f + 1,
                           static_cast<double>(s.cucco_at[f][0]), static_cast<double>(s.cucco_at[f][1]),
                           static_cast<double>(s.cucco_at[f][2]));
  std::array<Contact, kMaxContacts> contacts{};
  const usize nc = find_contacts(n, contacts);
  for (usize i = 0; i < nc; ++i) {
    const Contact& c = contacts[i];
    platform::log_printf("trail: F%u bounce n (%.2f, %.2f, %.2f) at (%.3f, %.3f, %.3f): in %.1f/s, out %.1f/s (%.2f)",
                         s.steps[c.step].frame + 1, static_cast<double>(c.n.x), static_cast<double>(c.n.y),
                         static_cast<double>(c.n.z), static_cast<double>(c.at.x), static_cast<double>(c.at.y),
                         static_cast<double>(c.at.z), static_cast<double>(-c.in), static_cast<double>(c.out),
                         c.in != 0 ? static_cast<double>(c.out / c.in) : 0.0);
  }
}

// The kept capture's cucco is switched on (found again by its InstanceId after a memfile load).
bool capture_shown() noexcept {
  for (usize i = 0; i < l.n_own; ++i)
    if (l.own[i].actor && (l.own[i].actor == l.capture_cucco || (l.capture_id && l.own[i].id == l.capture_id)))
      return true;
  return false;
}

void node_cross(render::Overlay3D& ov, Vec3 p, f32 size) noexcept {
  ov.line({p.x - size, p.y, p.z}, {p.x + size, p.y, p.z}, kNode);
  ov.line({p.x, p.y - size, p.z}, {p.x, p.y + size, p.z}, kNode);
  ov.line({p.x, p.y, p.z - size}, {p.x, p.y, p.z + size}, kNode);
}

}  // namespace

constinit TrailFeature g_trail{};

bool TrailFeature::available() const noexcept { return l.hooked; }

const char* TrailFeature::on_module_init(uptr /*main_base*/) noexcept {
  const auto& env = game::active_env();
  if (!env)
    return nullptr;
  const uptr site = env.main_base + env.build->trail_site;
  const uptr stub = env.main_base + env.build->cave_start + game::kTrailOffset;
  const u32 branch = 0x14000000u | (static_cast<u32>(static_cast<i64>(stub - site) >> 2) & 0x3FFFFFFu);
  const u32 insn = env.mem->read<u32>(site).value_or(0);
  if (insn != branch) {
    platform::log_printf("trail: the patch's trail site isn't patched (%#x): off", insn);
    return nullptr;
  }
  const uptr slot = env.main_base + env.build->trail_slot;
  if (!env.mem->is_mapped(slot, 8, MemPerm::ReadWrite) || env.mem->read<uptr>(slot).value_or(1) != 0) {
    platform::log_printf("trail: the trail slot is unavailable: off");
    return nullptr;
  }
  s.frame_addr = env.main_base + env.build->frame_counter;
  l.slot = slot;
  l.hooked = true;
  platform::log_printf("trail: hook ready");
  return nullptr;
}

bool TrailFeature::own(uptr actor) const noexcept {
  for (usize i = 0; actor && i < l.n_own; ++i)
    if (l.own[i].actor == actor)
      return true;
  return false;
}

void TrailFeature::toggle(uptr actor) noexcept {
  if (!actor)
    return;
  for (usize i = 0; i < l.n_own; ++i)
    if (l.own[i].actor == actor) {
      l.own[i] = l.own[--l.n_own];
      platform::log_printf("trail: %#lx off", static_cast<unsigned long>(actor));
      return;
    }
  if (l.n_own == kOwnMax) {
    for (usize i = 1; i < kOwnMax; ++i)
      l.own[i - 1] = l.own[i];
    --l.n_own;
  }
  Own& e = l.own[l.n_own++];
  e = Own{};
  e.actor = actor;
  e.id = game::actor_instance_id(actor).value_or(0);
  (void)game::actor_pack_name(actor, e.pack);
  platform::log_printf("trail: %#lx on%s", static_cast<unsigned long>(actor),
                       l.hooked ? "" : " (no hook in this game version or patch)");
}

void TrailFeature::on_frame(bool /*menu_open*/) noexcept {
  const auto& env = game::active_env();
  if (!l.hooked || !env)
    return;
  keep_own();
  const u32 frame = env.mem->read<u32>(s.frame_addr).value_or(0);
  const bool ran = frame != l.last_frame;
  l.last_frame = frame;
  int st = s.state.load();
  if (st == kCapturing && l.last_logged != kCapturing) {
    l.capture_cucco = l.armed_cucco;
    l.capture_id = game::actor_instance_id(l.armed_cucco).value_or(0);
    platform::log_printf("trail: pull started (frame %u)", s.start_frame.load());
  }
  l.last_logged = st;
  bool finished = false;
  if (st == kCapturing && frame - s.start_frame.load() >= kTrailFrames) {
    s.state.store(kDone);
    st = kDone;
    finished = true;
    log_capture();
  }
  // The window: a switched-on cucco fading out or hidden, and kGraceFrames after. The drown
  // watches follow one animal: a switched-on cucco when they follow none.
  auto& drown = drownview_feature();
  uptr watched = drown.watched();
  if (!watched && l.n_own && l.own[0].actor) {
    drown.watch(l.own[0].actor);
    watched = drown.watched();
  }
  const f32 back = own(watched) ? drown.cucco_respawn_in(watched) : -1.0f;
  if (back >= 0)
    l.grace = kGraceFrames;
  else if (ran && l.grace > 0)
    --l.grace;
  const bool window = l.grace > 0;
  if (finished)
    l.caught = true;
  else if (!window)
    l.caught = false;
  const int was = st;
  if (st != kCapturing) {
    int want = window && !l.caught ? kArmed : (st == kDone ? kDone : kIdle);
    int expected = st;
    if (!s.state.compare_exchange_strong(expected, want))
      want = expected;
    st = want;
  }
  if (st == kArmed || st == kCapturing) {
    const uptr record = game::cct_motion_record();
    s.armed_motion.store(record ? record - off::kHknpMotionRecord.off : 0);
  }
  if (st == kArmed && was != kArmed) {
    l.armed_cucco = watched;
    s.cucco_body.store(find_cucco_body(env, watched), std::memory_order_release);
    s.n_calls.store(0), s.n_link.store(0), s.fastest2.store(0), s.longest2.store(0), s.other_motion.store(0);
    platform::log_printf("trail: armed (cucco %#lx back in %.0f frames; Link's motion %#lx)",
                         static_cast<unsigned long>(watched), static_cast<double>(back),
                         static_cast<unsigned long>(s.armed_motion.load()));
  } else if (was == kArmed && st != kArmed && s.state.load() != kCapturing) {
    const uptr record_now = game::cct_motion_record();
    platform::log_printf("trail: disarmed (no pull while it came back): %u calls, %u Link's, fastest %.1f/s, "
                         "longest step %.3f m; his motion %#lx (now %#lx), another %#lx",
                         s.n_calls.load(), s.n_link.load(), static_cast<double>(fast_sqrtf(s.fastest2.load())),
                         static_cast<double>(fast_sqrtf(s.longest2.load())),
                         static_cast<unsigned long>(s.armed_motion.load()),
                         static_cast<unsigned long>(record_now ? record_now - off::kHknpMotionRecord.off : 0),
                         static_cast<unsigned long>(s.other_motion.load()));
  }
  set_slot(env, st == kArmed || st == kCapturing ? reinterpret_cast<uptr>(&trail_step) : 0);
}

void TrailFeature::on_overlay(render::Overlay3D& ov) noexcept {
  ov.set_source(render::OverlaySource::Trail);
  const int count = s.n_steps.load(std::memory_order_acquire);
  if (!l.hooked || count <= 0 || !capture_shown())
    return;
  for (int i = 0; i < count; ++i) {
    const Step& st = s.steps[i];
    const Vec3 a = to_vec(st.from), b = to_vec(st.to);
    if (i == 0) {
      node_cross(ov, a, 2 * kNodeSize);
    } else {
      const f64* last = s.steps[i - 1].to;
      const f64 dx = st.from[0] - last[0], dy = st.from[1] - last[1], dz = st.from[2] - last[2];
      if (dx * dx + dy * dy + dz * dz > kJumpMin * kJumpMin) {
        ov.line(to_vec(last), a, kJump);
        node_cross(ov, a, kNodeSize);
      }
    }
    ov.line(a, b, st.frame & 1 ? kOdd : kEven);
    node_cross(ov, b, kNodeSize);
  }
  // The cucco's body at each frame's first substep: a diamond, joined frame to frame.
  const u32 ok = s.bodies_ok.load(std::memory_order_acquire);
  int last = -1;
  for (u32 f = 0; f <= kTrailFrames; ++f) {
    const auto& c = s.cucco_at[f];
    if (!(ok & (1u << f)) || !Vec3{c[0], c[1], c[2]}.bounded(game::kPlausibleCoord))
      continue;
    std::array<Vec3, 6> p{};
    for (int k = 0; k < 6; ++k) {
      std::array<f32, 3> q = c;
      q[k / 2] += k & 1 ? -kTargetR : kTargetR;
      p[k] = {q[0], q[1], q[2]};
    }
    for (int a = 0; a < 6; ++a)
      for (int b = a + 1; b < 6; ++b)
        if (a / 2 != b / 2)
          ov.line(p[a], p[b], kTarget);
    if (last >= 0)
      ov.line(to_vec(s.cucco_at[last].data()), to_vec(c.data()), kTarget);
    last = static_cast<int>(f);
  }
  // Each contact: a disc square to its normal, and a line out of it along the normal.
  std::array<Contact, kMaxContacts> contacts{};
  const usize nc = find_contacts(count, contacts);
  const u32 fill = render::palette::with_alpha(kBounce, kDiscAlpha);
  for (usize i = 0; i < nc; ++i) {
    const Contact& c = contacts[i];
    ov.line(c.at, c.at + c.n * kNormalLen, kBounce);
    const Vec3 up = c.n.y > 0.9f || c.n.y < -0.9f ? Vec3{1, 0, 0} : Vec3{0, 1, 0};
    Vec3 u = c.n.cross(up);
    u = u.normalized();
    const Vec3 w = c.n.cross(u);
    for (int k = 0; k < kDiscSides; ++k) {
      const f32 a0 = static_cast<f32>(k) * (kTwoPi / kDiscSides);
      const f32 a1 = static_cast<f32>(k + 1) * (kTwoPi / kDiscSides);
      const Vec3 e0 = c.at + (u * std::cos(a0) + w * std::sin(a0)) * kDiscR;
      const Vec3 e1 = c.at + (u * std::cos(a1) + w * std::sin(a1)) * kDiscR;
      ov.tri(c.at, e0, e1, fill);
    }
  }
}

}  // namespace gz::features
