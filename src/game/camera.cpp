#include "core/binary.hpp"
#include "game/camera.hpp"

#include <array>

#include "game/env.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

constexpr u32 kCameraManagerCamera = 0x68;
constexpr u32 kCameraEyeFOff = 0x38;
constexpr u32 kCameraAtFOff = 0x44;
constexpr u32 kCameraUpFOff = 0x50;
constexpr u32 kCameraEyeDOff = 0x60;
constexpr u32 kCameraAtDOff = 0x78;
constexpr u32 kCameraSpan = 0x90;
constexpr u32 kCameraNearOff = 0x128;
constexpr u32 kCameraFarOff = 0x12C;
constexpr u32 kCameraFovYOff = 0x130;
constexpr u32 kCameraAspectOff = 0x140;
constexpr f32 kDefaultNear = 0.1f;
constexpr f32 kDefaultFar = 25000.0f;

constexpr usize kVtMatrixA = 4;
constexpr usize kVtMatrixB = 11;
constexpr usize kVtBefore = 2;
constexpr usize kVtCopy = 40;

constinit CameraSteer g_camera_steer{};
constinit std::array<uptr, kVtBefore + kVtCopy> g_fake_vt{};

void write_pose_to_cam(uptr cam, const CameraPose& p) noexcept {
  const auto& env = active_env();
  if (!env)
    return;
  auto cp = env.ptr(cam);
  (void)cp.at_offset<std::array<f64, 3>>(kCameraEyeDOff).write(p.eye);
  (void)cp.at_offset<std::array<f64, 3>>(kCameraAtDOff).write(p.at);
  const auto to_f32 = [](const std::array<f64, 3>& v) noexcept {
    return Vec3{static_cast<f32>(v[0]), static_cast<f32>(v[1]), static_cast<f32>(v[2])};
  };
  (void)cp.at_offset<Vec3>(kCameraEyeFOff).write(to_f32(p.eye));
  (void)cp.at_offset<Vec3>(kCameraAtFOff).write(to_f32(p.at));
  (void)cp.at_offset<Vec3>(kCameraUpFOff).write(p.up);
}

}  // namespace

uptr active_camera() noexcept {
  const auto& env = active_env();
  if (!env || !env.build->camera_ptr)
    return 0;
  return env.follow_main(env.build->camera_ptr, {0, kCameraManagerCamera}).value_or(0);
}

std::optional<Mat44> camera_view_proj() noexcept {
  const auto& env = active_env();
  const uptr cam = active_camera();
  if (!cam || !env)
    return std::nullopt;
  if (!env.mem->is_mapped(cam + kCameraEyeFOff, kCameraAspectOff - kCameraEyeFOff + 4u,
                          platform::MemPerm::Read)) {
    return std::nullopt;
  }
  auto cp = env.ptr(cam);
  auto pos = cp.read_at<Vec3>(kCameraEyeFOff);
  auto look = cp.read_at<Vec3>(kCameraAtFOff);
  auto fov = cp.read_at<f32>(kCameraFovYOff);
  auto aspect = cp.read_at<f32>(kCameraAspectOff);
  if (!pos.has_value() || !look.has_value() || !fov.has_value() || !aspect.has_value())
    return std::nullopt;
  if (!(*fov > 0.1f && *fov < 3.0f) || !(*aspect > 0.5f && *aspect < 4.0f))
    return std::nullopt;

  const Vec3 df = *look - *pos;
  const f32 flen = df.length();
  if (flen < 1e-4f)
    return std::nullopt;
  const Vec3 fwd{df.x / flen, df.y / flen, df.z / flen};

  // right = normalize(forward x world_up)
  const f32 rlen = fwd.length_xz();
  if (rlen < 1e-4f)
    return std::nullopt;
  const Vec3 right{-fwd.z / rlen, 0.0f, fwd.x / rlen};
  // up = right x forward
  const Vec3 up = right.cross(fwd);

  const f32 tan_y = tanf(*fov * 0.5f);
  const f32 tan_x = tan_y * (*aspect);
  if (!(tan_x > 1e-4f) || !(tan_y > 1e-4f))
    return std::nullopt;

  const f32 near_raw = cp.read_at<f32>(kCameraNearOff).value_or(kDefaultNear);
  const f32 far_raw = cp.read_at<f32>(kCameraFarOff).value_or(kDefaultFar);
  const bool sane =
      near_raw > 0.001f && near_raw < 10.0f && far_raw > near_raw * 10.0f && far_raw < 1e7f;
  const f32 near_p = sane ? near_raw : kDefaultNear;
  const f32 far_p = sane ? far_raw : kDefaultFar;
  const f32 span = far_p / (far_p - near_p);

  const Vec3 r = right * (1.0f / tan_x);
  const Vec3 u = up * (1.0f / tan_y);
  const f32 dot_f = fwd.dot(*pos);

  Mat44 vp{};
  const auto set_row = [&vp](usize row, Vec3 v, f32 w) noexcept {
    vp.m[row][0] = v.x;
    vp.m[row][1] = v.y;
    vp.m[row][2] = v.z;
    vp.m[row][3] = w;
  };
  set_row(0, r, -r.dot(*pos));
  set_row(1, u, -u.dot(*pos));
  set_row(2, fwd * span, -span * (dot_f + near_p));
  set_row(3, fwd, -dot_f);
  return vp;
}

