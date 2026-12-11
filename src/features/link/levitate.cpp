#include "features/link/levitate.hpp"

#include <array>
#include <bit>
#include <cmath>
#include <cstring>

#include "app/binds.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "features/debug/freecam.hpp"
#include "features/debug/placer.hpp"
#include "features/link/cheats.hpp"
#include "features/views/airwall_geom.hpp"
#include "game/camera.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/phive.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "platform/time.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr usize kRecordPosSize = 24;
constexpr usize kMotionSize = 48;
constexpr usize kMotionWords = 12;
constexpr usize kRecordSize = kRecordPosSize + kMotionSize;
constexpr u32 kRecordRequestedVel = 0x24;  // (z, x, y) floats
constexpr u32 kRecordTurn = 0x34;
constexpr u32 kRecordCollidedVel = 0x3C;

constexpr f64 kFollowTolerance = 3.0;
constexpr f64 kRiseRamp = 0.35;
constexpr f64 kMoveRamp = 0.15;
constexpr f64 kPushbackMin = 0.01;
constexpr f64 kWallMemory = 0.15;
constexpr f64 kSteadyTime = 0.1;
constexpr f64 kSameWayMin = 0.7;
constexpr i32 kFrozenFrames = 3;
constexpr f64 kFrozenAfter = 0.3;
constexpr f64 kStillSpeed = 0.05;
constexpr f64 kTinyVelocity = 0.01;
constexpr f64 kSpeedMaxStepSq = 4.0;
constexpr f64 kRunSpeed = 4.4;
constexpr f64 kHeldBack = 0.3;
constexpr f64 kHeldBackTime = 0.2;
constexpr f64 kFreeAgain = 0.8;
constexpr f64 kMaxDt = 0.1;
constexpr f64 kStickDead = 7849.0;
constexpr f64 kStickMax = 32767.0;
constexpr u32 kMapChangeFrames = 600;
constexpr f32 kExitMargin = 0.5f;
constexpr f32 kExitBodyUp = 0.8f;
constexpr i32 kSpeedSettingMax = 50;  // units per second
constexpr i32 kFloatTraceFrames = 40;  // frames of each float that are logged
constexpr i32 kSpeedTraceFrames = 12;  // frames of 2x speed that are logged (once)
constexpr i32 kWallsTraceFrames = 24;  // frames of walking through a wall that are logged (each time)

constexpr u32 kFloatExpMask = 0x7F800000u;
constexpr f32 kMotionFloatMax = 10000.0f;

// Motion state captured from Link mid-run.
constexpr u8 kCapturedMotion[kMotionSize] = {
    0x00, 0x00, 0x00, 0x00, 0x25, 0x67, 0x15, 0x41, 0x00, 0x00, 0x00, 0x00,
    0xce, 0xcf, 0x8d, 0x40, 0xfb, 0xf9, 0x9f, 0x3e, 0x26, 0x3c, 0xa1, 0xbf,
    0x00, 0x00, 0x00, 0x00, 0x24, 0x67, 0x15, 0x41, 0x00, 0x00, 0x00, 0x00,
    0xcc, 0xcf, 0x8d, 0x40, 0xfc, 0xf9, 0x9f, 0x3e, 0x24, 0x3c, 0xa1, 0xbf,
};

constexpr f64 approach(f64 v, f64 target, f64 step) noexcept {
  if (v < target)
    return v + step < target ? v + step : target;
  return v - step > target ? v - step : target;
}

bool same_way(f64 ax, f64 az, f64 bx, f64 bz) noexcept {
  const f64 lengths =
      static_cast<f64>(hypotf(static_cast<f32>(ax), static_cast<f32>(az))) *
      static_cast<f64>(hypotf(static_cast<f32>(bx), static_cast<f32>(bz)));
  return lengths > 0.0 && (ax * bx + az * bz) / lengths > kSameWayMin;
}

bool plausible_motion(uptr motion_addr) noexcept {
  for (usize i = 0; i < kMotionWords; ++i) {
    const u32 word = reinterpret_cast<const volatile u32*>(motion_addr)[i];
    if (word == 0)
      continue;
    const f32 value = std::bit_cast<f32>(word);
    if (!(value == value) || value > kMotionFloatMax || value < -kMotionFloatMax ||
        (word & kFloatExpMask) == 0) {
      return false;
    }
  }
  return true;
}

// The live game's operations (LevitateTestOps' default).
std::optional<Vec2> live_camera_forward() noexcept {
  const auto pose = game::CameraSteer::read_pose();
  if (!pose.has_value())
    return std::nullopt;
  const f64 dx = pose->at[0] - pose->eye[0];
  const f64 dz = pose->at[2] - pose->eye[2];
  const f64 len = static_cast<f64>(hypotf(static_cast<f32>(dx), static_cast<f32>(dz)));
  if (len < 1e-3)
    return std::nullopt;
  return Vec2{static_cast<f32>(dx / len), static_cast<f32>(dz / len)};
}

}  // namespace

