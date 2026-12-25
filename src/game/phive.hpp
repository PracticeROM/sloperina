#pragma once

#include <array>
#include <optional>

#include "core/math.hpp"
#include "core/types.hpp"

namespace gz::game {

struct CctHandles {
  uptr actor = 0;
  uptr property = 0;
  uptr body = 0;
};

struct RaycastHit {
  Vec3 pos{};
  Vec3 normal{};
};

// Direct low-level setter on a resolved CctHandles.
bool cct_force_no_hit(const CctHandles& cct, bool enable) noexcept;

// Moves Link's controller to `position` (each axis within +-100000) and, when `rotation` (a 3x3
// row-major matrix) is given, turns it; then stops his vertical velocity.
bool cct_teleport(Vec3 position, const f32* rotation) noexcept;

// Temporary collision bypass for Link (re-resolves controller every call; fails closed).
bool cct_noclip_begin() noexcept;
bool cct_noclip_move(Vec3 position) noexcept;
void cct_noclip_end() noexcept;
bool cct_noclip_active() noexcept;

// Safe controller operations (with collision enabled).
std::optional<Vec3> cct_velocity(uptr expected_actor) noexcept;
bool cct_set_velocity(uptr expected_actor, Vec3 vel) noexcept;
bool cct_set_vertical_velocity(uptr expected_actor, f32 y) noexcept;
bool cct_reset_vertical_velocity(uptr expected_actor) noexcept;
std::optional<Vec3> cct_body_velocity(uptr body) noexcept;
bool cct_body_add_vertical_velocity(uptr body, f32 dy, Vec3* before = nullptr) noexcept;
std::optional<bool> cct_on_ground(uptr expected_actor) noexcept;
bool cct_clear_fall_distance(uptr expected_actor) noexcept;

// Link's live Havok motion record (hknpMotion + off::kHknpMotionRecord: position doubles, then the motion state).
uptr cct_motion_record() noexcept;

// Havok world traversal helpers (world_idx: 0 = entities, 1 = sensors).
uptr phive_world_ptr(u32 world_idx) noexcept;
uptr phive_hknp_body_at(uptr world, u32 body_idx) noexcept;
uptr phive_hknp_motion_at(uptr world, u32 motion_id) noexcept;

// Shared terrain / LOS raycast service (used by voidmap, guardview, placer).
bool phive_raycast_ready() noexcept;
std::optional<RaycastHit> phive_ground_cast(Vec3 from, Vec3 to) noexcept;

}  // namespace gz::game
