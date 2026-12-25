#include "game/link.hpp"

#include <cmath>

#include "game/actors.hpp"
#include "game/offsets.hpp"

#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

uptr link_player_component() noexcept {
  const auto& env = active_env();
  const uptr actor_addr = link_actor();
  if (!actor_addr || !env)
    return 0;

  const auto player = env.follow(actor_addr, {off::kActorComponents, off::kCompPlayer});
  if (!player || (*player & 7u) != 0 || env.read_ptr(*player, off::kComponentActor) != actor_addr)
    return 0;
  return *player;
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

  const auto params = env.follow(actor_addr, {off::kActorStatus, off::kStatusLife});
  if (!params)
    return std::nullopt;
  const uptr cur = env.read_ptr(*params, off::kLifeCurrent);
  const uptr max = env.read_ptr(*params, off::kLifeMax);
  if (!cur || !max || env.read_ptr(cur) != expected_vt || env.read_ptr(max) != expected_vt)
    return std::nullopt;
  return HealthPair{env.ptr(cur, off::kParamValue), env.ptr(max, off::kParamValue)};
}

std::optional<Vec3> link_drawn_pos() noexcept {
  const auto& env = active_env();
  if (!env)
    return std::nullopt;
  const auto disp = env.follow_main(env.build->disp_ptr, {0, 0});
  return disp ? env.read_opt(*disp, off::kDispPosition) : std::nullopt;
}

std::optional<LinkFacing> link_facing() noexcept {
  const auto& env = active_env();
  const uptr actor_addr = link_actor();
  if (!actor_addr || !env)
    return std::nullopt;
  auto fz = env.read_opt<f32>(actor_addr + off::kActorRot);
  auto fx = env.read_opt(actor_addr, off::kActorFacingX);
  if (!fz.has_value() || !fx.has_value())
    return std::nullopt;
  return LinkFacing{static_cast<f64>(*fx), static_cast<f64>(*fz)};
}

platform::GamePtr<i32> link_magic_meter() noexcept {
  const auto& env = active_env();
  const uptr player = link_player_component();
  if (!player || !env)
    return {};

  const uptr obj = player + off::kPlayerMagic;
  if (!env.mem->is_mapped(obj, off::kMagicSize, platform::MemPerm::ReadWrite))
    return {};
  const u64 expected_hashes = (static_cast<u64>(field::kMagicCap) << 32) | field::kMagic;
  auto hashes = env.read_opt(obj, off::kMagicHashes);
  if (!hashes.has_value() || *hashes != expected_hashes)
    return {};
  return env.ptr(obj, off::kMagicValue);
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
  if (auto f = link_facing(); f.has_value()) {
    s.facing = std::atan2(static_cast<f32>(f->fx), static_cast<f32>(f->fz)) * kRadToDeg;
    if (s.facing < 0.0f)
      s.facing += 360.0f;
  }
  const auto& env = active_env();
  const uptr actor_addr = link_actor();
  if (!actor_addr || !env)
    return s;
  if (auto v = env.read_opt(actor_addr, off::kLinkVelocity); v.has_value()) {
    s.has_velocity = true;
    s.velocity = *v;
  }
  const uptr player = link_player_component();
  if (!player)
    return s;
  s.zr = env.read_or(player, off::kPlayerZrItem, -1);
  s.hand = env.read_or(player, off::kPlayerHeldKind, -1);
  s.lock = env.read_or(player, off::kPlayerLockState, -1);
  s.ground = env.read_opt(player, off::kPlayerOnGround)
                 .transform([](u32 v) { return static_cast<i32>(v & 1u); })
                 .value_or(-1);
  const auto actions = env.follow(actor_addr, {off::kActorComponents, off::kCompBsa});
  if (!actions)
    return s;
  if (const auto main = env.follow(*actions, {off::kBsaActionSlots}))
    s.action = env.read_or(*main, off::kActionId, -1);
  if (const auto weapon = env.follow(*actions, {off::kBsaActionSlots[1]}))
    s.weapon = env.read_or(*weapon, off::kActionId, -1);
  return s;
}

u32 frame_counter() noexcept {
  const auto& env = active_env();
  if (!env)
    return 0;
  return env.main_ptr<u32>(env.build->frame_counter).read().value_or(0u);
}

u32 frame_counter_direct() noexcept {
  const auto& env = active_env();
  if (!env)
    return 0;
  return *reinterpret_cast<const volatile u32*>(env.main_base + env.build->frame_counter);
}

}  // namespace gz::game
