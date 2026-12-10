#pragma once

#include <array>
#include <optional>

#include "core/math.hpp"
#include "core/types.hpp"

namespace gz::game {

uptr active_camera() noexcept;
std::optional<Mat44> camera_view_proj() noexcept;

struct CameraPose {
  std::array<f64, 3> eye{};
  std::array<f64, 3> at{};
  Vec3 up{0.0f, 1.0f, 0.0f};
};

// Shared render-camera vtable hook & 6DOF steering state (used by freecam & placer).
class CameraSteer {
 public:
  // Reads the render camera's current double eye/at & float up.
  static std::optional<CameraPose> read_pose() noexcept;

  // Hooks the active render camera's vtable (slots 4 & 11) so it builds its view matrix from `pose_`.
  bool attach(const CameraPose& initial) noexcept;

  // Restores the original vtable (and rebuilds the saved game view if world is frozen).
  void detach() noexcept;

  bool attached() const noexcept { return hooked_cam_ != 0; }
  void set_pose(const CameraPose& pose) noexcept { pose_ = pose; }
  const CameraPose& pose() const noexcept { return pose_; }

  // Forces a matrix rebuild on the current frame if the game didn't call the vtable slot (frozen world).
  void tick_frozen() noexcept;

  // Helper: computes look-at target from eye + yaw/pitch (yaw 0 = +z, pitch up positive).
  static std::array<f64, 3> look_at_from_angles(const std::array<f64, 3>& eye, f32 yaw,
                                                f32 pitch) noexcept;

 private:
  static void on_build_matrix(uptr cam, f32* out) noexcept;

  uptr hooked_cam_ = 0;
  uptr own_vt_ = 0;
  void (*own_matrix_)(uptr, f32*) = nullptr;
  usize matrix_off_ = 0x08;
  u32 matrix_calls_ = 0;
  u32 last_tick_calls_ = 0;
  bool game_view_kept_ = false;
  CameraPose game_view_{};
  CameraPose pose_{};
};

CameraSteer& camera_steer() noexcept;

}  // namespace gz::game
