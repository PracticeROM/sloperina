#pragma once

#include <optional>
#include <string_view>

#include "app/binds.hpp"
#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::features {

enum class LinkRecordStatus : u8 {
  None = 0,
  Ready = 1,
};

// Game operations used by levitation: the live game's by default (kLiveLevitateOps), or a host
// test's stubs (set_test_ops). Every entry is non-null.
struct LevitateTestOps {
  uptr (*cct_motion_record)() noexcept = nullptr;
  bool (*cct_noclip_begin)() noexcept = nullptr;
  bool (*cct_noclip_active)() noexcept = nullptr;
  bool (*cct_noclip_move)(Vec3 pos) noexcept = nullptr;
  void (*cct_noclip_end)() noexcept = nullptr;
  bool (*cct_reset_vertical_velocity)(uptr actor) noexcept = nullptr;
  bool (*cct_clear_fall_distance)(uptr actor) noexcept = nullptr;
  std::optional<bool> (*cct_on_ground)(uptr actor) noexcept = nullptr;
  uptr (*link_actor)() noexcept = nullptr;
  std::optional<Vec3> (*link_drawn_pos)() noexcept = nullptr;
  std::optional<Vec2> (*link_facing)() noexcept = nullptr;
  std::optional<Vec2> (*camera_forward)() noexcept = nullptr;
  bool (*is_mapped)(uptr addr, usize len) noexcept = nullptr;
  bool (*cmd_held)(app::Command cmd) noexcept = nullptr;
  bool (*cmd_pressed)(app::Command cmd) noexcept = nullptr;
  void (*sticks)(i32& lx, i32& ly) noexcept = nullptr;
  u64 (*tick_now)() noexcept = nullptr;
  u64 (*tick_freq)() noexcept = nullptr;
};

extern const LevitateTestOps kLiveLevitateOps;

class LevitateFeature final : public app::Feature {
 public:
  static constexpr f64 kPhysY = 0.585;

  constexpr LevitateFeature() noexcept = default;

  std::string_view name() const noexcept override { return "levitate"; }
  void on_input(platform::InputArbitrator& arb) noexcept override;
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_levitate(std::string_view args, StringSink& out) noexcept;

  // Physics record API shared by position, divetest, and remake.
  LinkRecordStatus record_status() noexcept;
  bool record_move(f64 x, f64 y, f64 z, f32 face_vx, f32 face_vz, i32 settle_frames) noexcept;
  bool record_turn(f64 radians) noexcept;
  void record_resync() noexcept;

  bool floating() const noexcept { return active; }
  std::string_view state_text() noexcept;
  void drop() noexcept;

  Vec3 step_position(Vec3 cur, u32 held_buttons) noexcept;

  // Host-test helpers.
  // nullptr restores the live game's operations.
  void set_test_ops(const LevitateTestOps* ops) noexcept { ops_ = ops ? ops : &kLiveLevitateOps; }
  void reset_for_test() noexcept;
  void start_float_for_test(uptr rec, bool has_motion) noexcept;
  void step_float_for_test(f64 dt, bool menu_open) noexcept;
  void set_heading_state_for_test(f64 clock, f64 next_sample, f64 vx, f64 hx) noexcept;
  f64 vel_y_for_test() const noexcept { return vel_y_; }
  f64 pos_y_for_test() const noexcept { return pos_y_; }
  uptr record_for_test() const noexcept { return record_; }
  bool record_has_motion_for_test() const noexcept { return record_has_motion_; }
  bool moving_link_for_test() const noexcept { return moving_link_; }
  uptr landing_actor_for_test() const noexcept { return landing_actor_; }
  void set_record_for_test(uptr rec, bool has_motion) noexcept {
    record_ = rec;
    record_has_motion_ = has_motion;
  }
  void set_floating_for_test(bool f, bool m) noexcept {
    active = f;
    moving_link_ = m;
  }

  bool enabled = false;
  bool active = false;
  bool no_collision = true;  // "through walls"
  i32 speed = 4;             // vertical rise/sink, units/s
  i32 move_speed = 6;        // horizontal stick, units/s

