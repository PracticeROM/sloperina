#pragma once

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/types.hpp"

namespace gz::features {

class FreecamFeature final : public app::Feature {
 public:
  constexpr FreecamFeature() noexcept = default;

  std::string_view name() const noexcept override { return "freecam"; }
  void on_frame(bool menu_open) noexcept override;
  void on_input(platform::InputArbitrator& arb) noexcept override;
  bool wants_world_freeze() const noexcept override { return enabled && !control_link; }
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_freecam(std::string_view args, StringSink& out) noexcept;

  void set_enabled(bool on) noexcept;

  bool enabled = false;
  bool control_link = false;
  bool follow_link = false;
  bool hide_ui = false;
  f32 move_speed = 0.6f;

 private:
  void snap_behind_link() noexcept;

  f32 yaw_ = 0.0f;
  f32 pitch_ = 0.0f;
  Vec3 follow_offset_{};
  u32 prev_buttons_ = 0;
};

extern constinit FreecamFeature g_freecam;
inline FreecamFeature& freecam_feature() noexcept { return g_freecam; }

}  // namespace gz::features
