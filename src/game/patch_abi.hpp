#pragma once

#include <string_view>

#include "core/types.hpp"

namespace gz::game {

// Shared between the NSO module and host/mkips: the module only installs its frame hook
// when the patch marker in main matches kPatchVersion and the running game's revision.
inline constexpr u32 kPatchVersion = 7;  // 6: no-void stub; 7: trail stub
inline constexpr char kPatchMarker[8] = {'O', 'O', 'T', 'G', 'Z', '\0', '\0', '\0'};
inline constexpr u32 kStubOffset = 0x40;
inline constexpr u32 kStoresOffset = 0x80;
inline constexpr u32 kNoVoidOffset = 0x200;
inline constexpr u32 kTrailOffset = 0x240;
inline constexpr u32 kTrailOriginalInsn = 0x6D010F44u;  // stp d4, d3, [x26, #0x10]

// Bit indices in main+lock_slot (8-byte word in main's bss).
inline constexpr u32 kLockBitX = 0;
inline constexpr u32 kLockBitY = 1;
inline constexpr u32 kLockBitZ = 2;
inline constexpr u32 kLockBitCollision = 3;
inline constexpr u32 kPatchBitNoVoid = 4;

// Event request parameter types.
inline constexpr u32 kEventParamString = 1;
inline constexpr u32 kEventParamBool = 4;

}  // namespace gz::game
