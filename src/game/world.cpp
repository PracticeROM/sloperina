#include "game/world.hpp"

#include "game/env.hpp"
#include "game/offsets.hpp"

namespace gz::game {

uptr world_manager() noexcept {
  const auto& env = active_env();
  const auto wm = env.singleton(env ? u32{env.build->wm_ptr} : 0u);
  return wm ? wm->addr() : 0;
}

uptr world_clock() noexcept {
  const auto& env = active_env();
  return env.read_ptr(world_manager(), off::kWmClock);
}

std::optional<u32> world_time_seconds() noexcept {
  const auto& env = active_env();
  const uptr clock = world_clock();
  auto* get_time = env.virtual_fn<u32(uptr)>(clock, off::kClockGetTimeSlot);
  if (!get_time)
    return std::nullopt;
  const i32 t = static_cast<i32>(get_time(clock)) % static_cast<i32>(kDaySeconds);
  return static_cast<u32>(t < 0 ? t + static_cast<i32>(kDaySeconds) : t);
}

bool set_world_time_seconds(u32 seconds) noexcept {
  const auto& env = active_env();
  const uptr wm = world_manager();
  // (only a manager whose clock slot can be read, as the read)
  return wm && env.mem->is_mapped(wm + off::kWmClock, 8, platform::MemPerm::Read) &&
         env.call<void(uptr, u32)>(env.build->wm_set_time, wm, seconds % kDaySeconds);
}

}  // namespace gz::game
