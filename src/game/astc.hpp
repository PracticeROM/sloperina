#pragma once

#include <span>

#include "core/types.hpp"

namespace gz::game {

// Decodes a single 16-byte ASTC 4x4 LDR block into 16 RGBA8 pixels (64 bytes).
bool astc_decode_block_4x4(std::span<const u8, 16> block, std::span<u8, 64> out_rgba) noexcept;

}  // namespace gz::game
