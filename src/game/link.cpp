#include "game/link.hpp"

#include <cmath>

#include "game/actors.hpp"
#include "game/offsets.hpp"

#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

constexpr u32 kActorStatePtr = 0x8;
constexpr u32 kStateParamsPtr = 0x6A0;
constexpr u32 kParamsHealthCur = 0x1C10;
constexpr u32 kParamsHealthMax = 0x1C18;
constexpr u32 kParamValue = 0x8;
constexpr u32 kDispPosition = 0x29C;
constexpr u32 kActorFacingXOff = 0x330;
constexpr u32 kPlayerActor = 0x18;
constexpr u32 kPlayerMagicObj = 0x1B78;
constexpr u32 kMagicObjHashes = 0x38;
constexpr u32 kMagicObjValue = 0x44;
constexpr u32 kMagicObjSize = 0x48;

uptr link_player_component_for(const GameEnv& env, uptr actor_addr) noexcept {
  if (!actor_addr || !env)
    return 0;
  const auto player = env.follow(actor_addr, {off::kActorComponents, off::kCompPlayer});
  if (!player || (*player & 7u) != 0 || env.read_ptr(*player + kPlayerActor) != actor_addr)
    return 0;
  return *player;
}

uptr link_player_component() noexcept {
  const auto& env = active_env();
  return link_player_component_for(env, link_actor());
}

std::optional<LinkFacing> actor_facing(const GameEnv& env, uptr actor_addr) noexcept {
  if (!actor_addr || !env)
    return std::nullopt;
  auto actor = env.ptr(actor_addr);
  auto fz = actor.read_at<f32>(off::kActorRot);
  auto fx = actor.read_at<f32>(kActorFacingXOff);
  if (!fz.has_value() || !fx.has_value())
    return std::nullopt;
  return LinkFacing{static_cast<f64>(*fx), static_cast<f64>(*fz)};
}

}  // namespace

uptr link_actor() noexcept {
  const auto& env = active_env();
  if (!env)
    return 0;
  const uptr expected_vt = env.main_base + env.build->vt_linkobj;

  for (const auto& lp : env.build->link_paths) {
    if (!lp.global)
      break;
    const auto actor = env.follow_main(lp.global, {0, lp.member});
    if (actor && env.read_ptr(*actor) == expected_vt)
      return *actor;
  }
  return 0;
}

std::optional<HealthPair> link_health() noexcept {
  const auto& env = active_env();
  const uptr actor_addr = link_actor();
  if (!actor_addr || !env)
    return std::nullopt;
  const uptr expected_vt = env.main_base + env.build->vt_param;

  const auto params = env.follow(actor_addr, {kActorStatePtr, kStateParamsPtr});
  if (!params)
    return std::nullopt;
  const auto cur = env.follow(*params, {kParamsHealthCur});
  const auto max = env.follow(*params, {kParamsHealthMax});
  if (!cur || !max || env.read_ptr(*cur) != expected_vt || env.read_ptr(*max) != expected_vt)
    return std::nullopt;
  return HealthPair{env.ptr<i32>(*cur + kParamValue), env.ptr<i32>(*max + kParamValue)};
}

std::optional<Vec3> link_drawn_pos() noexcept {
  const auto& env = active_env();
  if (!env)
    return std::nullopt;
  const auto disp = env.follow_main(env.build->disp_ptr, {0, 0});
  return disp ? env.read_opt<Vec3>(*disp + kDispPosition) : std::nullopt;
}

std::optional<LinkFacing> link_facing() noexcept {
  const auto& env = active_env();
  return actor_facing(env, link_actor());
}

platform::GamePtr<i32> link_magic_meter() noexcept {
  const auto& env = active_env();
  const uptr player = link_player_component();
  if (!player || !env)
    return {};

  const uptr obj = player + kPlayerMagicObj;
  if (!env.mem->is_mapped(obj, kMagicObjSize, platform::MemPerm::ReadWrite))
    return {};
  const u64 expected_hashes = (static_cast<u64>(field::kMagicCap) << 32) | field::kMagic;
  auto hashes = env.ptr(obj).read_at<u64>(kMagicObjHashes);
  if (!hashes.has_value() || *hashes != expected_hashes)
    return {};
  return env.ptr<i32>(obj + kMagicObjValue);
}

platform::GamePtr<f32> link_js_height_ptr() noexcept {
  const auto& env = active_env();
  const uptr player = link_player_component();
  if (!player || !env)
    return {};
  const uptr addr = player + off::kPlayerJsHeight;
  if (!env.mem->is_mapped(addr, sizeof(f32), platform::MemPerm::Read))
    return {};
  return env.ptr<f32>(addr);
}

LinkState read_link_state() noexcept {
  LinkState s{};
  const auto& env = active_env();
  const uptr actor_addr = link_actor();
  if (!actor_addr || !env)
    return s;
  s.has_link = true;
  if (const auto f = actor_facing(env, actor_addr); f.has_value()) {
    s.has_facing = true;
    s.facing = std::atan2(static_cast<f32>(f->fx), static_cast<f32>(f->fz)) * kRadToDeg;
    if (s.facing < 0.0f)
      s.facing += 360.0f;
  }
  if (auto v = env.ptr(actor_addr).read_at<Vec3>(off::kLinkVelocity); v.has_value()) {
    s.has_velocity = true;
    s.velocity = *v;
  }
  const uptr player = link_player_component_for(env, actor_addr);
  if (!player)
    return s;
  s.has_player = true;
  auto p = env.ptr(player);
  auto read_i32 = [](auto ptr, u32 offset) noexcept {
    return ptr.template read_at<u32>(offset)
        .transform([](u32 v) { return static_cast<i32>(v); })
        .value_or(-1);
  };
  s.zr = read_i32(p, off::kPlayerZrItem);
  s.hand = read_i32(p, off::kPlayerHeldKind);
  s.lock = read_i32(p, off::kPlayerLockState);
  s.ground = read_i32(p, off::kPlayerOnGround);
  if (s.ground != -1)
    s.ground &= 1;
  const auto actions = env.follow(actor_addr, {off::kActorComponents, off::kCompActions});
  if (!actions)
    return s;
  if (const auto main = env.follow(*actions, {off::kActionMainSlot}))
    s.action = read_i32(env.ptr(*main), off::kActionId);
  if (const auto weapon = env.follow(*actions, {off::kActionWeaponSlot}))
    s.weapon = read_i32(env.ptr(*weapon), off::kActionId);
  return s;
}

std::optional<u32> frame_counter_opt() noexcept {
  const auto& env = active_env();
  if (!env)
    return std::nullopt;
  return to_optional(env.main_ptr<u32>(env.build->frame_counter).read());
}

u32 frame_counter() noexcept { return frame_counter_opt().value_or(0u); }

u32 frame_counter_direct() noexcept {
  const auto& env = active_env();
  if (!env)
    return 0;
  return *reinterpret_cast<const volatile u32*>(env.main_base + env.build->frame_counter);
}

}  // namespace gz::game
