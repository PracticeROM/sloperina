#include "game/phive.hpp"

#include <array>
#include <cstddef>
#include <optional>

#include "core/containers.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

constexpr usize kMaxSavedBodies = 8;
constexpr i32 kPhiveLayerGround = 0x1A;

// The phive raycast hit/collector the game's ground cast fills (0x180 bytes); field names beyond
// pos/normal are descriptive guesses, the values are what the game's own callers set.
struct RaycastHitBuf {
  uptr vt;                       // 0x000
  std::array<u8, 0x1C> pad0;     // 0x008
  Vec3 pos;                      // 0x024
  Vec3 normal;                   // 0x030
  f32 fraction;                  // 0x03C: -1 = no hit yet
  std::array<u8, 0x20> pad1;     // 0x040
  uptr filter;                   // 0x060: -> filter_vt (embedded filter object)
  std::array<u8, 0x28> pad2;     // 0x068
  u32 flag_90;                   // 0x090
  std::array<u8, 0x80> pad3;     // 0x094
  u32 flag_114;                  // 0x114
  std::array<u8, 0x10> pad4;     // 0x118
  uptr filter_vt;                // 0x128
  u32 filter_kind;               // 0x130
  u32 pad5;                      // 0x134
  std::array<u64, 4> masks;      // 0x138
  u64 filter_enable;             // 0x158
  std::array<u8, 0x20> pad6;     // 0x160
};
static_assert(sizeof(RaycastHitBuf) == 0x180 && alignof(RaycastHitBuf) == 8);
static_assert(offsetof(RaycastHitBuf, pos) == 0x24 && offsetof(RaycastHitBuf, normal) == 0x30);
static_assert(offsetof(RaycastHitBuf, fraction) == 0x3C && offsetof(RaycastHitBuf, filter) == 0x60);
static_assert(offsetof(RaycastHitBuf, flag_90) == 0x90 && offsetof(RaycastHitBuf, flag_114) == 0x114);
static_assert(offsetof(RaycastHitBuf, filter_vt) == 0x128 && offsetof(RaycastHitBuf, masks) == 0x138);
static_assert(offsetof(RaycastHitBuf, filter_enable) == 0x158);

constexpr u64 kRayMaskA = 0x003FFFFFull;
constexpr u64 kRayMaskB = 0x07FFFFFFEEFFFFFFull;

struct SavedBody {
  uptr body = 0;
  bool no_hit = false;
};

constinit CctHandles g_owner{};
using BodyList = FixedVec<uptr, kMaxSavedBodies>;

constinit FixedVec<SavedBody, kMaxSavedBodies> g_saved{};
constinit bool g_restore_wait_logged = false;
constinit const CctTestHooks* g_hooks = nullptr;

bool writable(const GameEnv& env, uptr p, usize size) noexcept {
  return p != 0 && (p & 7u) == 0 && env.mem->is_mapped(p, size, platform::MemPerm::ReadWrite);
}

bool same_cct(const CctHandles& a, const CctHandles& b) noexcept {
  return a.actor == b.actor && a.property == b.property && a.body == b.body;
}

// Calls the test hook when installed, else the game function at `off`.
template <typename Arg, typename Hook>
void call_cct(const GameEnv& env, Hook CctTestHooks::* hook, uptr off, uptr handle, Arg arg) noexcept {
  if (g_hooks && g_hooks->*hook)
    (g_hooks->*hook)(handle, arg);
  else
    call_game<void(uptr, Arg)>(env.main_base, off, handle, arg);
}

void do_force_no_hit(const GameEnv& env, uptr body, bool enable) noexcept {
  call_cct(env, &CctTestHooks::force_no_hit, env.build->cct_force_no_hit, body, enable);
}

void do_set_position(const GameEnv& env, uptr prop, const Vec3* pos) noexcept {
  call_cct(env, &CctTestHooks::set_position, env.build->cct_set_position, prop, pos);
}

void do_set_velocity(const GameEnv& env, uptr body, const Vec3* vel) noexcept {
  call_cct(env, &CctTestHooks::set_velocity, env.build->cct_set_velocity, body, vel);
}

