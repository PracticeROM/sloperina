#pragma once

#include <array>
#include <span>
#include <string_view>

#include "core/alloc.hpp"
#include "core/types.hpp"

namespace gz::game {

inline constexpr usize kMaxGamePatches = 8;

struct GamePatch {
  std::string_view file{};    // Full RomFS path, e.g. "content:/Pack/Actor/Player_Child.pack.zs"
  std::string_view member{};  // Optional SARC member name; empty = whole decompressed file
  // Edits `data` in place (same size) to match `on`. Returns number of changes (>= 0), or -1 if unrecognized.
  i32 (*fix)(const GamePatch& patch, std::span<u8> data, bool on) noexcept = nullptr;

  u32 anchor = 0;         // 4-byte aligned anchor word for scanning kept copies (0 = no scan)
  usize before = 0;       // Bytes before anchor passed to fix()
  usize after = 0;        // Bytes after anchor passed to fix()
  usize max_region = 0;   // Skip memory regions larger than this (0 = any)
  isize user = 0;         // Patch-defined context

  bool on = false;
  bool read = false;
  std::array<uptr, 4> known{};
};

// Wraps main's nn::fs file imports (open/close/size/read) at module init; returns nullptr on success.
const char* game_patch_hook_game(uptr main_base) noexcept;
bool game_patch_available() noexcept;

bool game_patch_add(GamePatch* patch) noexcept;
void game_patch_set(GamePatch* patch, bool on) noexcept;
bool game_patch_searching() noexcept;
void game_patch_frame() noexcept;

// Encodes `data` into a valid single-segment Zstd frame of stored blocks (no dictionary) in a GameBuf.
GameBuf game_patch_stored_frame(std::span<const u8> data) noexcept;

}  // namespace gz::game
