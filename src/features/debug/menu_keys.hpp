#pragma once

#include "app/binds.hpp"
#include "core/types.hpp"

namespace gz::features {

// A row edited in place reads the menu's commands, as the menu does: whatever they are bound to,
// with the binds' repeat while held (the 13th frame, then every 3rd).

// The menu directions firing this frame, as d-pad bits.
inline u32 menu_dirs_fired() noexcept {
  const auto& b = app::binds();
  u32 fired = 0;
  if (b.repeated(app::Command::MenuLeft))
    fired |= app::btn::DLeft;
  if (b.repeated(app::Command::MenuRight))
    fired |= app::btn::DRight;
  if (b.repeated(app::Command::MenuUp))
    fired |= app::btn::DUp;
  if (b.repeated(app::Command::MenuDown))
    fired |= app::btn::DDown;
  return fired;
}

inline bool menu_select_pressed() noexcept { return app::binds().triggered(app::Command::MenuSelect); }
inline bool menu_select_repeated() noexcept { return app::binds().repeated(app::Command::MenuSelect); }
inline bool menu_select_held(u32 held) noexcept {
  return app::binds().held(app::Command::MenuSelect, held);
}

}  // namespace gz::features