constinit const LevitateTestOps kLiveLevitateOps = {
    .cct_motion_record = game::cct_motion_record,
    .cct_noclip_begin = game::cct_noclip_begin,
    .cct_noclip_active = game::cct_noclip_active,
    .cct_noclip_move = game::cct_noclip_move,
    .cct_noclip_end = game::cct_noclip_end,
    .cct_reset_vertical_velocity = game::cct_reset_vertical_velocity,
    .cct_clear_fall_distance = game::cct_clear_fall_distance,
    .cct_on_ground = game::cct_on_ground,
    .link_actor = game::link_actor,
    .link_drawn_pos = game::link_drawn_pos,
    .link_facing = []() noexcept {
      return game::link_facing().transform([](const game::LinkFacing& f) {
        return Vec2{static_cast<f32>(f.fx), static_cast<f32>(f.fz)};
      });
    },
    .camera_forward = live_camera_forward,
    .is_mapped = [](uptr addr, usize len) noexcept {
      const auto& env = game::active_env();
      return env.mem != nullptr && env.mem->is_mapped(addr, len, platform::MemPerm::ReadWrite);
    },
    .cmd_held = [](app::Command c) noexcept {
      return app::binds().held(c, platform::npad_input().held());
    },
    .cmd_pressed = [](app::Command c) noexcept { return app::binds().triggered(c); },
    .sticks = [](i32& lx, i32& ly) noexcept {
      const auto st = platform::npad_input().sticks();
      lx = st.lx;
      ly = st.ly;
    },
    .tick_now = platform::monotonic_ticks,
    .tick_freq = platform::tick_frequency,
};

constinit LevitateFeature g_levitate{};

void LevitateFeature::reset_for_test() noexcept {
  const auto* ops = ops_;
  *this = LevitateFeature{};
  ops_ = ops;
}

void LevitateFeature::start_float_for_test(uptr rec, bool has_motion) noexcept {
  record_ = rec;
  record_has_motion_ = has_motion;
  float_start();
}

void LevitateFeature::step_float_for_test(f64 dt, bool menu_open) noexcept {
  float_step(dt, menu_open);
}

void LevitateFeature::set_heading_state_for_test(f64 clock, f64 next_sample, f64 vx,
                                                 f64 hx) noexcept {
  float_clock_ = clock;
  next_heading_sample_ = next_sample;
  vel_x_ = vx;
  heading_x_ = hx;
  past_headings_[0][0] = hx;
  past_headings_[1][0] = hx;
}

Vec3 LevitateFeature::step_position(Vec3 cur, u32 held_buttons) noexcept {
  if (!holding_) {
    hold_y_ = cur.y;
    holding_ = true;
  }
  const f32 dy = 0.25f * static_cast<f32>(speed);
  if ((held_buttons & app::btn::X) != 0 && (held_buttons & app::btn::B) == 0)
    hold_y_ += dy;
  else if ((held_buttons & app::btn::B) != 0 && (held_buttons & app::btn::X) == 0)
    hold_y_ -= dy;
  return {cur.x, hold_y_, cur.z};
}

bool LevitateFeature::record_at_follows_link(uptr addr) const noexcept {
  if (!addr || (addr & 7u) != 0)
    return false;
  if (!ops_->is_mapped(addr, kRecordSize))
    return false;
  const auto drawn = ops_->link_drawn_pos();
  if (!drawn.has_value())
    return false;
  const auto* pos = reinterpret_cast<const volatile f64*>(addr);
  return std::abs(pos[0] - drawn->x) < kFollowTolerance &&
         std::abs(pos[2] - drawn->z) < kFollowTolerance &&
         std::abs(pos[1] - drawn->y - kPhysY) < kFollowTolerance;
}

bool LevitateFeature::record_follows_link() const noexcept {
  return record_at_follows_link(record_);
}

uptr LevitateFeature::ensure_record() noexcept {
  const uptr current = ops_->cct_motion_record();
  if (current == 0 || !ops_->is_mapped(current, kRecordSize)) {
    record_ = 0;
    return 0;
  }
  if (current == record_)
    return record_;
  if (!record_at_follows_link(current)) {
    record_ = 0;
    return 0;
  }
  record_ = current;
  record_has_motion_ = true;
  platform::log_printf("levitate: Link's physics record is %#lx", static_cast<unsigned long>(record_));
  return record_;
}

