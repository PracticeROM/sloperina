#pragma once

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/types.hpp"

namespace gz::features {

class AirwallFeature final : public app::Feature {
 public:
  constexpr AirwallFeature() noexcept = default;

  std::string_view name() const noexcept override { return "airwalls"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_airwalls(std::string_view args, StringSink& out) noexcept;

  // Link in the ticked walls (the air wall watch and the menu's link row): "no walls here",
  // "outside" or "inside 0.12, out sideways".
  void link_text(StringSink& out) const noexcept;

  bool shown = false;
  bool show_push = true;
  bool show_block = true;
  bool show_all = false;
  bool xray = false;
};

extern constinit AirwallFeature g_airwall;
inline AirwallFeature& airwall_feature() noexcept { return g_airwall; }

}  // namespace gz::features
