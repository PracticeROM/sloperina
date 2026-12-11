#pragma once

#include "core/types.hpp"

namespace gz::game {

// Called inside main's nn::fs::CommitSaveData or nn::fs::Commit, on the thread that saves, once
// the game's own commit has succeeded, with the mount it named. The game can't save again until it
// returns.
using SaveCommitHook = void (*)(const char* mount) noexcept;

// Hooks main's GOT slots for both commits (each with the sdk's own function as the fallback); the
// sdk's directory functions must be there too. nullptr, or why it failed (only when both hooks
// failed).
const char* hook_game_save_commits(uptr main_base, SaveCommitHook hook) noexcept;

// The sdk's own nn::fs::CommitSaveData (not main's hooked slot, so a commit made here isn't seen by
// the hook): its result, or 1 when the sdk has none.
u32 sdk_commit_save_data(const char* mount) noexcept;
bool sdk_commit_save_data_found() noexcept;

}  // namespace gz::game