void LevitateFeature::write_record(uptr addr, f64 x, f64 y, f64 z, f32 vx, f32 vy, f32 vz,
                                   bool write_motion) noexcept {
  auto* pos = reinterpret_cast<volatile f64*>(addr);
  pos[0] = x;
  pos[1] = y;
  pos[2] = z;
  if (!write_motion)
    return;
  if (vx * vx + vz * vz < static_cast<f32>(kStillSpeed * kStillSpeed)) {
    if (auto facing = ops_->link_facing(); facing.has_value()) {
      vx = static_cast<f32>(facing->x * kTinyVelocity);
      vz = static_cast<f32>(facing->y * kTinyVelocity);
    }
  }
  u8 motion[kMotionSize];
  std::memcpy(motion, kCapturedMotion, sizeof(motion));
  const f32 velocity[3] = {vz, vx, vy};
  const f32 no_turn = 0.0f;
  std::memcpy(motion + (kRecordRequestedVel - kRecordPosSize), velocity, sizeof(velocity));
  std::memcpy(motion + (kRecordTurn - kRecordPosSize), &no_turn, sizeof(no_turn));
  std::memcpy(motion + (kRecordCollidedVel - kRecordPosSize), velocity, sizeof(velocity));
  std::memcpy(reinterpret_cast<void*>(addr + kRecordPosSize), motion, sizeof(motion));
}

LinkRecordStatus LevitateFeature::record_status() noexcept {
  return ensure_record() != 0 ? LinkRecordStatus::Ready : LinkRecordStatus::None;
}

bool LevitateFeature::record_turn(f64 radians) noexcept {
  if (!ensure_record() || !record_has_motion_)
    return false;
  *reinterpret_cast<volatile f32*>(record_ + kRecordTurn) = static_cast<f32>(radians * 60.0);
  return true;
}

bool LevitateFeature::record_move(f64 x, f64 y, f64 z, f32 face_vx, f32 face_vz,
                                  i32 settle_frames) noexcept {
  if (!ensure_record())
    return false;
  write_record(record_, x, y + kPhysY, z, face_vx, 0.0f, face_vz, record_has_motion_);
  if (moving_link_) {
    pos_x_ = x;
    pos_y_ = y + kPhysY;
    pos_z_ = z;
    vel_x_ = vel_y_ = vel_z_ = 0.0;
    mark_written();
  }
  speed_known_ = false;
  if (settle_frames > hold_frames_)
    hold_frames_ = settle_frames;
  return true;
}

void LevitateFeature::record_resync() noexcept {
  const auto drawn = ops_->link_drawn_pos();
  if (!ensure_record() || !drawn.has_value())
    return;
  auto* pos = reinterpret_cast<volatile f64*>(record_);
  pos[0] = drawn->x;
  pos[1] = drawn->y + kPhysY;
  pos[2] = drawn->z;
  if (moving_link_) {
    pos_x_ = drawn->x;
    pos_y_ = drawn->y + kPhysY;
    pos_z_ = drawn->z;
    mark_written();
  }
  hold_frames_ = 0;
}

int LevitateFeature::vertical_input() const noexcept {
  if (ops_->cmd_held(app::Command::Hover))
    return 0;
  return (ops_->cmd_held(app::Command::Rise) ? 1 : 0) - (ops_->cmd_held(app::Command::Sink) ? 1 : 0);
}

void LevitateFeature::read_stick(f64& sx, f64& sy) const noexcept {
  i32 lx = 0;
  i32 ly = 0;
  ops_->sticks(lx, ly);
  const f64 len = static_cast<f64>(hypotf(static_cast<f32>(lx), static_cast<f32>(ly)));
  if (len < kStickDead) {
    sx = 0.0;
    sy = 0.0;
    return;
  }
  f64 scale = (len - kStickDead) / (kStickMax - kStickDead) / len;
  if (scale * len > 1.0)
    scale = 1.0 / len;
  sx = lx * scale;
  sy = ly * scale;
}

bool LevitateFeature::read_camera_forward(f64& fx, f64& fz) const noexcept {
  const auto v = ops_->camera_forward();
  if (!v.has_value())
    return false;
  fx = v->x;
  fz = v->y;
  return true;
}

bool LevitateFeature::stick_way(f64& ux, f64& uz, f64& tilt) const noexcept {
  f64 sx = 0.0;
  f64 sy = 0.0;
  f64 fx = 0.0;
  f64 fz = 0.0;
  read_stick(sx, sy);
  tilt = static_cast<f64>(hypotf(static_cast<f32>(sx), static_cast<f32>(sy)));
  if (tilt <= 0.0 || !read_camera_forward(fx, fz))
    return false;
  const f64 rx = -fz;
  const f64 rz = fx;
  ux = (fx * sy + rx * sx) / tilt;
  uz = (fz * sy + rz * sx) / tilt;
  return true;
}

void LevitateFeature::drop() noexcept {
  if (!active) {
    if (!phasing_)
      ops_->cct_noclip_end();
    return;
  }
  active = false;
  if (moving_link_) {
    const bool reset = ops_->cct_reset_vertical_velocity(float_actor_);
    (void)ops_->cct_clear_fall_distance(float_actor_);
    landing_actor_ = float_actor_;
    landed_frames_ = 0;
    platform::log_printf("levitate: release controller velocity reset %s; landing protection on",
                         reset ? "queued" : "unavailable");

    if (record_ && record_has_motion_ && record_follows_link() &&
        plausible_motion(record_ + kRecordPosSize)) {
      *reinterpret_cast<volatile f32*>(record_ + 0x2C) = 0.0f;
      *reinterpret_cast<volatile f32*>(record_ + 0x44) = 0.0f;
    }
    moving_link_ = false;
  }
  ops_->cct_noclip_end();
}

