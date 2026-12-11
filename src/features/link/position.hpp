#pragma once

#include <string_view>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/string.hpp"

namespace gz::features {

class PositionFeature final : public app::Feature {
 public:
  constexpr PositionFeature() noexcept = default;

  std::string_view name() const noexcept override { return "position"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_place(std::string_view args, StringSink& out) noexcept;
  bool remote_pos(std::string_view args, StringSink& out) noexcept;

  bool save_now() noexcept;  // false: Link not found
  bool load_now() noexcept;
  void set_saved(f64 x, f64 y, f64 z, f64 facing_degrees) noexcept;
  bool goto_pos(f64 x, f64 y, f64 z) noexcept;
  bool goto_pos_quiet(f64 x, f64 y, f64 z) noexcept;

  bool busy() const noexcept { return pending_ || settle_ > 0; }
  bool has_saved() const noexcept { return saved_; }
  Vec3 saved_pos() const noexcept {
    return {static_cast<f32>(slot_.x), static_cast<f32>(slot_.y), static_cast<f32>(slot_.z)};
  }

  struct Slot {
    f64 x = 0.0;
    f64 y = 0.0;
    f64 z = 0.0;
    f64 fx = 0.0;
    f64 fz = 0.0;
    FixedString<64> map{};
  };
  struct SlotCopy {
    Slot slot{};
    bool saved = false;
  };
  // The save slot as it is, and puts it back (a load in progress keeps its own target).
  SlotCopy copy_slot() const noexcept { return {slot_, saved_}; }
  void restore_slot(const SlotCopy& c) noexcept {
    slot_ = c.slot;
    saved_ = c.saved;
  }

 private:

  bool in_saved_map() const noexcept;
  bool write_saved() noexcept;
  bool link_there() const noexcept;
  void face_saved() noexcept;
  void settle_done() noexcept;
  void settle_step() noexcept;

  Slot slot_{};
  Slot active_{};
  bool saved_ = false;
  bool pending_ = false;
  bool quiet_ = false;
  i32 settle_ = 0;
  i32 writes_ = 0;
};

extern constinit PositionFeature g_position;
inline PositionFeature& position_feature() noexcept { return g_position; }

}  // namespace gz::features