 private:
  uptr ensure_record() noexcept;
  bool record_at_follows_link(uptr addr) const noexcept;
  bool record_follows_link() const noexcept;
  void write_record(uptr addr, f64 x, f64 y, f64 z, f32 vx, f32 vy, f32 vz,
                    bool write_motion) noexcept;
  void mark_written() noexcept {
    last_written_[0] = pos_x_;
    last_written_[1] = pos_y_;
    last_written_[2] = pos_z_;
  }
  void float_start() noexcept;
  void float_step(f64 dt, bool menu_open) noexcept;
  void steer(f64 dt) noexcept;
  void respect_walls(f64 cx, f64 cz) noexcept;
  void track_frozen(f64 cx, f64 cy, f64 cz, Vec3 drawn) noexcept;
  void speed_step() noexcept;
  void walls_stop() noexcept;
  void walls_step(f64 dt, bool double_speed) noexcept;
  void protect_landing(bool menu_open) noexcept;
  bool changing_map() noexcept;
  bool in_exit_zone() noexcept;
  void handle_toggle(bool menu_open) noexcept;
  f64 frame_seconds() noexcept;

  int vertical_input() const noexcept;
  void read_stick(f64& sx, f64& sy) const noexcept;
  bool read_camera_forward(f64& fx, f64& fz) const noexcept;
  bool stick_way(f64& ux, f64& uz, f64& tilt) const noexcept;

  const LevitateTestOps* ops_ = &kLiveLevitateOps;

  f32 hold_y_ = 0.0f;
  bool holding_ = false;

  // Physics record state.
  uptr record_ = 0;
  bool record_has_motion_ = false;
  i32 hold_frames_ = 0;
  u64 last_tick_ = 0;

  // Levitate state.
  f64 controller_y_offset_ = kPhysY;
  uptr float_actor_ = 0;
  uptr landing_actor_ = 0;
  u32 landed_frames_ = 0;
  bool phasing_ = false;
  bool moving_link_ = false;
  f64 pos_x_ = 0.0;
  f64 pos_y_ = 0.0;
  f64 pos_z_ = 0.0;
  f64 vel_x_ = 0.0;
  f64 vel_y_ = 0.0;
  f64 vel_z_ = 0.0;
  f64 heading_x_ = 0.0;
  f64 heading_z_ = 0.0;
  f64 wall_x_ = 0.0;
  f64 wall_z_ = 0.0;
  f64 wall_until_ = 0.0;
  f64 past_headings_[2][2]{};
  f64 next_heading_sample_ = 0.0;
  f64 float_clock_ = 0.0;
  f64 last_written_[3]{};
  Vec3 last_drawn_{};
  i32 frozen_frames_ = 0;
  i32 float_trace_ = 0;  // frames of this float logged
  i32 speed_trace_ = 0;
  i32 walls_trace_ = 0;

  // 2x speed state.
  bool speed_known_ = false;
  f64 speed_x_ = 0.0;
  f64 speed_z_ = 0.0;

  // Walk-through-walls state.
  bool walls_known_ = false;
  f64 walls_x_ = 0.0;
  f64 walls_z_ = 0.0;
  bool walls_wrote_ = false;
  Vec3 walls_drawn_{};
  f64 walls_dir_x_ = 0.0;
  f64 walls_dir_z_ = 0.0;
  f64 held_back_for_ = 0.0;
  bool walking_through_ = false;
  f64 phase_y_ = 0.0;

  // Exit-zone / map-change tracking.
  bool in_exit_ = false;
  i32 exit_zone_ = -1;  // the zone in_exit_zone() last found Link in
  FixedString<64> seen_next_{};
  FixedString<64> seen_map_{};
  u32 map_change_frame_ = 0;
};

extern constinit LevitateFeature g_levitate;
inline LevitateFeature& levitate_feature() noexcept { return g_levitate; }

}  // namespace gz::features
