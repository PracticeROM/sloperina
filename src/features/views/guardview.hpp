#pragma once

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

// Where the security guards see Link, on the ground round each, coloured by what each is doing,
// and the paths they patrol.
class GuardViewFeature final : public app::Feature {
 public:
  constexpr GuardViewFeature() noexcept = default;

  std::string_view name() const noexcept override { return "guardview"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_guardview(std::string_view args, StringSink& out) noexcept;

  enum Part : int { kVision, kPath };

  // An actor with a SecurityGuardParam of its own.
  bool is_guard(uptr actor) const noexcept;
  // A guard, or an actor the layout links to a rail (a townsperson, a dog, a platform).
  bool has_path(uptr actor) const noexcept;
  // How many rails the layout links to the actor.
  usize rails_of(uptr actor) const noexcept;
  // Each actor's own switches (the actor browser's options), forgotten when it goes.
  bool own(uptr actor, Part what) const noexcept;
  void toggle(uptr actor, Part what) noexcept;
  // The menu's switch is on, or an actor's own.
  bool active() const noexcept;

  // The menu's line: how many guards are near and what they're doing.
  void status_text(StringSink& out) const noexcept;

  bool shown = false;
  bool show_rails = true;
};

extern constinit GuardViewFeature g_guardview;
inline GuardViewFeature& guardview_feature() noexcept { return g_guardview; }

}  // namespace gz::features
