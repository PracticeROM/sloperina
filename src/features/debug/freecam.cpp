#include "features/debug/freecam.hpp"

#include <array>
#include <algorithm>
#include <cmath>

#include "app/binds.hpp"
#include "app/remote.hpp"
#include "features/debug/placer.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/math.hpp"
#include "game/camera.hpp"
#include "game/link.hpp"
#include "platform/input.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr f32 kPitchLimit = 1.48f;
constexpr f32 kTurnRate = 0.045f;

}  // namespace

constinit FreecamFeature g_freecam{};

void FreecamFeature::snap_behind_link() noexcept {
  auto pos = game::link_drawn_pos();
  if (!pos.has_value())
    return;
  f32 fx = 0.0f, fz = 1.0f;
  if (auto f = game::link_facing(); f.has_value()) {
    fx = static_cast<f32>(f->fx);
    fz = static_cast<f32>(f->fz);
  }
  yaw_ = std::atan2(fx, fz);
  pitch_ = -0.25f;
  game::CameraPose pose{};
  pose.eye = {pos->x - fx * 6.0, pos->y + 2.5, pos->z - fz * 6.0};
  pose.at = game::CameraSteer::look_at_from_angles(pose.eye, yaw_, pitch_);
  game::camera_steer().set_pose(pose);
}

void FreecamFeature::set_enabled(bool on) noexcept {
  if (enabled == on)
    return;
  enabled = on;
  if (enabled) {
    auto cur = game::CameraSteer::read_pose().value_or(game::CameraPose{});
    const f32 dx = static_cast<f32>(cur.at[0] - cur.eye[0]);
    const f32 dy = static_cast<f32>(cur.at[1] - cur.eye[1]);
    const f32 dz = static_cast<f32>(cur.at[2] - cur.eye[2]);
    yaw_ = std::atan2(dx, dz);
    const f32 horiz = fast_sqrtf(dx * dx + dz * dz);
    pitch_ = std::atan2(dy, horiz > 1e-4f ? horiz : 1e-4f);
    (void)game::camera_steer().attach(cur);
    render::post_notice("free camera on");
  } else {
    control_link = false;
    follow_link = false;
    hide_ui = false;
    game::camera_steer().detach();
    render::post_notice("free camera off");
  }
}

void FreecamFeature::on_input(platform::InputArbitrator& arb) noexcept {
  if (enabled && !control_link)
    arb.freecam_game = true;
}

void FreecamFeature::on_frame(bool menu_open) noexcept {
  if (!menu_open && app::binds().triggered(app::Command::Freecam))
    set_enabled(!enabled);

  if (!enabled || placer_feature().mode != PlacerMode::Off)
    return;

  const auto& inp = platform::npad_input();
  const u32 held = platform::held_with_remote(inp);
  const u32 trig = held & ~prev_buttons_;
  prev_buttons_ = held;

  if (!menu_open) {
    if ((trig & app::btn::L3) != 0)
      control_link = !control_link;
    if ((trig & app::btn::R3) != 0)
      hide_ui = !hide_ui;
    if (!control_link) {
      if ((trig & app::btn::A) != 0)
        snap_behind_link();
      if ((trig & app::btn::Y) != 0) {
        follow_link = !follow_link;
        if (follow_link) {
          if (auto lp = game::link_drawn_pos(); lp.has_value()) {
            const auto& p = game::camera_steer().pose();
            follow_offset_ = {static_cast<f32>(p.eye[0]) - lp->x,
                              static_cast<f32>(p.eye[1]) - lp->y,
                              static_cast<f32>(p.eye[2]) - lp->z};
          }
        }
      }

      // Steer camera with left/right sticks + ZL/ZR vertical.
      const auto st = platform::sticks_with_remote(inp);
      const f32 lx = static_cast<f32>(st.lx) / 32767.0f;
      const f32 ly = static_cast<f32>(st.ly) / 32767.0f;
      const f32 rx = static_cast<f32>(st.rx) / 32767.0f;
      const f32 ry = static_cast<f32>(st.ry) / 32767.0f;
      const f32 spd = move_speed * ((held & app::btn::B) ? 3.0f : 1.0f);

      if (std::fabs(rx) > 0.15f)
        yaw_ -= rx * kTurnRate;
      if (std::fabs(ry) > 0.15f) {
        pitch_ = std::clamp(pitch_ + ry * kTurnRate, -kPitchLimit, kPitchLimit);
      }

      auto pose = game::camera_steer().pose();
      if (follow_link) {
        if (auto lp = game::link_drawn_pos(); lp.has_value()) {
          pose.eye = {lp->x + follow_offset_.x, lp->y + follow_offset_.y, lp->z + follow_offset_.z};
        }
      } else {
        const f32 fwd_x = std::sin(yaw_) * std::cos(pitch_);
        const f32 fwd_y = std::sin(pitch_);
        const f32 fwd_z = std::cos(yaw_) * std::cos(pitch_);
        const f32 right_x = std::cos(yaw_);
        const f32 right_z = -std::sin(yaw_);
        if (std::fabs(ly) > 0.15f) {
          pose.eye[0] += fwd_x * ly * spd;
          pose.eye[1] += fwd_y * ly * spd;
          pose.eye[2] += fwd_z * ly * spd;
        }
        if (std::fabs(lx) > 0.15f) {
          pose.eye[0] -= right_x * lx * spd;
          pose.eye[2] -= right_z * lx * spd;
        }
        if ((held & app::btn::ZR) != 0)
          pose.eye[1] += spd;
        if ((held & app::btn::ZL) != 0)
          pose.eye[1] -= spd;
      }
      pose.at = game::CameraSteer::look_at_from_angles(pose.eye, yaw_, pitch_);
      game::camera_steer().set_pose(pose);
    }
  }

  game::camera_steer().tick_frozen();
}

void FreecamFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [this](app::MenuBuilder& d) {
    // A getter/setter pair: binding `enabled` directly would flip it before set_enabled() ran,
    // which then returned early without attaching / detaching the camera.
    d.check("free camera", [this]() noexcept { return enabled; },
            [this](bool on) noexcept { set_enabled(on); })
        .to_front();
  });
}

bool FreecamFeature::remote_freecam(std::string_view args, StringSink& out) noexcept {
  bool on = enabled;
  if (app::remote_toggle_flag("freecam", args, on, out))
    set_enabled(on);
  return true;
}

std::span<const app::FeatureVerb> FreecamFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("freecam", &FreecamFeature::remote_freecam)};
  return kVerbs;
}

}  // namespace gz::features
