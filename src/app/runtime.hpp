#pragma once

#include "core/types.hpp"
#include "game/build_info.hpp"

namespace gz::app {

struct RuntimeState {
  uptr main_base = 0;
  const game::BuildOffsets* build = nullptr;
  u32 frames_run = 0;
  bool started = false;
};

const RuntimeState& runtime_state() noexcept;

}  // namespace gz::app
