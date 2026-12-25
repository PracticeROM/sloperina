#pragma once

#include <optional>

#include "core/types.hpp"

namespace gz::game {

inline constexpr u32 kDaySeconds = 86400;

// The WorldManager singleton ([[main+wm_ptr]]), or 0.
uptr world_manager() noexcept;
// Its clock object (off::kWmClock), or 0.
uptr world_clock() noexcept;
// Time of day in seconds since midnight, via the clock's GetTime (vtable off::kClockGetTimeSlot).
std::optional<u32> world_time_seconds() noexcept;
// Sets the time of day (wraps into [0, kDaySeconds)).
bool set_world_time_seconds(u32 seconds) noexcept;

}  // namespace gz::game
