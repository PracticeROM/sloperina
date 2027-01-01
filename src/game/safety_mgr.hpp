#pragma once

#include <optional>
#include <string_view>

#include "core/containers.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "game/build_info.hpp"
#include "platform/memory.hpp"

namespace gz::game {

enum class SafetyFlag : u16 {
  Minigame = 1u << 0,
  Active = 1u << 3,
  CheckArea = 1u << 5,
  DisableSave = 1u << 6,
  DisableWarp = 1u << 7,
  DisableAutoPlacement = 1u << 8,
  DisableTreasureBox = 1u << 9,
  DisableGrab = 1u << 10,
  DisableBoot = 1u << 11,
  DisableTime = 1u << 12,
  SaveWhenEnd = 1u << 13,
  DisableLoadingPause = 1u << 14,
  NoTempSaveError = 1u << 15,
};

using SafetyFlags = BitFlags<SafetyFlag>;

struct SafetyState {
  uptr manager = 0;
  SafetyFlags flags{};
  u32 name_hash = 0;
};

struct SafetyAddresses {
  uptr flags_addr = 0;
  uptr name_hash_addr = 0;
};

enum class SaveUnlock : u8 { Cleared, NoLock, Unavailable, WriteFailed, Unconfirmed };

// Clear only the active scene's DisableSave bit, once. Never request a save.
[[nodiscard]] SaveUnlock unlock_saving() noexcept;

// Finds GameSafetyMgr in SceneMgr's current scene components by vtable (explicit IMemory overload).
std::optional<SafetyState> read_safety_state(platform::IMemory& mem, uptr main_base,
                                             const BuildOffsets& build) noexcept;

// Returns addresses of flags (+0x50) and name_hash (+0x54) for debug > memory.
std::optional<SafetyAddresses> safety_addresses() noexcept;

// Ends the safety section, active or about to start, as the game's own events do: the manager's next
// update lifts what it disabled, and may ask for an autosave (SaveWhenEnd). False if there is none.
bool end_safety_section() noexcept;

// Looks up one of the 28 RSDB GameSafetySetting names by MurmurHash3_32 hash.
std::string_view safety_setting_name(u32 name_hash) noexcept;

// Formats active safety flags as short words ("on save warp grab time") or "0".
void safety_flags_text(SafetyFlags flags, StringSink& out) noexcept;

}  // namespace gz::game
