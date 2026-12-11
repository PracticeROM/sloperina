#pragma once

#include <array>
#include <optional>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/types.hpp"

namespace gz::features {

// debug > free camera. With the menu closed: left stick moves along the view, right stick looks,
// d-up / d-down rise and sink, ZR / ZL zoom (in and out along the view), X held is faster, A goes
// back to Link (behind him, looking at him), R3 hides the controls bar, L3 hands the controller to
// Link and back (the game gets it but for L3 and R3), Y follows Link, B turns it off. The game sees
// no input meanwhile (but while Link has the controller). The actor placer steers it too
// (steer_begin .. steer_end): it turns it on if it wasn't, and gives it back afterwards.
class FreecamFeature final : public app::Feature {
 public:
  constexpr FreecamFeature() noexcept = default;

  std::string_view name() const noexcept override { return "freecam"; }
  void on_frame(bool menu_open) noexcept override;
  void on_input(platform::InputArbitrator& arb) noexcept override;
  void on_ui_frame(render::CpuUiFrame& ui) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_freecam(std::string_view args, StringSink& out) noexcept;

  // On or off; false when it couldn't go on (no camera, or not one known).
  bool set_enabled(bool on) noexcept;
  // Where the camera is, while on.
  std::optional<Vec3> eye() const noexcept;

  // The actor placer's view: on (quietly) if it wasn't, the eye and look-at as they are now.
  bool steer_begin(std::array<f64, 3>& eye_now, std::array<f64, 3>& at_now) noexcept;
  bool steering() const noexcept { return enabled && steered_; }
  void steer(const std::array<f64, 3>& eye_to, const std::array<f64, 3>& at_to) noexcept;
  // Off again, or flying on from the placer's view if it was on before.
  void steer_end() noexcept;

  bool enabled = false;
  bool control_link = false;
  bool follow_link = false;
  // R3: the free camera's, the explorer's and the actor placer's own drawing hidden.
  bool ui_hidden = false;

 private:
  enum class Ui : u8 { None, LinkControl, Full };

  bool start(bool quiet) noexcept;
  void stop(bool quiet) noexcept;
  void set_link_control(bool on) noexcept;
  void back_to_link() noexcept;
  void follow_frame() noexcept;
  void keep_follow_off() noexcept;
  void look_from_angles() noexcept;
  void push_view() noexcept;

  std::array<f64, 3> eye_{};
  std::array<f64, 3> at_{};
  std::array<f64, 3> follow_off_{};
  f32 yaw_ = 0.0f;
  f32 pitch_ = 0.0f;
  bool steered_ = false;
  bool steer_was_on_ = false;
  u32 held_before_ = ~0u;  // a press is a button that wasn't held (all, after the menu or turning on)
  Ui ui_ = Ui::None;
  bool link_frame_ = false;  // this frame went through with the controller Link's
};

extern constinit FreecamFeature g_freecam;
inline FreecamFeature& freecam_feature() noexcept { return g_freecam; }

}  // namespace gz::features
