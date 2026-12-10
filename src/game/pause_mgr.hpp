#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "core/hash.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::game {

inline constexpr u32 kPauseGame = "GamePause"_mmh3;  // the pause screen & item wheel
inline constexpr u32 kPauseDebug = "DebugPause"_mmh3;

// Computes a pause type ID from its name (MurmurHash3) or hex string ("0x..."); 0 if invalid.
u32 pause_id(std::string_view name_or_hex) noexcept;

// Returns the request count (excluding bit 31) for `id`, or std::nullopt if unavailable.
std::optional<i32> pause_count(u32 id) noexcept;

// Adds `delta` to `id`'s request count (clamped >= 0) and updates the manager's combined masks.
bool pause_add(u32 id, i32 delta) noexcept;

// Freezes the world while keeping camera/view running (DebugPause + third-word view bit 0x2).
bool pause_freeze(bool on) noexcept;

// Overrides the three mask words for `id`; optionally returns previous masks in `prev_out`.
bool pause_set_masks(u32 id, std::array<u32, 3> masks,
                     std::array<u32, 3>* prev_out = nullptr) noexcept;

// Formats all 20 pause types and their counts into `out` (for remote "pausetype").
void pause_list(StringSink& out) noexcept;

}  // namespace gz::game
