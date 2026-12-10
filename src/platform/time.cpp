#include "platform/time.hpp"

#include "platform/nn_sdk.hpp"
#include "platform/svc.hpp"

namespace gz::platform {

std::optional<CalendarTime> now_calendar() noexcept {
  if (!nn::time::IsInitialized())
    return std::nullopt;
  nn::time::PosixTime posix{};
  if (nn::time::StandardUserSystemClock::GetCurrentTime(&posix) != 0)
    return std::nullopt;
  nn::time::CalendarTime cal{};
  nn::time::CalendarAdditionalInfo info{};
  if (nn::time::ToCalendarTime(&cal, &info, posix) != 0)
    return std::nullopt;
  return CalendarTime{
      .year = cal.year,
      .month = cal.month,
      .day = cal.day,
      .hour = cal.hour,
      .minute = cal.minute,
      .second = cal.second,
  };
}

u64 monotonic_ticks() noexcept { return svc::tick(); }

u64 tick_frequency() noexcept { return svc::tick_freq(); }

u64 ticks_to_ms(u64 ticks) noexcept {
  const u64 freq = svc::tick_freq();
  if (freq == 0)
    return 0;
  return (ticks / freq) * 1000ull + ((ticks % freq) * 1000ull) / freq;
}

u64 monotonic_ms() noexcept { return ticks_to_ms(svc::tick()); }

}  // namespace gz::platform
