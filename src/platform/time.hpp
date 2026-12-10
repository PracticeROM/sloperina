#pragma once

#include <optional>

#include "core/types.hpp"

namespace gz::platform {

struct CalendarTime {
  i16 year = 0;
  i8 month = 0;
  i8 day = 0;
  i8 hour = 0;
  i8 minute = 0;
  i8 second = 0;
};

// Queries the console's wall clock via nn::time (returns std::nullopt if uninitialized or unavailable).
std::optional<CalendarTime> now_calendar() noexcept;

// Monotonic hardware tick counter (cntpct_el0) and frequency (cntfrq_el0).
u64 monotonic_ticks() noexcept;
u64 tick_frequency() noexcept;
u64 ticks_to_ms(u64 ticks) noexcept;
u64 monotonic_ms() noexcept;

}  // namespace gz::platform
