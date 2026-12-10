#pragma once

#include <variant>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::features {

class RemakeFeature final : public app::Feature {
 public:
  constexpr RemakeFeature() noexcept = default;

  std::string_view name() const noexcept override { return "remake"; }
  void on_frame(bool menu_open) noexcept override;

  bool pending() const noexcept { return !std::holds_alternative<Idle>(state_); }
  bool start(int target_age) noexcept;

 private:
  struct Idle {};
  struct Starting {
    u32 start_frame = 0;
  };
  struct ThroughOther {
    u32 start_frame = 0;
    bool lost = false;
    u32 found_frame = 0;
  };
  struct ToTarget {
    u32 start_frame = 0;
    bool lost = false;
    u32 found_frame = 0;
  };
  struct PutBack {
    u32 start_frame = 0;
  };

  void start_load(int age, bool to_target) noexcept;
  void finish() noexcept;

  std::variant<Idle, Starting, ThroughOther, ToTarget, PutBack> state_{Idle{}};
  int target_age_ = 0;
  bool restore_clothes_ = false;
  FixedString<64> saved_tunic_{};
  FixedString<64> saved_boots_{};
  bool have_spot_ = false;
  Vec3 spot_{};
};

extern constinit RemakeFeature g_remake;
inline RemakeFeature& remake_feature() noexcept { return g_remake; }

}  // namespace gz::features