// Actor -> components (off::kActorComponents) -> ... -> CCT property, and its body (+0x20), each checked
// against its vtable.
struct CctChain {
  uptr property = 0;
  uptr body = 0;
};

std::optional<CctChain> cct_chain(const GameEnv& env, uptr actor) noexcept {
  const auto prop = env.follow(actor, {off::kActorComponents, 0x50u, 0x20u, 0x10u, 0x08u});
  if (!prop)
    return std::nullopt;
  const auto body = env.follow(*prop, {0x20u});
  if (!body || !env.has_vtable(*prop, env.build->vt_cct_property) ||
      !env.has_vtable(*body, env.build->vt_cct_body)) {
    return std::nullopt;
  }
  return CctChain{*prop, *body};
}

bool resolve_cct(CctHandles& out) noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  const uptr actor = link_actor();
  if (!actor)
    return false;
  const auto chain = cct_chain(env, actor);
  if (!chain)
    return false;
  const uptr prop = chain->property, body = chain->body;
  if (!writable(env, prop, 0x60) || !writable(env, body, 0x320))
    return false;

  // Validate attached-body lists before trusting the controller.
  auto lists = env.ptr(prop).follow(0x58u);
  if (!lists.has_value() || !writable(env, lists->addr(), 0x60))
    return false;
  for (u32 off = 0x10; off <= 0x50; off += 0x10) {
    auto count = lists->read_at<u32>(off);
    if (!count.has_value() || *count > 128u)
      return false;
    if (*count == 0)
      continue;
    auto entries = lists->follow(off + 8u);
    if (!entries.has_value() ||
        !env.mem->is_mapped(entries->addr(), static_cast<usize>(*count) * sizeof(uptr),
                            platform::MemPerm::Read)) {
      return false;
    }
    const usize elem_sz = (off == 0x10) ? 0x320u : 0x38u;
    for (u32 i = 0; i < *count; ++i) {
      auto ep = entries->follow(i * sizeof(uptr));
      if (!ep.has_value() || !writable(env, ep->addr(), elem_sz))
        return false;
    }
  }

  if (auto pending = env.ptr(body).follow(0x60u); pending.has_value()) {
    if (!writable(env, pending->addr(), 0x108))
      return false;
  }

  out = CctHandles{actor, prop, body};
  return true;
}

// resolve_cct, but only for the expected actor.
bool resolve_cct_for(uptr expected_actor, CctHandles& out) noexcept {
  return expected_actor && resolve_cct(out) && out.actor == expected_actor;
}

bool body_no_hit(const GameEnv& env, uptr body) noexcept {
  if (auto pending = env.ptr(body).follow(0x60u); pending.has_value()) {
    auto pflags = pending->read_at<u64>(0x100u);
    if (pflags.has_value() && (*pflags & (1ull << 19)) != 0) {
      auto queued = pending->read_at<u32>(0xF8u);
      return queued.has_value() && (*queued & 1u) != 0;
    }
  }
  auto flags = env.ptr(body).read_at<u64>(0x70u);
  return flags.has_value() && (*flags & (1ull << 11)) != 0;
}

BodyList attached_bodies(const GameEnv& env, uptr prop) noexcept {
  BodyList out;
  auto lists = env.ptr(prop).follow(0x58u);
  if (!lists.has_value())
    return out;
  auto count = lists->read_at<u32>(0x10u);
  auto entries = lists->follow(0x18u);
  if (!count.has_value() || !entries.has_value())
    return out;
  for (u32 i = 0; i < *count && !out.full(); ++i) {
    if (auto b = entries->follow(i * sizeof(uptr)); b.has_value())
      out.push_back(b->addr());
  }
  return out;
}

bool body_switched(const CctHandles& current) noexcept {
  return g_owner.body != 0 && current.actor == g_owner.actor &&
         current.property == g_owner.property && current.body != g_owner.body;
}

