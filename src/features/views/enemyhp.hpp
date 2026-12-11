#pragma once

#include <array>

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

class EnemyHpFeature final : public app::Feature {
 public:
  constexpr EnemyHpFeature() noexcept = default;

  std::string_view name() const noexcept override { return "enemyhp"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_enemyhp(std::string_view args, StringSink& out) noexcept;

  bool shown = false;
  bool xray = false;

 private:
  // Each enemy's lost part as it drains: still for a moment after a hit, then easing out.
  struct TrackedEnemy {
    uptr actor = 0;
    i32 life = 0;
    f32 shown = 0.0f;  // the share the lost part reaches down from
    u64 hit = 0;       // ticks of the last hit, 0 once drained
    u64 seen = 0;      // ticks it was last drawn, 0 for a free slot
  };
  f32 drained(uptr actor, i32 life, i32 max_life, f32 share, u64 now) noexcept;
  std::array<TrackedEnemy, 32> tracked_{};
};

extern constinit EnemyHpFeature g_enemyhp;
inline EnemyHpFeature& enemyhp_feature() noexcept { return g_enemyhp; }

}  // namespace gz::features