void LevitateFeature::float_start() noexcept {
  float_actor_ = ops_->link_actor();
  landing_actor_ = 0;
  landed_frames_ = 0;
  const auto* r = reinterpret_cast<const volatile f64*>(record_);
  pos_x_ = r[0];
  pos_y_ = r[1];
  pos_z_ = r[2];
  vel_x_ = vel_y_ = vel_z_ = heading_x_ = heading_z_ = wall_x_ = wall_z_ = 0.0;
  wall_until_ = next_heading_sample_ = float_clock_ = 0.0;
  std::memset(past_headings_, 0, sizeof(past_headings_));
  frozen_frames_ = 0;
  float_trace_ = 0;
  const auto drawn = ops_->link_drawn_pos();
  if (drawn.has_value()) {
    last_drawn_ = *drawn;
    controller_y_offset_ = pos_y_ - drawn->y;
  } else {
    last_drawn_ = {};
    controller_y_offset_ = kPhysY;
  }
  mark_written();
  moving_link_ = true;
}

void LevitateFeature::track_frozen(f64 cx, f64 cy, f64 cz, Vec3 drawn) noexcept {
  const bool moved = cx != last_written_[0] || cy != last_written_[1] || cz != last_written_[2] ||
                     drawn.x != last_drawn_.x || drawn.y != last_drawn_.y ||
                     drawn.z != last_drawn_.z;
  frozen_frames_ = moved ? 0 : frozen_frames_ + 1;
  last_drawn_ = drawn;
}

void LevitateFeature::steer(f64 dt) noexcept {
  float_clock_ += dt;
  const int vertical = vertical_input();
  const f64 rise = speed > 0 ? static_cast<f64>(speed) : 4.0;
  const f64 move = static_cast<f64>(move_speed);
  if (vertical == 0 || vel_y_ * vertical < 0.0)
    vel_y_ = 0.0;
  if (vertical != 0)
    vel_y_ = approach(vel_y_, vertical * rise, rise / kRiseRamp * dt);
  f64 sx = 0.0;
  f64 sy = 0.0;
  f64 fx = 0.0;
  f64 fz = 0.0;
  f64 target_x = 0.0;
  f64 target_z = 0.0;
  read_stick(sx, sy);
  if ((sx != 0.0 || sy != 0.0) && read_camera_forward(fx, fz)) {
    const f64 rx = -fz;
    const f64 rz = fx;
    target_x = (fx * sy + rx * sx) * move;
    target_z = (fz * sy + rz * sx) * move;
  }
  const f64 step = move / kMoveRamp * dt;
  vel_x_ = approach(vel_x_, target_x, step);
  vel_z_ = approach(vel_z_, target_z, step);
  pos_y_ += vel_y_ * dt;
}

void LevitateFeature::respect_walls(f64 cx, f64 cz) noexcept {
  const f64 game_dx = cx - pos_x_;
  const f64 game_dz = cz - pos_z_;
  bool wall = float_clock_ < wall_until_;
  if (float_clock_ >= next_heading_sample_) {
    past_headings_[1][0] = past_headings_[0][0];
    past_headings_[1][1] = past_headings_[0][1];
    past_headings_[0][0] = heading_x_;
    past_headings_[0][1] = heading_z_;
    next_heading_sample_ = float_clock_ + kSteadyTime;
  }
  const bool steady = same_way(heading_x_, heading_z_, past_headings_[0][0], past_headings_[0][1]) &&
                      same_way(heading_x_, heading_z_, past_headings_[1][0], past_headings_[1][1]);
  const bool against_heading = game_dx * heading_x_ + game_dz * heading_z_ < 0.0;
  if (steady && against_heading && !(wall && game_dx * wall_x_ + game_dz * wall_z_ < 0.0)) {
    pos_x_ = cx;
    pos_z_ = cz;
    const f64 len = static_cast<f64>(hypotf(static_cast<f32>(game_dx), static_cast<f32>(game_dz)));
    if (len > kPushbackMin) {
      wall_x_ = game_dx / len;
      wall_z_ = game_dz / len;
      wall_until_ = float_clock_ + kWallMemory;
      wall = true;
    }
  }
  if (wall) {
    const f64 into = vel_x_ * wall_x_ + vel_z_ * wall_z_;
    if (into < 0.0) {
      vel_x_ -= into * wall_x_;
      vel_z_ -= into * wall_z_;
    }
  }
}

