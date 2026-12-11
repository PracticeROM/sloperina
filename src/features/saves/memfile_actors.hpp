#pragma once

#include <string_view>

#include "core/math.hpp"
#include "core/types.hpp"
#include "game/actors.hpp"

namespace gz::features {

// Host-test overrides for the game state and game functions the memfile actor code uses
// (nullptr: read the game / call the game's function).
struct MemfileActorHooks {
  uptr (*link_actor)() noexcept = nullptr;
  bool (*map_loading)() noexcept = nullptr;
  bool (*game_paused)() noexcept = nullptr;
  void (*request_delete)(uptr actor, u32 reason) noexcept = nullptr;
  bool (*force_set_pos)(uptr physics, const f32* pos, const f32* rot, bool immediate) noexcept = nullptr;
  int (*bsa_set_verb)(uptr bsa, const void* req, bool flag) noexcept = nullptr;
  void (*ai_ctrl_update)(uptr ctrl, f32 dt0, f32 dt1) noexcept = nullptr;
  void (*link_set)(void* link, uptr actor, u16 flags) noexcept = nullptr;
  bool (*force_lift)(uptr lifter, void* link, const char* const* key, bool flag) noexcept = nullptr;
  void (*lift_anim)(uptr link_actor, void* link) noexcept = nullptr;
  void (*link_dtor)(void* link) noexcept = nullptr;
  bool (*lifter_drop)(uptr lifter, int reason, f32 s0, f32 s1) noexcept = nullptr;
  bool (*spawn)(std::string_view name, Vec3 pos, f32 yaw, uptr& handle) noexcept = nullptr;
  game::SpawnPollResult (*spawn_poll)(uptr& handle, uptr& actor_out) noexcept = nullptr;
  void (*spawn_cancel)(uptr& handle) noexcept = nullptr;
};

void memfile_set_actor_hooks(const MemfileActorHooks* hooks) noexcept;

}  // namespace gz::features
