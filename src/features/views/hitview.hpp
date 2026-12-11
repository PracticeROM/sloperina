#pragma once

#include <array>

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

// The parts of the hitboxes view, each drawn off, outlined or filled.
enum HitPart : usize {
  kHitAttack = 0,
  kHitBump,
  kHitInvincible,
  kHitHurt,
  kHitPickup,
  kHitParts,
};

enum HitStyle : i32 {
  kHitOff = 0,
  kHitOutline = 1,
  kHitFill = 2,
};

class HitViewFeature final : public app::Feature {
 public:
  constexpr HitViewFeature() noexcept = default;

  std::string_view name() const noexcept override { return "hitview"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_hitlist(std::string_view args, StringSink& out) noexcept;
  bool remote_hitparts(std::string_view args, StringSink& out) noexcept;
  bool remote_hitview(std::string_view args, StringSink& out) noexcept;

  bool active() const noexcept;
  // Each actor's own switches (the actor browser's options): its parts shown whatever the menu
  // says; forgotten when it goes.
  bool own(uptr actor, usize part) const noexcept;
  void toggle(uptr actor, usize part) noexcept;
  // The parts the actor has bodies for (a bit a part), looked at again every 30 frames.
  u8 parts_of(uptr actor) noexcept;
  void status_text(StringSink& out) const noexcept;

  bool shown = false;
  std::array<i32, kHitParts> style{kHitFill, kHitFill, kHitFill, kHitFill, kHitFill};
  bool guard = true;
  bool link_only = false;
  bool xray = false;
};

extern constinit HitViewFeature g_hitview;
inline HitViewFeature& hitview_feature() noexcept { return g_hitview; }

}  // namespace gz::features