CameraSteer& camera_steer() noexcept { return g_camera_steer; }

std::optional<CameraPose> CameraSteer::read_pose() noexcept { return read_pose(active_camera()); }

std::optional<CameraPose> CameraSteer::read_pose(uptr cam) noexcept {
  const auto& env = active_env();
  if (!cam || !env)
    return std::nullopt;
  auto cp = env.ptr(cam);
  auto eye = cp.read_at<std::array<f64, 3>>(kCameraEyeDOff);
  auto at = cp.read_at<std::array<f64, 3>>(kCameraAtDOff);
  auto up = cp.read_at<Vec3>(kCameraUpFOff);
  if (!eye.has_value() || !at.has_value() || !up.has_value())
    return std::nullopt;
  return CameraPose{*eye, *at, *up};
}

std::array<f64, 3> CameraSteer::look_at_from_angles(const std::array<f64, 3>& eye, f32 yaw,
                                                    f32 pitch) noexcept {
  const f64 cp = cosf(pitch);
  return {
      eye[0] + static_cast<f64>(sinf(yaw)) * cp,
      eye[1] + static_cast<f64>(sinf(pitch)),
      eye[2] + static_cast<f64>(cosf(yaw)) * cp,
  };
}

bool CameraSteer::still_hooked() const noexcept {
  const auto& env = active_env();
  const uptr fake_vt_addr = reinterpret_cast<uptr>(&g_fake_vt[kVtBefore]);
  return hooked_cam_ && env && hooked_cam_ == active_camera() &&
         env.mem->read_ptr(hooked_cam_).value_or(0) == fake_vt_addr;
}

void CameraSteer::on_build_matrix(uptr cam, f32* out) noexcept {
  auto& self = g_camera_steer;
  if (cam == self.hooked_cam_) {
    ++self.matrix_calls_;
    const auto out_addr = reinterpret_cast<uptr>(out);
    if (out_addr >= cam && out_addr - cam < 0x400u)
      self.matrix_off_ = out_addr - cam;
  }
  if (self.on_ && cam == self.hooked_cam_) {
    self.keep_game_view(cam);  // as the game's camera just set it
    auto* up = reinterpret_cast<f32*>(cam + kCameraUpFOff);
    if (!self.lean_said_ && up[0] * up[0] + up[2] * up[2] > 0.0001f) {
      self.lean_said_ = true;
      platform::log_printf("freecam: the game's up leans (%.3f %.3f %.3f): set straight while on",
                           static_cast<double>(up[0]), static_cast<double>(up[1]),
                           static_cast<double>(up[2]));
    }
    CameraPose p = self.pose_;
    p.up = {0.0f, 1.0f, 0.0f};
    write_pose_to_cam(cam, p);
  }
  if (self.own_matrix_)
    self.own_matrix_(cam, out);
}

void CameraSteer::keep_game_view(uptr cam) noexcept {
  if (const auto cur = read_pose(cam)) {
    game_view_ = *cur;
    game_view_kept_ = true;
  }
}

