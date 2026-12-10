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
  struct TrackedEnemy {
    uptr actor = 0;
    i32 last_hp = 0;
    f32 trail_frac = 1.0f;
    u32 stale = 0;
  };
  std::array<TrackedEnemy, 32> tracked_{};
};

extern constinit EnemyHpFeature g_enemyhp;
inline EnemyHpFeature& enemyhp_feature() noexcept { return g_enemyhp; }

}  // namespace gz::features
