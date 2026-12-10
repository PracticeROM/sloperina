#pragma once

#include "core/types.hpp"

namespace gz {

// Helper for std::visit over std::variant state machines.
template <typename... Ts>
struct Overloaded : Ts... {
  using Ts::operator()...;
};

// Simple frame countdown timer for multi-frame state machines.
struct FrameTimer {
  u32 remaining = 0;

  constexpr void start(u32 frames) noexcept { remaining = frames; }
  constexpr void reset() noexcept { remaining = 0; }
  constexpr bool expired() const noexcept { return remaining == 0; }

  constexpr bool tick() noexcept {
    if (remaining > 0)
      --remaining;
    return remaining == 0;
  }
};

}  // namespace gz
