#pragma once

#include <span>
#include <string_view>

#include "core/alloc.hpp"
#include "core/types.hpp"

namespace gz::game {

// Finds a named member inside a little-endian SARC archive (pure, host-testable).
std::span<const u8> sarc_find_member(std::span<const u8> sarc, std::string_view name) noexcept;

// Reads a file from the game's mounted RomFS ("content:/...") into a 16-byte-aligned GameBuf.
GameBuf romfs_read(std::string_view path) noexcept;

// Reads and Zstd-decompresses a ".zs" RomFS file (automatically loading ZsDic.pack.zs's zs.zsdic
// when the frame references a dictionary) into a move-only GameBuf.
GameBuf romfs_read_zs(std::string_view path) noexcept;

}  // namespace gz::game
