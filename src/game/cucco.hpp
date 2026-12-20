#pragma once

#include <string_view>

#include "core/types.hpp"

namespace gz::game {

// What the game calls a Cucco and how its drowning is laid out, for the memfiles and the drown view.

inline bool is_cucco_name(std::string_view name) noexcept {
  return name.starts_with("Animal_Cucco") || name.starts_with("Animal_SuperCucco");
}

// The module of a Cucco's action AI that runs its drowning (the name its file starts with), and the
// module's SelectorGenericFrameCounter nodes by their index in the file (FINDINGS 9.47).
inline constexpr std::string_view kCuccoDrownModule = "Kokko.action.interruptdrown.module";
inline constexpr u16 kCuccoNodeInWater = 35;   // 30 in the water first
inline constexpr u16 kCuccoNodeLook = 125;     // up to 120 turning to the land it'll jump for
inline constexpr u16 kCuccoNodeJump = 77;      // each jump (3), up to 600 till it lands
inline constexpr u16 kCuccoNodeJumpAir = 119;  // 10 in the air before it checks where it landed
inline constexpr u16 kCuccoNodeSink = 14;      // still in the water: it fades out (6) and after 60 it's put back
inline constexpr u16 kCuccoNodeFadeIn = 18;
inline constexpr u16 kCuccoNodeLand = 31;

}  // namespace gz::game
