#pragma once

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/string.hpp"

namespace gz::features {

// Knocks Link over the way a bomb does: his hit's level is set to a huge hit for a few frames until
// the game's own reaction starts (findings/link-actions.md).
class RagdollFeature final : public app::Feature {
 public:
  constexpr std::string_view name() const noexcept override { return "ragdoll"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_ragdoll(std::string_view args, StringSink& out) noexcept;

  bool known() const noexcept;
  // A reaction we forced is on, or the hit is still being forced.
  bool active() const noexcept { return active_ || forcing_ > 0; }
  // Starts it (false with a notice when it can't), or takes back a hit not yet taken.
  bool set(bool on) noexcept;

  struct Held {
    uptr actor = 0;
    uptr player = 0;
    uptr controller = 0;
  };

 private:
  bool force_hit() noexcept;
  void unforce() noexcept;
  void record(const Held& l) noexcept;
  void carry_momentum(const Held& l, u32 reaction) noexcept;

  bool active_ = false;
  i32 forcing_ = 0;  // frames left to see the forced hit take; 0: not forcing
  Held held_{};
  uptr forced_hit_ = 0;
  u8 forced_old_ = 0;
  u32 last_reaction_ = 0;
  u32 last_state_ = 0;
  bool last_ground_ = false;
  bool rec_have_ = false;
  u32 rec_reaction_ = 0;
  Vec3 pre_velocity_{};  // Link's body velocity the last frame before the game took the hit
  bool have_pre_ = false;
  i32 carry_ = 0;
  i32 trace_ = 0;
  FixedString<64> map_{};
};

extern constinit RagdollFeature g_ragdoll;
inline RagdollFeature& ragdoll_feature() noexcept { return g_ragdoll; }

}  // namespace gz::features
