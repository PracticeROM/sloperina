#pragma once

#include <optional>

#include "core/math.hpp"
#include "core/types.hpp"
#include "platform/memory.hpp"

namespace gz::game {

struct HealthPair {
  platform::GamePtr<i32> cur{};
  platform::GamePtr<i32> max{};
};

struct LinkFacing {
  f64 fx = 0.0;
  f64 fz = 0.0;
};

// Link's motion and action state. Fields that can't be read stay -1; the has_* flags say whether
// Link, his facing, player component and velocity were found.
struct LinkState {
  bool has_link = false;
  bool has_facing = false;
  bool has_player = false;
  bool has_velocity = false;
  Vec3 velocity{};
  f32 facing = 0.0f;  // degrees, 0 = +z
  i32 hand = -1;      // item in hand
  i32 zr = -1;        // item on ZR (-1 none, 0 Deku Stick, 3 Boomerang...)
  i32 lock = -1;      // 2 with a target, 3 without
  i32 ground = -1;    // 1 on the ground
  i32 action = -1;    // main action id (40 Wait, 1 Walk, 33 Fall...)
  i32 weapon = -1;    // weapon action id (57 Drawn, 58 Sheathed...)
};

uptr link_actor() noexcept;
LinkState read_link_state() noexcept;
std::optional<HealthPair> link_health() noexcept;
std::optional<Vec3> link_drawn_pos() noexcept;
std::optional<LinkFacing> link_facing() noexcept;
platform::GamePtr<i32> link_magic_meter() noexcept;
platform::GamePtr<f32> link_js_height_ptr() noexcept;
u32 frame_counter() noexcept;
// The frame counter, or nullopt without a valid environment/readable counter.
std::optional<u32> frame_counter_opt() noexcept;
// The same, read directly (main's static data, always mapped), touching no shared state: for any
// thread, as the log's stamp.
u32 frame_counter_direct() noexcept;

}  // namespace gz::game
