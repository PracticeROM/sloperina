#include "features/saves/memfile.hpp"

#include <algorithm>
#include <cmath>

#include "core/math.hpp"
#include "game/actors.hpp"
#include "game/camera.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"

namespace gz::features {

namespace {

constexpr u32 kCameraBegin = 0x450u;
constexpr u32 kCameraTurnOff = 0x7F0u;
constexpr f32 kCameraTurnedDeg = 5.0f;

uptr resolve_camera_component(const game::GameEnv& env) noexcept {
  const uptr comp =
      game::actor_component(*env.mem, game::link_actor(), game::off::kPlayerCameraComponent);
  const usize state_span = game::off::kPlayerCameraState + kCameraBegin + kCameraBytes;
  const usize need = state_span > kCameraCompHead ? state_span : kCameraCompHead;
  if (!comp || !env.mem->is_mapped(comp, need, platform::MemPerm::ReadWrite))
    return 0;
  auto vt = env.mem->read_ptr(comp);
  if (!vt || *vt < env.main_base || (*vt - env.main_base) >= 0x5000000u)
    return 0;
  return comp;
}

uptr resolve_camera_state(const game::GameEnv& env) noexcept {
  const uptr comp = resolve_camera_component(env);
  if (!comp)
    return 0;
  const uptr st = comp + game::off::kPlayerCameraState;
  if (!env.mem->is_mapped(st + kCameraBegin, kCameraBytes, platform::MemPerm::ReadWrite))
    return 0;
  return st;
}

}  // namespace

uptr memfile_handle_actor(platform::IMemory& mem, uptr handle) noexcept {
  if (!mem.is_mapped(handle, 0x14u, platform::MemPerm::Read))
    return 0;
  const i32 gen = mem.read<i32>(handle + 0x10u).value_or(-1);
  if (gen == -1)
    return 0;
  const uptr entry = aptr(mem, handle + 8u);
  if (!entry || !mem.is_mapped(entry, 0x4Cu, platform::MemPerm::Read) ||
      mem.read<u32>(entry + 0x48u).value_or(0) != static_cast<u32>(gen)) {
    return 0;
  }
  return mem.read_ptr(entry + 0x40u).value_or(0);
}

void capture_camera_state(const game::GameEnv& env, MemfileSlot& st) noexcept {
  st.have_camera = false;
  st.have_component = false;
  st.camera_actions = 0;
  if (auto pose = game::CameraSteer::read_pose(); pose.has_value()) {
    st.view[0] = static_cast<f32>(pose->eye[0]);
    st.view[1] = static_cast<f32>(pose->eye[1]);
    st.view[2] = static_cast<f32>(pose->eye[2]);
    st.view[3] = static_cast<f32>(pose->at[0]);
    st.view[4] = static_cast<f32>(pose->at[1]);
    st.view[5] = static_cast<f32>(pose->at[2]);
  }
  if (uptr cs = resolve_camera_state(env)) {
    if (env.mem->read_bytes(cs + kCameraBegin, st.camera))
      st.have_camera = true;
  }
  if (uptr comp = resolve_camera_component(env)) {
    if (env.mem->is_mapped(comp, kCameraCompHead, platform::MemPerm::Read) &&
        env.mem->read_bytes(comp, st.comp_head) &&
        env.mem->is_mapped(comp + kCameraTurnOff, kCameraTurnBytes, platform::MemPerm::Read) &&
        env.mem->read_bytes(comp + kCameraTurnOff, st.comp_turn)) {
      st.have_component = true;
    }
  }
}

void apply_camera_state(const game::GameEnv& env, const MemfileSlot& st) noexcept {
  if (st.have_camera) {
    if (uptr cs = resolve_camera_state(env))
      (void)env.mem->write_bytes(cs + kCameraBegin, st.camera);
  }
  if (st.have_component) {
    if (uptr comp = resolve_camera_component(env)) {
      if (env.mem->is_mapped(comp + kCameraTurnOff, kCameraTurnBytes, platform::MemPerm::ReadWrite))
        (void)env.mem->write_bytes(comp + kCameraTurnOff, st.comp_turn);
    }
  }
  if (env.build->player_camera_snap) {
    if (uptr comp = resolve_camera_component(env))
      game::call_game<void(uptr)>(env.main_base, env.build->player_camera_snap, comp);
  }
}

bool camera_angle_exceeded(const MemfileSlot& st) noexcept {
  auto pose = game::CameraSteer::read_pose();
  if (!pose.has_value())
    return false;
  const f32 sx = st.view[3] - st.view[0];
  const f32 sz = st.view[5] - st.view[2];
  const f32 cx = static_cast<f32>(pose->at[0] - pose->eye[0]);
  const f32 cz = static_cast<f32>(pose->at[2] - pose->eye[2]);
  const f32 sl = fast_sqrtf(sx * sx + sz * sz);
  const f32 cl = fast_sqrtf(cx * cx + cz * cz);
  if (sl < 0.01f || cl < 0.01f)
    return false;
  const f32 dot = std::clamp((sx * cx + sz * cz) / (sl * cl), -1.0f, 1.0f);
  const f32 cos_thresh = std::cos(kCameraTurnedDeg * kDegToRad);
  return dot < cos_thresh;
}

}  // namespace gz::features
