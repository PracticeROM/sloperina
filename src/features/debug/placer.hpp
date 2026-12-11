#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::platform {
struct StickState;
}

namespace gz::features {

enum class PlacerMode : u8 {
  Off = 0,
  Place,
  Look,
  Explore,
};

// The kinds of actor d-left/right step through while browsing.
enum PlacerKind : int { kPlacerAll = 0, kPlacerEnemies, kPlacerNpcs, kPlacerObjects, kPlacerKinds };
inline constexpr std::array<std::string_view, kPlacerKinds> kPlacerKindNames = {
    "all kinds", "enemies", "npcs", "objects"};

// The free camera looks down on a spot on the ground, marked by a beam and a ring. The left stick
// moves the spot over the ground, the right stick swings the camera round it.
//   Place:   A makes the chosen actor at the spot, L / R turn it.
//   Look:    d-left/right step through the actors of a kind near the spot, L / R change the kind,
//            A takes Link to the actor (or the spot), Y kills it.
//   Explore: d-left/right step through the map's dungeon rooms, grottos and interiors, L / R
//            change the kind, A takes Link there, Y turns taking Link into rooms on or off.
class PlacerFeature final : public app::Feature {
 public:
  constexpr PlacerFeature() noexcept = default;

  std::string_view name() const noexcept override { return "placer"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_ui_frame(render::CpuUiFrame& ui) noexcept override;
  bool wants_world_freeze() const noexcept override { return mode != PlacerMode::Off; }
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_placer(std::string_view args, StringSink& out) noexcept;

  bool start(PlacerMode m, std::string_view actor_name = {}) noexcept;
  bool explore() noexcept;
  bool look(int kind) noexcept;
  void stop() noexcept;

  // Browsing: the actor locked on to or under the beam (0: none, or not browsing).
  uptr selected() const noexcept;
  // The beam's spot on the ground while the placer is on.
  std::optional<Vec3> spot() const noexcept;

  PlacerMode mode = PlacerMode::Off;
  // Exploring: going to a dungeon room takes Link into it, which wakes its actors.
  bool take_link = true;
  // debug > actors > look at: the kind browsing starts with.
  int look_kind = kPlacerAll;
  FixedString<64> spawn_actor{};

 private:
  struct PanelText;

  const char* mode_text() const noexcept;
  bool press_frame(u32 pressed) noexcept;
  bool move_frame(const platform::StickState& st, u32 held, u32 pressed) noexcept;
  void aim_frame(u32 pressed, bool moved) noexcept;
  uptr describe_under(PanelText& t) noexcept;
  void describe_list(PanelText& t) noexcept;
  usize fill_panel(render::CpuUiFrame& ui, const PanelText& t, uptr at) noexcept;
  void fill_guide(render::CpuUiFrame& ui, bool has_opts) const noexcept;
};

extern constinit PlacerFeature g_placer;
inline PlacerFeature& placer_feature() noexcept { return g_placer; }

}  // namespace gz::features
