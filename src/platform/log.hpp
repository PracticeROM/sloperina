#pragma once

#include <span>
#include <string_view>

#include "core/types.hpp"

namespace gz::platform {

inline constexpr usize kLogLines = 128;
inline constexpr usize kLogLineLen = 96;
inline constexpr usize kLogPendingCap = 32768;

// Unformatted output safe before SDK initialization (module init).
void log_raw(std::string_view msg) noexcept;

// Formatted log: writes to svcOutputDebugString, the 128-line UI ring buffer,
// and the spinlocked 32 KiB pending-file buffer stamped with [sec.ms f<frame>].
void log_printf(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2)));

// Returns line `index` from the in-memory ring buffer (0 = newest); empty if out of range / unset.
std::string_view log_line(usize index) noexcept;

// Drains up to `out.size()` bytes of pending timestamped lines for flushing to log.txt.
usize log_take_pending(std::span<char> out) noexcept;

// Registers an optional frame-counter provider (keeps Layer 1 decoupled from Layer 2).
void log_set_frame_counter(u32 (*provider)() noexcept) noexcept;

}  // namespace gz::platform
