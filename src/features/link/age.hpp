#pragma once

#include <string_view>

#include "app/feature.hpp"
#include "core/string.hpp"

namespace gz::features {

inline constexpr int kAgeNone = -1;
inline constexpr int kAgeChild = 0;
inline constexpr int kAgeAdult = 1;

class AgeFeature final : public app::Feature {
 public:
  constexpr AgeFeature() noexcept = default;

  std::string_view name() const noexcept override { return "age"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_age(std::string_view args, StringSink& out) noexcept;
  bool remote_reload(std::string_view args, StringSink& out) noexcept;

  int current() const noexcept;
  int wanted() const noexcept;
  void want(int age) noexcept;

  int override_age() const noexcept { return override_age_; }
  void set_override(int age) noexcept;
  void prepare_warp() noexcept;

  void set_child(bool child) noexcept;
  void reload_scene() noexcept;
  // The menus' "reload map": says so, reloads the map and closes the menu so it can be watched.
  void reload_map() noexcept;
  bool reload_map_as(int age) noexcept;
  bool warp_to_silent(std::string_view map_name, std::string_view last_start,
                      bool have_pos) noexcept;
  bool map_has_version(std::string_view map_name, int age) const noexcept;

 private:
  void apply_age(int age) noexcept;
  void remember_age(int current_age) noexcept;
  void hold_override(bool on) noexcept;
  void force_age(int age, int current_age) noexcept;
  void override_age_frame() noexcept;

  int wanted_age_ = kAgeNone;
  int override_age_ = kAgeNone;
  bool holding_override_ = false;
  u32 hold_started_ = 0;
  u32 hold_reserved_ = 0;

  int override_idx_ = 0;
  int undo_age_ = kAgeNone;
  FixedString<64> undo_tunic_{};
  FixedString<64> undo_boots_{};
};

extern constinit AgeFeature g_age;
inline AgeFeature& age_feature() noexcept { return g_age; }

}  // namespace gz::features