void LevitateFeature::float_step(f64 dt, bool menu_open) noexcept {
  auto* pos = reinterpret_cast<volatile f64*>(record_);
  const f64 cx = pos[0];
  const f64 cy = pos[1];
  const f64 cz = pos[2];
  const Vec3 drawn = ops_->link_drawn_pos().value_or(Vec3{});
  track_frozen(cx, cy, cz, drawn);

  const int vertical = vertical_input();
  const bool descend_through_floor = !menu_open && no_collision && vertical < 0;
  const bool noclip_on = ops_->cct_noclip_active();
  if (cy > pos_y_ && !descend_through_floor && !noclip_on)
    pos_y_ = cy;
  if (float_trace_ < kFloatTraceFrames) {  // what the game did with our last write
    const Vec2 facing = ops_->link_facing().value_or(Vec2{});
    platform::log_printf(
        "levitate f%d: record y %.3f (we wrote %.3f) x %.3f z %.3f | drawn y %.3f | facing %.3f,%.3f | "
        "frozen %d clock %.2f",
        float_trace_, cy, last_written_[1], cx, cz, static_cast<double>(drawn.y), static_cast<double>(facing.x),
        static_cast<double>(facing.y), frozen_frames_, float_clock_);
    ++float_trace_;
  }

  if ((frozen_frames_ >= kFrozenFrames && float_clock_ > kFrozenAfter) || menu_open) {
    vel_x_ = vel_y_ = vel_z_ = 0.0;
  } else {
    steer(dt);
  }
  if (!no_collision)
    respect_walls(cx, cz);

  pos_x_ += vel_x_ * dt;
  pos_z_ += vel_z_ * dt;
  if (static_cast<f64>(hypotf(static_cast<f32>(vel_x_), static_cast<f32>(vel_z_))) > kStillSpeed) {
    heading_x_ = vel_x_;
    heading_z_ = vel_z_;
  }

  if (noclip_on) {
    const Vec3 target = {static_cast<f32>(pos_x_), static_cast<f32>(pos_y_ - controller_y_offset_),
                         static_cast<f32>(pos_z_)};
    if (!ops_->cct_noclip_move(target)) {
      drop();
      render::post_notice("levitate: controller unavailable; stopped");
      return;
    }
  }

  bool cleared = true;
  for (usize i = 0; i < kMotionWords; ++i)
    cleared &= reinterpret_cast<const volatile u32*>(record_ + kRecordPosSize)[i] == 0;
  write_record(record_, pos_x_, pos_y_, pos_z_, static_cast<f32>(vel_x_), static_cast<f32>(vel_y_),
               static_cast<f32>(vel_z_), record_has_motion_ && cleared);

  const bool reset_ok = ops_->cct_reset_vertical_velocity(float_actor_);
  const bool clear_ok = ops_->cct_clear_fall_distance(float_actor_);
  if (!reset_ok || !clear_ok) {
    drop();
    render::post_notice("levitate: fall protection unavailable; stopped");
    return;
  }

  mark_written();
}

void LevitateFeature::speed_step() noexcept {
  auto* pos = reinterpret_cast<volatile f64*>(record_);
  f64 sx = 0.0;
  f64 sy = 0.0;
  read_stick(sx, sy);
  if (sx == 0.0 && sy == 0.0) {
    speed_known_ = false;
    return;
  }
  f64 cx = pos[0];
  f64 cz = pos[2];
  if (speed_known_) {
    const f64 dx = cx - speed_x_;
    const f64 dz = cz - speed_z_;
    if (speed_trace_ < kSpeedTraceFrames) {
      platform::log_printf("speed f%d: game moved him %.3f, %.3f (record %.3f, %.3f; we put him %.3f, %.3f)",
                           speed_trace_, dx, dz, cx, cz, speed_x_, speed_z_);
      ++speed_trace_;
    }
    if (dx * dx + dz * dz < kSpeedMaxStepSq) {
      pos[0] = cx + dx;
      pos[2] = cz + dz;
      cx += dx;
      cz += dz;
    }
  }
  speed_x_ = cx;
  speed_z_ = cz;
  speed_known_ = true;
}

void LevitateFeature::walls_stop() noexcept {
  walking_through_ = false;
  held_back_for_ = 0.0;
  if (phasing_) {
    const uptr actor = ops_->link_actor();
    (void)game::cct_reset_vertical_velocity(actor);
    (void)game::cct_clear_fall_distance(actor);
    landing_actor_ = actor;
    landed_frames_ = 0;
    game::cct_noclip_end();
    phasing_ = false;
  }
}

