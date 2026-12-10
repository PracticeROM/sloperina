#pragma once

#include <string_view>

#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::game {

// Item wheel (ShortCut_00) phase: 0 = closed, 1 = opening, 2 = open, -1 = unknown.
i32 wheel_phase() noexcept;

enum class DialogState : u8 {
  Unknown,        // the window wasn't found
  Closed,         // 12
  Typing,         // 2: the text is still appearing
  Waiting,        // 3: all shown, waiting for A
  Turning,        // 6: going to the next page after A
  ChoiceOpening,  // 5: the choices are appearing
  Choice,         // 4: a choice is up
  Other,          // any other value: raw says which
};

// The message window (MessageDialog_00).
struct Dialog {
  DialogState state = DialogState::Unknown;
  i32 raw = -1;     // the game's own state value
  i32 cursor = -1;  // the choice cursor (0 = first), -1 when no choice is up
  FixedString<96> msg{};  // "Npc_Hylia_Soldier_008_Child:Talk_22" (EventFlowMsg/ left off)

  bool open() const noexcept { return state != DialogState::Closed && state != DialogState::Unknown; }
};

// False (state Unknown) where the window can't be read.
bool read_dialog(Dialog& out) noexcept;
// "closed", "typing", "waiting", "turning", "choices", "choice", "other", "?".
std::string_view dialog_state_name(DialogState state) noexcept;

}  // namespace gz::game