void follow_body(const GameEnv& env, const CctHandles& current) noexcept {
  platform::log_printf("levitate: controller body %#lx -> %#lx (another stance), collision bypass follows",
                       static_cast<unsigned long>(g_owner.body),
                       static_cast<unsigned long>(current.body));
  g_owner = current;
  if (!body_no_hit(env, g_owner.body))
    do_force_no_hit(env, g_owner.body, true);
}

}  // namespace

void cct_set_test_hooks(const CctTestHooks* hooks) noexcept { g_hooks = hooks; }

void cct_reset_state_for_test() noexcept {
  g_owner = {};
  g_saved.clear();
  g_restore_wait_logged = false;
}

std::optional<CctHandles> link_cct() noexcept {
  CctHandles out{};
  return resolve_cct(out) ? std::optional{out} : std::nullopt;
}

bool cct_set_position(const CctHandles& cct, Vec3 pos) noexcept {
  const auto& env = active_env();
  if (!cct.property || !env || !pos.bounded(kMaxWorldCoord))
    return false;
  do_set_position(env, cct.property, &pos);
  return true;
}

namespace {

// The controller property's own rotation setter (its vtable slot 0x110), when slot 0xE8 is the
// position setter this build is known by.
using SetRotationFn = void(uptr, const f32*);
SetRotationFn* cct_rotation_setter(const GameEnv& env) noexcept {
  constexpr u32 kVtSetPosition = 0xE8u, kVtSetRotation = 0x110u;
  const uptr vt = env.main_base + env.build->vt_cct_property;
  if (!env.mem->is_mapped(vt + kVtSetPosition, kVtSetRotation - kVtSetPosition + 8u,
                          platform::MemPerm::Read) ||
      env.mem->read_ptr(vt + kVtSetPosition).value_or(0) != env.main_base + env.build->cct_set_position) {
    return nullptr;
  }
  const uptr fn = env.mem->read_ptr(vt + kVtSetRotation).value_or(0);
  return fn > env.main_base && env.in_main_code(fn) ? reinterpret_cast<SetRotationFn*>(fn) : nullptr;
}

}  // namespace

bool cct_teleport(Vec3 position, const f32* rotation) noexcept {
  const auto& env = active_env();
  CctHandles cur{};
  constexpr f32 kLimit = 100000.0f;
  if (!env || !resolve_cct(cur) ||
      !(position.x > -kLimit && position.x < kLimit && position.y > -kLimit && position.y < kLimit &&
        position.z > -kLimit && position.z < kLimit)) {
    return false;
  }
  do_set_position(env, cur.property, &position);
  if (rotation) {
    // After the position: the setter keeps the pending one.
    if (g_hooks && g_hooks->set_rotation)
      g_hooks->set_rotation(cur.property, rotation);
    else if (auto* set_rotation = cct_rotation_setter(env))
      set_rotation(cur.property, rotation);
  }
  (void)cct_reset_vertical_velocity(cur.actor);
  return true;
}

bool cct_set_velocity(const CctHandles& cct, Vec3 vel) noexcept {
  const auto& env = active_env();
  if (!cct.body || !env || !vel.bounded(kMaxVelocity))
    return false;
  do_set_velocity(env, cct.body, &vel);
  return true;
}

bool cct_force_no_hit(const CctHandles& cct, bool enable) noexcept {
  const auto& env = active_env();
  if (!cct.body || !env)
    return false;
  do_force_no_hit(env, cct.body, enable);
  return true;
}

uptr phive_world_ptr(u32 world_idx) noexcept {
  const auto& env = active_env();
  if (!env || world_idx > 1u)
    return 0;
  const u32 slot = 0xC8u + world_idx * static_cast<u32>(sizeof(uptr));
  return env.follow_main(env.build->phive_mgr_ptr, {0, 0, 0xC0u, slot, 0xE0u}).value_or(0);
}

