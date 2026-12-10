#pragma once

#include "platform/input.hpp"

namespace gz::test {

class FakeInput final : public platform::IInput {
 public:
  void set_buttons(u32 next_held) noexcept { next_held_ = next_held; }
  void set_sticks(platform::StickState s) noexcept { sticks_ = s; }

  void update() noexcept override {
    released_ = held_ & ~next_held_;
    pressed_ = next_held_ & ~held_;
    held_ = next_held_;
    fired_ = pressed_;
  }

  u32 held() const noexcept override { return held_; }
  u32 pressed() const noexcept override { return pressed_; }
  u32 released() const noexcept override { return released_; }
  u32 fired() const noexcept override { return fired_; }
  platform::StickState sticks() const noexcept override { return sticks_; }
  platform::ControllerKind controller() const noexcept override {
    return platform::ControllerKind::Pro;
  }
  platform::InputArbitrator& arbitrator() noexcept override { return arbitrator_; }
  const platform::InputArbitrator& arbitrator() const noexcept override { return arbitrator_; }

  bool blocked() const noexcept { return arbitrator_.block_game; }
  u32 hidden() const noexcept { return arbitrator_.hide_from_game; }

 private:
  u32 next_held_ = 0;
  u32 held_ = 0;
  u32 pressed_ = 0;
  u32 released_ = 0;
  u32 fired_ = 0;
  platform::StickState sticks_{};
  platform::InputArbitrator arbitrator_{};
};

}  // namespace gz::test
