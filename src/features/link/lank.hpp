#pragma once

#include <span>

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

inline constexpr int kLankChild = 0;
inline constexpr int kLankAdult = 1;

inline constexpr int kLankModeOff = 0;
inline constexpr int kLankModeLank = 1;
inline constexpr int kLankModeLonk = 2;

// Pure BYML string-table patcher for Player_{Child,Adult} AnimationParam.
// Returns count of prefixes changed (>= 0), or -1 if `data` is not the expected table.
i32 lank_swap_names(std::span<u8> data, int age, bool on) noexcept;

class LankFeature final : public app::Feature {
 public:
  constexpr std::string_view name() const noexcept override { return "lank"; }
  const char* on_module_init(uptr main_base) noexcept override;
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_lank(std::string_view args, StringSink& out) noexcept;

  // Derived from the persisted flags, so a settings load is always reflected.
  int mode_chosen() const noexcept {
    return lank_enabled ? kLankModeLank : (lonk_enabled ? kLankModeLonk : kLankModeOff);
  }
  void mode_choose(int mode) noexcept;
  int mode_applied() const noexcept { return applied_; }
  bool apply() noexcept;

  bool lank_enabled = false;
  bool lonk_enabled = false;

 private:
  int applied_ = kLankModeOff;
  bool set_override_ = false;
};

extern constinit LankFeature g_lank;
inline LankFeature& lank_feature() noexcept { return g_lank; }

}  // namespace gz::features