uptr phive_hknp_body_at(uptr world, u32 body_idx) noexcept {
  const auto& env = active_env();
  if (!env || !world)
    return 0;
  auto wp = env.ptr(world);
  auto cap = wp.read_at<u32>(0x130u);
  if (!cap.has_value() || body_idx >= *cap)
    return 0;
  auto block = wp.follow(0x48u).and_then(
      [&](auto blocks) { return blocks.follow((body_idx / 42u) * sizeof(uptr)); });
  if (!block.has_value())
    return 0;
  return block->addr() + static_cast<usize>(body_idx % 42u) * 0xC0u;
}

uptr phive_hknp_motion_at(uptr world, u32 motion_id) noexcept {
  const auto& env = active_env();
  if (!env || !world || motion_id == 0 || motion_id >= 0x7FFFFFFFu)
    return 0;
  auto wp = env.ptr(world);
  auto cap = wp.read_at<u32>(0x798u);
  if (!cap.has_value() || static_cast<i32>(*cap) <= 0 || motion_id >= *cap)
    return 0;
  auto block = wp.follow(0x708u).and_then(
      [&](auto blocks) { return blocks.follow((motion_id >> 6) * sizeof(uptr)); });
  if (!block.has_value())
    return 0;
  return block->addr() + static_cast<usize>(motion_id & 0x3Fu) * 0x80u;
}

uptr cct_motion_record() noexcept {
  const auto& env = active_env();
  if (!env)
    return 0;
  const uptr actor = link_actor();
  if (!actor)
    return 0;

  const auto chain = cct_chain(env, actor);
  if (!chain || (chain->body & 7u) != 0)
    return 0;
  const auto body = env.ptr(chain->body);

  auto flags = body.read_at<u64>(0x70u);
  auto raw_id = env.read_at<u64>(chain->body, {0x78u}, 8u);
  if (!flags.has_value() || !raw_id.has_value() || *raw_id == ~0ull)
    return 0;
  const u32 world_idx = static_cast<u32>((*flags >> 5) & 1u);
  const u32 body_id = static_cast<u32>(*raw_id);
  const u32 body_idx = body_id & 0xFFFFFFu;
  if (body_idx == 0xFFFFFFu)
    return 0;

  const uptr world = phive_world_ptr(world_idx);
  const uptr hknp_body = phive_hknp_body_at(world, body_idx);
  if (!hknp_body || env.ptr(hknp_body).read_at<uptr>(0xB8u).value_or(0) != body.addr())
    return 0;

  auto motion_id = env.ptr(hknp_body).read_at<u32>(0x80u);
  if (!motion_id.has_value())
    return 0;
  const uptr hknp_motion = phive_hknp_motion_at(world, *motion_id);
  if (!hknp_motion || env.ptr(hknp_motion).read_at<u32>(0x60u).value_or(0) != body_id)
    return 0;

  const uptr record = hknp_motion + 0x10u;
  return writable(env, record, 0x48) ? record : 0;
}

std::optional<Vec3> cct_velocity(uptr expected_actor) noexcept {
  const auto& env = active_env();
  CctHandles cur{};
  if (!env || !resolve_cct_for(expected_actor, cur))
    return std::nullopt;
  auto v = env.ptr(cur.body).read_at<Vec3>(0xE0u);
  if (!v.has_value() || !v->bounded(kMaxVelocity))
    return std::nullopt;
  return *v;
}

bool cct_set_velocity(uptr expected_actor, Vec3 vel) noexcept {
  const auto& env = active_env();
  CctHandles cur{};
  if (!env || !vel.bounded(kMaxVelocity) || !resolve_cct_for(expected_actor, cur))
    return false;
  do_set_velocity(env, cur.body, &vel);
  return true;
}

bool cct_set_vertical_velocity(uptr expected_actor, f32 y) noexcept {
  const auto& env = active_env();
  CctHandles cur{};
  if (!env || !is_bounded(y, kMaxVelocity) || !resolve_cct_for(expected_actor, cur))
    return false;
  auto v = env.ptr(cur.body).read_at<Vec3>(0xE0u);
  if (!v.has_value() || !is_bounded(v->x, kMaxVelocity) || !is_bounded(v->z, kMaxVelocity))
    return false;
  v->y = y;
  do_set_velocity(env, cur.body, &*v);
  return true;
}

