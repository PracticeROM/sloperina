#pragma once

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

// Dive test (debug > tests): how deep Link goes into water by how he falls in.
//
// Started with Link swimming at the surface where the drops should land (and facing open water:
// the moving test sends him that way). It takes the surface's height there (Link held still for a
// moment), then, for each drop in the test's list (twice each), puts him that far above the surface
// with no vertical speed, and the drop's speed the way he faces (his physics record, as save / load
// position do), lets him fall, and logs how long he fell, his speeds going in, the deepest he got
// and how far he went sideways. Choosing either test again stops it. It waits while the menu, the
// placer or the free camera has the controls.
class DiveTestFeature final : public app::Feature {
 public:
  enum Test : int { kHeights = 0, kMoving, kTests };

  constexpr DiveTestFeature() noexcept = default;

  std::string_view name() const noexcept override { return "divetest"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;

  void toggle(int which) noexcept;
  bool running() const noexcept { return state_ != State::Off; }

 private:
  enum class State : u8 { Off, Find, Surface, Fall, Under };

  void stop(const char* why) noexcept;
  void start_surface() noexcept;
  void drop() noexcept;
  void next_drop() noexcept;
  f32 seconds_since(u64 t) const noexcept;

  State state_ = State::Off;
  int test_ = kHeights;
  int step_ = 0;  // the drop: drops[step / runs], run step % runs
  f64 ax_ = 0.0, az_ = 0.0, surface_ = 0.0;
  f64 fx_ = 0.0, fz_ = 1.0;
  u64 since_ = 0;
  f32 still_min_ = 0.0f, still_max_ = 0.0f;
  f64 still_sum_ = 0.0;
  int still_n_ = 0;
  f32 last_vy_ = 0.0f, last_vh_ = 0.0f;
  f32 entry_vy_ = 0.0f, entry_vh_ = 0.0f, fall_s_ = 0.0f;
  f32 deepest_y_ = 0.0f, deepest_s_ = 0.0f, peak_down_ = 0.0f, deepest_far_ = 0.0f;
};

extern constinit DiveTestFeature g_divetest;
inline DiveTestFeature& divetest_feature() noexcept { return g_divetest; }

}  // namespace gz::features
