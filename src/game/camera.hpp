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

// The render camera's view hook (the free camera's, which the actor placer steers too). The render
// camera builds its view matrix in a virtual call (vtable slots 4 and 11, the same function) after
// the game's own camera logic has set eye and look-at; the hooked camera object gets a copy of its
// vtable whose two slots lead here first. While on, each build keeps the game's view as its camera
// just set it, writes the steered eye and look-at and sets up straight, then the game's function
// builds the matrix. Off, the object gets its own vtable back.
class CameraSteer {
 public:
  // Reads the render camera's current double eye/at & float up (of `cam`, a render camera).
  static std::optional<CameraPose> read_pose() noexcept;
  static std::optional<CameraPose> read_pose(uptr cam) noexcept;

  // Gives the render camera our vtable, again if the game made a new one (a map change): false
  // while there is no camera, or when its vtable isn't the one this was made for.
  bool hook() noexcept;
  // Gives the hooked camera its own vtable back, if it's still readable and still ours.
  void unhook() noexcept;
  bool hooked() const noexcept { return hooked_cam_ != 0; }

  // Steering on: the hooked camera's builds take `eye` / `at`.
  void set_on(bool on) noexcept {
    if (on && !on_)
      lean_said_ = false;
    on_ = on;
  }
  bool on() const noexcept { return on_; }
  void set_view(const std::array<f64, 3>& eye, const std::array<f64, 3>& at) noexcept {
    pose_.eye = eye;
    pose_.at = at;
  }
  const CameraPose& pose() const noexcept { return pose_; }

  // Keeps render camera `cam`'s view as the game left it (put back when steering ends).
  void keep_game_view(uptr cam) noexcept;
  // Puts the kept game view back into the hooked camera and builds its matrix (its own camera
  // doesn't while the world is stopped).
  void restore_game_view() noexcept;

  // Once a frame, after the steering: builds the view itself when the game didn't this frame (its
  // camera stopped under frame advance).
  void frame_end() noexcept;

  // Helper: computes look-at target from eye + yaw/pitch (yaw 0 = +z, pitch up positive).
  static std::array<f64, 3> look_at_from_angles(const std::array<f64, 3>& eye, f32 yaw,
                                                f32 pitch) noexcept;

 private:
  static void on_build_matrix(uptr cam, f32* out) noexcept;
  bool still_hooked() const noexcept;

  uptr hooked_cam_ = 0;
  uptr own_vt_ = 0;
  void (*own_matrix_)(uptr, f32*) = nullptr;
  usize matrix_off_ = 0x08;
  u32 matrix_calls_ = 0;
  u32 calls_before_ = 0;
  bool on_ = false;
  bool lean_said_ = false;
  bool vt_said_ = false;
  bool frozen_said_ = false;
  bool game_view_kept_ = false;
  CameraPose game_view_{};
  CameraPose pose_{};
};

CameraSteer& camera_steer() noexcept;

}  // namespace gz::game