bool cct_reset_vertical_velocity(uptr expected_actor) noexcept {
  return cct_set_vertical_velocity(expected_actor, 0.0f);
}

std::optional<Vec3> cct_body_velocity(uptr body) noexcept {
  const auto& env = active_env();
  if (!env || !writable(env, body, 0x320))
    return std::nullopt;
  auto vt = env.ptr<uptr>(body).read();
  if (!vt.has_value())
    return std::nullopt;
  const bool ok_vt = (*vt == env.main_base + env.build->vt_cct_body) ||
                     (*vt == env.main_base + env.build->vt_rigid_body);
  if (!ok_vt)
    return std::nullopt;

  if (auto pending = env.ptr(body).follow(0x60u); pending.has_value()) {
    if (!writable(env, pending->addr(), 0x108))
      return std::nullopt;
    auto pflags = pending->read_at<u64>(0x100u);
    if (pflags.has_value() && (*pflags & (1ull << 7)) != 0) {
      auto qv = pending->read_at<Vec3>(0x3Cu);
      if (!qv.has_value() || !qv->bounded(kMaxVelocity))
        return std::nullopt;
      return *qv;
    }
  }
  auto av = env.ptr(body).read_at<Vec3>(0xE0u);
  if (!av.has_value() || !av->bounded(kMaxVelocity))
    return std::nullopt;
  return *av;
}

bool cct_body_add_vertical_velocity(uptr body, f32 dy, Vec3* before) noexcept {
  const auto& env = active_env();
  if (!env || !is_bounded(dy, kMaxVelocity))
    return false;
  auto v = cct_body_velocity(body);
  if (!v.has_value())
    return false;
  if (before)
    *before = *v;
  v->y += dy;
  do_set_velocity(env, body, &*v);
  return true;
}

std::optional<bool> cct_on_ground(uptr expected_actor) noexcept {
  const auto& env = active_env();
  CctHandles cur{};
  if (!env || !resolve_cct_for(expected_actor, cur))
    return std::nullopt;
  auto results = env.ptr(cur.property).follow(0x48u);
  if (!results.has_value())
    return std::nullopt;
  auto slot = results->read_at<u32>(0x58u);
  if (!slot.has_value() || *slot >= 3u)
    return std::nullopt;
  auto state = env.read_at<u32>(results->addr(), {0x40u + *slot * 8u}, 0x10u);
  if (!state.has_value())
    return std::nullopt;
  return *state == 0u;
}

bool cct_clear_fall_distance(uptr expected_actor) noexcept {
  const auto& env = active_env();
  const uptr actor = link_actor();
  if (!expected_actor || !env || actor != expected_actor)
    return false;
  auto comps = env.ptr(actor).follow(off::kActorComponents);
  if (!comps.has_value())
    return false;
  auto player = comps->follow(off::kCompPlayer);
  auto base = comps->follow(off::kCompBase);
  if (!player.has_value() || !base.has_value() || !writable(env, player->addr(), 0x1910) ||
      !writable(env, base->addr(), 0x18A0)) {
    return false;
  }
  if (player->read_at<uptr>(0x18u).value_or(0) != actor ||
      base->read_at<uptr>(0x1340u).value_or(0) != actor) {
    return false;
  }
  auto y = env.ptr(actor).read_at<f32>(0x320u);
  if (!y.has_value() || !is_bounded(*y, kMaxWorldCoord))
    return false;
  (void)player->at_offset<f32>(0x18D4u).write(*y);
  (void)player->at_offset<f32>(0x18E0u).write(*y);
  (void)player->at_offset<f32>(0x190Cu).write(0.0f);
  (void)base->at_offset<f32>(0x1898u).write(*y);
  (void)base->at_offset<f32>(0x189Cu).write(0.0f);
  return true;
}

bool cct_noclip_active() noexcept { return g_owner.body != 0; }

