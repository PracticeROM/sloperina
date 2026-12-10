#pragma once

#include <variant>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/state_machine.hpp"
#include "core/types.hpp"

namespace gz::features {

class DiveTestFeature final : public app::Feature {
 public:
  constexpr DiveTestFeature() noexcept = default;

  std::string_view name() const noexcept override { return "divetest"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;

  void start_heights() noexcept;
  void start_moving() noexcept;
  void stop() noexcept { state_ = Idle{}; }
  bool active() const noexcept { return !std::holds_alternative<Idle>(state_); }

 private:
  struct Idle {};
  struct WaitSurface {
    bool moving = false;
    u32 idx = 0;
    u32 still_frames = 0;
  };
  struct Dropping {
    bool moving = false;
    u32 idx = 0;
    f32 start_y = 0.0f;
    f32 peak_vy = 0.0f;
    f32 min_y = 0.0f;
    FrameTimer timeout;
  };

  Vec3 base_pos_{};
  std::variant<Idle, WaitSurface, Dropping> state_{Idle{}};
};

extern constinit DiveTestFeature g_divetest;
inline DiveTestFeature& divetest_feature() noexcept { return g_divetest; }

}  // namespace gz::features
