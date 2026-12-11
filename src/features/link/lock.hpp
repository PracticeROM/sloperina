#pragma once

#include "app/feature.hpp"
#include "core/string.hpp"
#include "game/patch_abi.hpp"

namespace gz::features {

class LockFeature final : public app::Feature {
 public:
  constexpr LockFeature() noexcept = default;

  std::string_view name() const noexcept override { return "lock"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_lock(std::string_view args, StringSink& out) noexcept;

  // Temporary XYZ lock while a position load settles; cleared when done.
  void hold_set(bool on) noexcept;
  bool available() const noexcept;

  constexpr u64 compute_mask() const noexcept {
    u64 bits = 0;
    const bool lx = lock_x || hold_;
    const bool ly = lock_y || hold_;
    const bool lz = lock_z || hold_;
    if (lx) bits |= (1ull << game::kLockBitX);
    if (ly) bits |= (1ull << game::kLockBitY);
    if (lz) bits |= (1ull << game::kLockBitZ);
    if (lx || ly || lz) bits |= (1ull << game::kLockBitCollision);
    if (no_void_outs) bits |= (1ull << game::kPatchBitNoVoid);
    return bits;
  }

  bool lock_x = false;
  bool lock_y = false;
  bool lock_z = false;
  bool no_void_outs = false;

 private:
  void sync_slot() noexcept;

  bool hold_ = false;
  FixedString<64> lock_map_{};  // the map the first axis lock was set in
  bool lock_map_set_ = false;
};

extern constinit LockFeature g_lock;
inline LockFeature& lock_feature() noexcept { return g_lock; }

}  // namespace gz::features
