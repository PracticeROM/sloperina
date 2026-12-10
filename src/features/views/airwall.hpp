#pragma once

#include <optional>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/types.hpp"

namespace gz::features {

struct AirwallQuery {
  f32 penetration = 0.0f;
  bool inside = false;
};

class AirwallFeature final : public app::Feature {
 public:
  constexpr AirwallFeature() noexcept = default;

  std::string_view name() const noexcept override { return "airwalls"; }
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_airwalls(std::string_view args, StringSink& out) noexcept;

  // Computes Link's current penetration depth against active map airwalls (used by W_AIRWALL).
  std::optional<AirwallQuery> query_at(std::string_view map_name, Vec3 pos) const noexcept;
  std::optional<AirwallQuery> query_link() const noexcept;

  bool shown = false;
  bool show_push = true;
  bool show_block = true;
  bool show_all = false;
  bool xray = false;
};

extern constinit AirwallFeature g_airwall;
inline AirwallFeature& airwall_feature() noexcept { return g_airwall; }

}  // namespace gz::features
