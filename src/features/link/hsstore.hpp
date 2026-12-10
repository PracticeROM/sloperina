#pragma once

#include <optional>

#include "app/feature.hpp"
#include "core/math.hpp"

namespace gz::features {

struct HookshotState {
  bool active = false;
  bool stored = false;
  u8 hook_state = 0;
  Vec3 aim_pos{};
};

class HsStoreFeature final : public app::Feature {
 public:
  constexpr std::string_view name() const noexcept override { return "hsstore"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_hsstore(std::string_view args, StringSink& out) noexcept;

  std::optional<HookshotState> read_state() const noexcept;
  std::optional<Vec3> hook_pos() const noexcept;
  bool hook_shown() const noexcept { return show_overlay && has_hook_pos_; }

  bool show_overlay = false;
  bool force_storage = false;

 private:
  bool prev_active_ = false;
  bool has_hook_pos_ = false;
  Vec3 last_hook_pos_{};
  Vec3 furthest_pos_{};
  bool has_furthest_ = false;
};

extern constinit HsStoreFeature g_hsstore;
inline HsStoreFeature& hsstore_feature() noexcept { return g_hsstore; }

}  // namespace gz::features