void LevitateFeature::walls_step(f64 dt, bool double_speed) noexcept {
  auto* pos = reinterpret_cast<volatile f64*>(record_);
  const auto* requested = reinterpret_cast<const volatile f32*>(record_ + kRecordRequestedVel);
  f64 cx = pos[0];
  f64 cz = pos[2];
  const Vec3 drawn = game::link_drawn_pos().value_or(Vec3{});
  const bool frozen = walls_wrote_ && cx == walls_x_ && cz == walls_z_ &&
                      drawn.x == walls_drawn_.x && drawn.y == walls_drawn_.y &&
                      drawn.z == walls_drawn_.z;
  const auto gd = game::active_gamedata();
  if (frozen || (gd.has_value() && gd->game_paused()))
    return;
  walls_drawn_ = drawn;
  walls_wrote_ = false;

  f64 ux = 0.0;
  f64 uz = 0.0;
  f64 tilt = 0.0;
  const f64 game_dx = cx - walls_x_;
  const f64 game_dz = cz - walls_z_;
  const bool steering = stick_way(ux, uz, tilt);
  const bool same_dir = steering && same_way(ux, uz, walls_dir_x_, walls_dir_z_);
  const bool warped = game_dx * game_dx + game_dz * game_dz >= kSpeedMaxStepSq;
  if (!walls_known_ || !steering || dt <= 0.0 || warped) {
    if (walking_through_) {
      platform::log_printf("walls: handed back (known %d, stick %.2f, camera %d, dt %.3f, warped %d)",
                           walls_known_ ? 1 : 0, tilt, (tilt > 0.0 && !steering) ? 1 : 0, dt, warped ? 1 : 0);
    }
    walls_stop();
  } else {
    if (!same_dir) {
      if (walking_through_)
        platform::log_raw("walls: handed back, the stick turned");
      walls_stop();
    }
    const f64 stick_speed = tilt * kRunSpeed;
    const f64 asked = requested[1] * ux + requested[0] * uz;
    const f64 moved = (game_dx * ux + game_dz * uz) / dt;
    if (walking_through_ && !phasing_ && asked >= kFreeAgain * stick_speed) {
      platform::log_printf("walls: handed back, running freely (asked %.2f)", asked);
      walls_stop();
    }
    if (!walking_through_) {
      const bool held = asked < kHeldBack * stick_speed && moved < kHeldBack * stick_speed;
      held_back_for_ = held ? held_back_for_ + dt : 0.0;
      if (held_back_for_ >= kHeldBackTime) {
        walking_through_ = true;
        walls_trace_ = 0;
        phasing_ = game::cct_noclip_begin();
        phase_y_ = drawn.y;
        platform::log_printf("walls: held back %.2f s (asked %.2f, moved %.2f of %.2f), through, collision off %d",
                             held_back_for_, asked, moved, stick_speed, phasing_ ? 1 : 0);
      }
    }
    f64 x = cx;
    f64 z = cz;
    if (walking_through_) {
      const f64 spd = stick_speed * (double_speed ? 2.0 : 1.0);
      x = walls_x_ + ux * spd * dt;
      z = walls_z_ + uz * spd * dt;
      if (walls_trace_ < kWallsTraceFrames) {
        platform::log_printf(
            "walls f%d: game moved %.3f, %.3f asked %.2f | record %.3f, %.3f, %.3f -> %.3f, %.3f, %.3f", walls_trace_,
            game_dx, game_dz, asked, cx, static_cast<f64>(pos[1]), cz, x, phasing_ ? phase_y_ + kPhysY : pos[1], z);
        ++walls_trace_;
      }
      if (phasing_) {
        const Vec3 to = {static_cast<f32>(x), static_cast<f32>(phase_y_), static_cast<f32>(z)};
        if (!game::cct_noclip_move(to)) {
          platform::log_raw("walls: handed back, controller unavailable");
          walls_stop();
        } else {
          (void)game::cct_reset_vertical_velocity(game::link_actor());
          walls_wrote_ = true;
        }
      }
    } else if (double_speed) {
      x = cx + game_dx;
      z = cz + game_dz;
    }
    if (!phasing_ && (x != cx || z != cz)) {
      pos[0] = x;
      pos[2] = z;
      walls_wrote_ = true;
    }
    cx = x;
    cz = z;
  }
  walls_x_ = cx;
  walls_z_ = cz;
  walls_dir_x_ = steering ? ux : 0.0;
  walls_dir_z_ = steering ? uz : 0.0;
  walls_known_ = true;
}

f64 LevitateFeature::frame_seconds() noexcept {
  const u64 now = ops_->tick_now();
  const u64 freq = ops_->tick_freq();
  f64 dt = (last_tick_ != 0 && freq != 0)
               ? static_cast<f64>(now - last_tick_) / static_cast<f64>(freq)
               : 0.0;
  last_tick_ = now;
  if (dt > kMaxDt)
    dt = kMaxDt;
  return dt;
}

void LevitateFeature::protect_landing(bool menu_open) noexcept {
  if (!landing_actor_)
    return;
  const uptr actor = ops_->link_actor();
  if (actor && actor != landing_actor_) {
    landing_actor_ = 0;
    return;
  }
  if (!ops_->cct_clear_fall_distance(landing_actor_))
    return;
  const auto grounded = ops_->cct_on_ground(landing_actor_);
  if (grounded.has_value()) {
    landed_frames_ = *grounded ? landed_frames_ + (!menu_open ? 1u : 0u) : 0u;
    if (landed_frames_ >= 6u) {
      landing_actor_ = 0;
      platform::log_raw("levitate: landed; normal fall damage restored");
    }
  } else {
    landed_frames_ = 0;
  }
}

