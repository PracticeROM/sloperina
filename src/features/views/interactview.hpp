#pragma once

#include <array>
#include <optional>

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

// Interaction ranges (findings/actors.md): where Link can talk to or act on the actors near him, drawn on
// the ground round each.
class InteractViewFeature final : public app::Feature {
 public:
  // kRadius: where A works; kZTarget: the further reach while Z-targeting; kBreak: where each holds
  // to once taken up (dashed); kDoor: a swinging door's held-open half disc.
  enum Part : u8 { kRadius, kZTarget, kBreak, kDoor, kParts };

  constexpr InteractViewFeature() noexcept = default;

  std::string_view name() const noexcept override { return "interactview"; }
  void on_frame(bool menu_open) noexcept override;
  void on_overlay(render::Overlay3D& ov) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_doortimer(std::string_view args, StringSink& out) noexcept;
  bool remote_interactview(std::string_view args, StringSink& out) noexcept;

  // An actor Link can talk to or act on (the game's files say so), and which parts it has.
  bool has(uptr actor) const noexcept;
  bool has_part(uptr actor, Part part) const noexcept;
  bool is_door(uptr actor) const noexcept;
  // Each actor's own switches (the actor browser's options), forgotten when it goes.
  bool own(uptr actor, Part part) const noexcept;
  void toggle(uptr actor, Part part) noexcept;
  // The menu's switch is on, or an actor's own.
  bool active() const noexcept;
  // "talk", "check, open door": what A does near it.
  void actions(uptr actor, StringSink& out) const noexcept;
  // "talk radius", "z-target talk", "target break line"...: by its first action.
  void part_label(uptr actor, Part part, StringSink& out) const noexcept;

  // "6 near   A: Npc_Foo", "nothing to talk to near", "off".
  void status_text(StringSink& out) const noexcept;

  // The door close watch: the door it's for (0: none; found again after a memfile load), and its
  // value: frames left before the door shuts (135 while it's held open), "closed" with no count.
  void door_watch(uptr door) noexcept;
  uptr door_watched() const noexcept;
  void door_text(StringSink& out) const noexcept;
  std::optional<uptr> door_close_address() const noexcept;
  // Opens it by itself (as an NPC does), wherever Link is.
  bool door_open(uptr door) noexcept;
  // Shuts it now, even with someone holding it open.
  void door_close_now(uptr door) noexcept;
  // Its panel turned from shut, degrees; -1 without a Root bone.
  f32 door_angle(uptr door) const noexcept;
  // 1 open, 0 shut, -1 unknown.
  int door_is_open(uptr door) const noexcept;

  bool shown = false;
  std::array<bool, kParts> parts = {true, true, true, true};
  bool xray = false;
};

extern constinit InteractViewFeature g_interactview;
inline InteractViewFeature& interactview_feature() noexcept { return g_interactview; }

}  // namespace gz::features
