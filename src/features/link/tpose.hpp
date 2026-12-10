#pragma once

#include "app/feature.hpp"

namespace gz::features {

class TPoseFeature final : public app::Feature {
 public:
  constexpr TPoseFeature() noexcept = default;

  std::string_view name() const noexcept override { return "tpose"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_tpose(std::string_view args, StringSink& out) noexcept;

  // Sets the bone at once; turning it off also clears a t-pose the game made.
  void set(bool on) noexcept;

  bool enabled = false;

 private:
  void apply() noexcept;
};

extern constinit TPoseFeature g_tpose;
inline TPoseFeature& tpose_feature() noexcept { return g_tpose; }

}  // namespace gz::features