bool LevitateFeature::changing_map() noexcept {
  const auto gd = game::active_gamedata();
  const u32 now_frame = game::frame_counter();
  const auto next = gd.has_value() ? gd->get_str(game::field::kReservedNextMap) : std::nullopt;
  if (next.has_value()) {
    if (seen_next_.view() != next->view()) {
      seen_next_.assign(next->view());
      map_change_frame_ = seen_next_.empty() ? 0u : (now_frame | 1u);
      if (!seen_next_.empty())
        platform::log_printf("levitate: exit taken to %s; off until the map loads", seen_next_.c_str());
    }
  }
  if (auto map = gd.has_value() ? gd->get_str(game::field::kCurrentMap) : std::nullopt; map.has_value()) {
    if (seen_map_.view() != map->view()) {
      seen_map_.assign(map->view());
      map_change_frame_ = 0;
    }
  }
  if (map_change_frame_ && (now_frame - map_change_frame_) > kMapChangeFrames)
    map_change_frame_ = 0;
  return map_change_frame_ != 0;
}

bool LevitateFeature::in_exit_zone() noexcept {
  const auto feet = game::link_drawn_pos();
  if (!feet.has_value())
    return false;
  const airmap_t* map = find_airmap(exit_maps(), game::current_map().view());
  if (!map)
    return false;
  const Vec3 body{feet->x, feet->y + kExitBodyUp, feet->z};
  for (int i = 0; i < map->n; ++i) {
    if (wall_penetration(data_exits[map->first + i], data_exitshapes, body, kExitMargin) > 0.0f) {
      exit_zone_ = i;
      return true;
    }
  }
  return false;
}

void LevitateFeature::handle_toggle(bool menu_open) noexcept {
  const bool pressed_toggle = ops_->cmd_pressed(app::Command::Levitate);
  const bool want_walls = cheats_feature().enabled(Cheat::WalkThroughWalls);
  in_exit_ = (active || phasing_ || (enabled && pressed_toggle) || want_walls) && in_exit_zone();
  if (in_exit_ && active) {
    platform::log_printf("levitate: in a loading zone (%s map, zone %d); collision back on",
                         game::current_map().c_str(), exit_zone_);
    drop();
    render::post_notice("levitate off: loading zone");
    return;
  }
  if (changing_map()) {
    if (active)
      render::post_notice("levitate off: loading zone");
    drop();
  } else if (!enabled) {
    drop();
  } else if (!menu_open && pressed_toggle) {
    if (active) {
      drop();
      render::post_notice("levitate off");
    } else if (in_exit_) {
      render::post_notice("levitate: not in a loading zone");
    } else {
      active = true;
      render::post_notice("levitate on");
    }
  }
}

void LevitateFeature::on_input(platform::InputArbitrator& arb) noexcept {
  const auto& b = app::binds();
  const u32 lev_bind = b.bind(app::Command::Levitate);
  const u32 toggle = app::bind_length(lev_bind) == 1 ? app::bind_to_mask(lev_bind) : 0u;
  if (enabled)
    arb.hide_from_game |= toggle;
  if (active) {
    arb.hide_from_game |= b.mask(app::Command::Hover) | b.mask(app::Command::Rise) |
                          b.mask(app::Command::Sink);
  }
}

void LevitateFeature::on_frame(bool menu_open) noexcept {
  // Taken as the menu's: the actor placer's and the free camera's controller too.
  menu_open = menu_open || placer_feature().mode != PlacerMode::Off || freecam_feature().enabled;
  if (hold_frames_ > 0)
    --hold_frames_;
  const f64 dt = frame_seconds();
  protect_landing(menu_open);
  handle_toggle(menu_open);

  const uptr current = ops_->cct_motion_record();
  const bool current_ok = current != 0 && ops_->is_mapped(current, kRecordSize);
  const bool mapped = record_ != 0 && current == record_ && current_ok;
  const bool moved_away = record_ != 0 && current_ok && current != record_;
  if (record_ && (!mapped || moved_away ||
                  (!hold_frames_ && !record_follows_link() && !(moving_link_ && frozen_frames_)))) {
    platform::log_raw(moved_away ? "levitate: Link's body moved to another entry (respawn?)"
                                 : "levitate: lost Link's record (new area?)");
    if (active)
      render::post_notice("levitate off: Link was moved");
    record_ = 0;
    moving_link_ = false;
    active = false;
    speed_known_ = false;
    walls_known_ = false;
    walls_stop();
  }

  const bool want_speed = cheats_feature().enabled(Cheat::Speed2x) && !active && !menu_open;
  const bool want_walls =
      cheats_feature().enabled(Cheat::WalkThroughWalls) && !active && !menu_open && !in_exit_;

  if (!record_ && current_ok && record_at_follows_link(current)) {
    record_ = current;
    record_has_motion_ = true;
    platform::log_printf("levitate: Link's physics record is %#lx", static_cast<unsigned long>(record_));
  }
  if (!record_) {
    if (active) {
      active = false;
      render::post_notice("levitate: Link's position not found, try again");
    }
    speed_known_ = false;
    walls_known_ = false;
    walls_stop();
    if (!active && !phasing_)
      ops_->cct_noclip_end();
    return;
  }

  if (!want_walls) {
    if (walking_through_)
      platform::log_raw("walls: handed back, cheat off, floating or menu open");
    walls_known_ = false;
    walls_stop();
  }

  if (active) {
    if (no_collision) {
      if (!ops_->cct_noclip_begin()) {
        drop();
        render::post_notice("levitate: controller unavailable; stopped");
        return;
      }
    } else {
      ops_->cct_noclip_end();
      if (ops_->cct_noclip_active()) {
        drop();
        return;
      }
    }
    if (!moving_link_)
      float_start();
    float_step(dt, menu_open);
    speed_known_ = false;
  } else if (want_walls) {
    walls_step(dt, want_speed);
    speed_known_ = false;
  } else if (want_speed) {
    speed_step();
  } else {
    speed_known_ = false;
  }

  if (!active && !phasing_)
    ops_->cct_noclip_end();
}