bool cct_noclip_begin() noexcept {
  const auto& env = active_env();
  CctHandles cur{};
  if (!env || !resolve_cct(cur))
    return false;
  if (g_owner.body != 0) {
    if (body_switched(cur))
      follow_body(env, cur);
    return same_cct(g_owner, cur);
  }
  g_saved.clear();
  for (uptr b : attached_bodies(env, cur.property))
    g_saved.push_back(SavedBody{b, body_no_hit(env, b)});
  const bool original = body_no_hit(env, cur.body);
  g_owner = cur;
  g_restore_wait_logged = false;
  if (!original)
    do_force_no_hit(env, g_owner.body, true);
  platform::log_printf("levitate: controller %#lx, body %#lx of %u, collision bypass on (was %d)",
                       static_cast<unsigned long>(g_owner.property),
                       static_cast<unsigned long>(g_owner.body),
                       static_cast<unsigned>(g_saved.size()), original ? 1 : 0);
  return true;
}

bool cct_noclip_move(Vec3 position) noexcept {
  const auto& env = active_env();
  CctHandles cur{};
  if (!env || g_owner.body == 0 || !resolve_cct(cur))
    return false;
  if (body_switched(cur))
    follow_body(env, cur);
  if (!same_cct(g_owner, cur) || !position.bounded(kMaxWorldCoord))
    return false;
  if (!body_no_hit(env, g_owner.body))
    do_force_no_hit(env, g_owner.body, true);
  do_set_position(env, g_owner.property, &position);
  return true;
}

void cct_noclip_end() noexcept {
  if (g_owner.body == 0)
    return;
  const auto& env = active_env();
  CctHandles cur{};
  if (!env || !resolve_cct(cur)) {
    if (!g_restore_wait_logged)
      platform::log_printf("levitate: controller unavailable; collision restore pending");
    g_restore_wait_logged = true;
    return;
  }
  if (cur.actor == g_owner.actor && cur.property == g_owner.property) {
    const BodyList bodies = attached_bodies(env, cur.property);
    usize restored = 0;
    for (int pass = 0; pass < 2; ++pass) {
      for (const SavedBody& saved : g_saved) {
        for (uptr b : bodies) {
          if (b == saved.body && body_no_hit(env, saved.body) != saved.no_hit) {
            do_force_no_hit(env, saved.body, saved.no_hit);
            ++restored;
          }
        }
      }
    }
    platform::log_printf("levitate: collision bypass off, %u bod%s restored",
                         static_cast<unsigned>(restored), restored == 1 ? "y" : "ies");
  } else {
    platform::log_printf("levitate: controller changed/unavailable; skipped stale collision restore");
  }
  g_owner = {};
  g_saved.clear();
}

bool phive_raycast_ready() noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  return env.follow_main(env.build->phive_mgr_ptr, {0, 0, 0x18u, 0x48u}).has_value();
}

std::optional<RaycastHit> phive_ground_cast(Vec3 from, Vec3 to) noexcept {
  const auto& env = active_env();
  if (!env || !phive_raycast_ready())
    return std::nullopt;

  RaycastHitBuf hit{};
  hit.vt = env.main_base + env.build->vt_raycast_hit;
  hit.fraction = -1.0f;
  hit.filter = reinterpret_cast<uptr>(&hit.filter_vt);
  hit.flag_90 = 1u;
  hit.flag_114 = 1u;
  hit.filter_vt = env.main_base + env.build->vt_raycast_filter;
  hit.filter_kind = 3u;
  hit.masks = {kRayMaskA, kRayMaskB, kRayMaskA, kRayMaskB};
  hit.filter_enable = 1u;

  const std::array<f32, 3> f_arr{from.x, from.y, from.z};
  const std::array<f32, 3> t_arr{to.x, to.y, to.z};
  const bool ok = call_game<bool(const f32*, const f32*, void*, const void*, i32, i32)>(
      env.main_base, env.build->phive_raycast, f_arr.data(), t_arr.data(), &hit, nullptr,
      kPhiveLayerGround, 0);
  if (!ok)
    return std::nullopt;

  return RaycastHit{.pos = hit.pos, .normal = hit.normal};
}

}  // namespace gz::game