bool CameraSteer::hook() noexcept {
  const auto& env = active_env();
  const uptr cam = active_camera();
  if (!env || !cam || (cam & 7u) != 0 ||
      !env.mem->is_mapped(cam, kCameraSpan, platform::MemPerm::Read)) {
    return false;
  }
  const uptr fake_vt_addr = reinterpret_cast<uptr>(&g_fake_vt[kVtBefore]);
  const uptr vt = env.mem->read_ptr(cam).value_or(0);
  if (cam == hooked_cam_ && vt == fake_vt_addr)
    return true;
  unhook();
  const auto in_main = [&](uptr a) noexcept {
    return a >= env.main_base && a - env.main_base < 0x5000000u;
  };
  const uptr vt_start = vt - kVtBefore * sizeof(uptr);
  if (!in_main(vt) || (vt_start & 7u) != 0 ||
      !env.mem->is_mapped(vt_start, sizeof(g_fake_vt), platform::MemPerm::Read)) {
    return false;
  }
  const uptr matrix = env.mem->read_ptr(vt + kVtMatrixA * sizeof(uptr)).value_or(0);
  if (!in_main(matrix) || env.mem->read_ptr(vt + kVtMatrixB * sizeof(uptr)).value_or(0) != matrix) {
    if (!vt_said_)
      platform::log_printf("freecam: the render camera's vtable main+%#lx isn't the one expected",
                           static_cast<unsigned long>(vt - env.main_base));
    vt_said_ = true;
    return false;
  }
  if (!env.mem->read_bytes(vt_start, bytes_of(g_fake_vt)).has_value())
    return false;
  g_fake_vt[kVtBefore + kVtMatrixA] = reinterpret_cast<uptr>(&CameraSteer::on_build_matrix);
  g_fake_vt[kVtBefore + kVtMatrixB] = reinterpret_cast<uptr>(&CameraSteer::on_build_matrix);
  own_vt_ = vt;
  own_matrix_ = reinterpret_cast<void (*)(uptr, f32*)>(matrix);
  if (!env.ptr<uptr>(cam).write(fake_vt_addr).has_value())
    return false;
  hooked_cam_ = cam;
  platform::log_printf("freecam: render camera %#lx hooked (vtable main+%#lx)",
                       static_cast<unsigned long>(cam),
                       static_cast<unsigned long>(vt - env.main_base));
  return true;
}

void CameraSteer::unhook() noexcept {
  const auto& env = active_env();
  const uptr fake_vt_addr = reinterpret_cast<uptr>(&g_fake_vt[kVtBefore]);
  if (hooked_cam_ && env && (hooked_cam_ & 7u) == 0 &&
      env.mem->is_mapped(hooked_cam_, 8, platform::MemPerm::ReadWrite) &&
      env.mem->read_ptr(hooked_cam_).value_or(0) == fake_vt_addr) {
    (void)env.ptr<uptr>(hooked_cam_).write(own_vt_);
  }
  hooked_cam_ = 0;
}

// Only into the camera still hooked and still the game's render camera: after a map change the
// old object may be gone.
void CameraSteer::restore_game_view() noexcept {
  const auto& env = active_env();
  if (game_view_kept_ && own_matrix_ && still_hooked() &&
      env.mem->is_mapped(hooked_cam_ + matrix_off_, 48, platform::MemPerm::ReadWrite)) {
    write_pose_to_cam(hooked_cam_, game_view_);
    own_matrix_(hooked_cam_, reinterpret_cast<f32*>(hooked_cam_ + matrix_off_));
  }
  game_view_kept_ = false;
}

void CameraSteer::frame_end() noexcept {
  const bool built = matrix_calls_ != calls_before_;
  calls_before_ = matrix_calls_;
  const auto& env = active_env();
  if (built || !on_ || !own_matrix_ || !still_hooked() ||
      !env.mem->is_mapped(hooked_cam_ + matrix_off_, 48, platform::MemPerm::ReadWrite)) {
    return;
  }
  if (!frozen_said_) {
    frozen_said_ = true;
    platform::log_printf(
        "freecam: the game didn't build its view this frame (its camera stopped): built at cam+%#lx",
        static_cast<unsigned long>(matrix_off_));
  }
  CameraPose p = pose_;
  p.up = {0.0f, 1.0f, 0.0f};
  write_pose_to_cam(hooked_cam_, p);
  own_matrix_(hooked_cam_, reinterpret_cast<f32*>(hooked_cam_ + matrix_off_));
}

}  // namespace gz::game