std::string_view LevitateFeature::state_text() noexcept {
  if (moving_link_)
    return "floating";
  if (active)
    return "starting";
  return record_status() == LinkRecordStatus::Ready ? "ready" : "off";
}

void LevitateFeature::on_menu(app::MenuBuilder& root) noexcept {
  static constexpr std::array<std::string_view, 7> kVertLabels = {"0", "2", "4", "6", "8", "12", "20"};
  static constexpr std::array<i32, 7> kVertVals = {0, 2, 4, 6, 8, 12, 20};
  static constexpr std::array<std::string_view, 7> kMoveLabels = {"2", "4", "6", "8", "12", "20", "30"};
  static constexpr std::array<i32, 7> kMoveVals = {2, 4, 6, 8, 12, 20, 30};
  // The shown option is derived from the setting each time it's drawn; -1 (shown "-") for a speed
  // the list doesn't have.
  static constexpr auto index_of = [](const std::array<i32, 7>& vals, i32 v) noexcept -> i32 {
    for (usize i = 0; i < vals.size(); ++i) {
      if (vals[i] == v)
        return static_cast<i32>(i);
    }
    return -1;
  };
  auto mark_dirty = []() noexcept { app::core_settings().dirty = true; };

  root.submenu("settings", [&](app::MenuBuilder& settings) {
    settings.submenu("levitate", [&](app::MenuBuilder& sub) {
      sub.heading("levitation options")
          .setting_toggle("enabled", enabled)
          .hint("{bind_levitate}: toggle   {bind_rise}: up   {bind_sink}: down   {bind_hover} or release: hover")
          .setting_toggle("through walls", no_collision)
          .indent(2)
          .hint("Disable Link collision while floating; B descends through floors")
          .choice(
              "vertical speed", [this]() noexcept { return index_of(kVertVals, speed); },
              [this](i32 i) noexcept { speed = kVertVals[static_cast<usize>(i)]; }, kVertLabels,
              mark_dirty)
          .indent(2)
          .hint("{bind_rise}/{bind_sink} speed; legacy 0 uses 4. Release to hover")
          .choice(
              "move speed", [this]() noexcept { return index_of(kMoveVals, move_speed); },
              [this](i32 i) noexcept { move_speed = kMoveVals[static_cast<usize>(i)]; },
              kMoveLabels, mark_dirty)
          .indent(2)
          .end_group()
          .back("return")
          .dynamic_value("status",
                         [this](StringSink& out) noexcept { out.append(state_text()); })
          .footer_rows(1);
    });
  });
}

void LevitateFeature::on_settings(app::SettingsVisitor& v) noexcept {
  v.visit("levitate_enabled", enabled);
  v.visit("levitate_through_walls", no_collision);
  // A loaded speed out of range leaves the current one.
  const i32 old_speed = speed;
  const i32 old_move = move_speed;
  v.visit("levitate_speed", speed);
  v.visit("levitate_move_speed", move_speed);
  if (speed < 0 || speed > kSpeedSettingMax)
    speed = old_speed;
  if (move_speed <= 0 || move_speed > kSpeedSettingMax)
    move_speed = old_move;
}

bool LevitateFeature::remote_levitate(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "on")) {
    enabled = true;
    active = true;
  } else if (iequals(args, "off")) {
    drop();
  } else {
    enabled = true;
    if (active)
      drop();
    else
      active = true;
  }
  out.cat(active ? "levitate=on\n" : "levitate=off\n");
  return true;
}

std::span<const app::FeatureVerb> LevitateFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("levitate", &LevitateFeature::remote_levitate)};
  return kVerbs;
}

}  // namespace gz::features
