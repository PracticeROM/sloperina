#pragma once

#include <optional>

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

class TimeOfDayFeature final : public app::Feature {
 public:
  constexpr TimeOfDayFeature() noexcept = default;

  std::string_view name() const noexcept override { return "time"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_time(std::string_view args, StringSink& out) noexcept;

  uptr time_address() const noexcept;
  std::optional<f32> get_seconds() const noexcept;
  bool set_seconds(f32 seconds) noexcept;

  bool frozen = false;

 private:
  f32 frozen_seconds_ = 12.0f * 3600.0f;
  bool has_frozen_ = false;
  u32 frames_ = 0;
};

extern constinit TimeOfDayFeature g_tod;
inline TimeOfDayFeature& timeofday_feature() noexcept { return g_tod; }

}  // namespace gz::features
