#pragma once

#include "app/feature.hpp"
#include "core/string.hpp"

namespace gz::features {

// AutoSaveMgr's two save-position slots drawn in the world, where a load would put Link, and
// where putting the ocarina away would move slot B.
class SavePosFeature final : public app::Feature {
 public:
  constexpr SavePosFeature() noexcept = default;

  std::string_view name() const noexcept override { return "savepos"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;

  bool shown = false;
  bool load = true;
};

extern constinit SavePosFeature g_savepos;
inline SavePosFeature& savepos_feature() noexcept { return g_savepos; }

// What AutoSaveMgr says Link is doing ("Move", "EvtTalk", ...); false (and empty) if unreadable.
bool savepos_link_state(FixedString<32>& out) noexcept;

}  // namespace gz::features
