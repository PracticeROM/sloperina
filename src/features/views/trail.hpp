#pragma once

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

// Cucco teleport trail: Link's path through the physics substeps of a switched-on cucco's
// teleport (its drowning's), drawn until the next. The patch's trail stub calls the function in
// main+trail_slot with each character body's new position while the slot is set.
class TrailFeature final : public app::Feature {
 public:
  constexpr TrailFeature() noexcept = default;

  std::string_view name() const noexcept override { return "trail"; }
  // At module init, as the frame hook goes in: the patch's trail site and slot checked.
  const char* on_module_init(uptr main_base) noexcept override;
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;

  // The patch's trail site is in place in this game version.
  bool available() const noexcept;
  // Each cucco's own switch: its teleports' trails recorded and drawn.
  bool own(uptr actor) const noexcept;
  void toggle(uptr actor) noexcept;
};

extern constinit TrailFeature g_trail;
inline TrailFeature& trail_feature() noexcept { return g_trail; }

}  // namespace gz::features
