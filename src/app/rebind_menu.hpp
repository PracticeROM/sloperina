#pragma once

#include <string_view>

#include "app/binds.hpp"
#include "app/ui/menu.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

// settings > rebind commands: existing binds, search, then everything that can be given buttons (the
// commands, and every row of the menu that does something) in one list, grouped by category (the top
// menu's rows) and A-Z in each. A menu row's buttons choose it with the menu closed, as L on it would;
// it holds one of the row slots (BindManager) while it has buttons.
namespace gz::app {

class MenuBuilder;

void build_rebind_commands(MenuBuilder& rb) noexcept;
// Every frame before the menu takes its buttons: the keys of row slots known only by path found, and
// the list on screen filled in.
void rebind_menu_frame(MenuSystem& ms) noexcept;
// The keys of row slots known only by path (typed in settings.ini) looked for, once per change.
void find_row_keys() noexcept;
// With the menu closed: the menu rows whose buttons were pressed this frame chosen, as L on them would.
// A row whose key names no row now is found by its path, and takes that row's key.
void run_menu_rows(BindManager& bm) noexcept;

// A line of a rebind list: a category's heading, a command, a menu row, or a row slot whose row isn't
// in the menu now.
struct RebindLine {
  enum class Kind : u8 { Heading, Command, Row, Lost };
  Kind kind = Kind::Heading;
  std::string_view category{};  // as written in the menu (tr() for the language's)
  std::string_view text{};      // the row's name from its category on, translated; a lost slot's path
  Command cmd = Command::Count;
  u64 key = 0;
  u8 slot = kNoMenuRow;  // a lost row slot
};
enum class RebindList : u8 { All, Search, Bound };
// The lines a list shows: everything, what `filter` is a piece of (any case), or what has buttons now.
// `fn` returns false to stop.
void rebind_lines(RebindList list, std::string_view filter, SmallFn<bool(const RebindLine&), 16> fn) noexcept;
// The path from the top menu of the menu row with key `key`, as the list knows it; false if it isn't
// listed.
bool rebind_row_path(u64 key, StringSink& out) noexcept;
// Gives the menu row with key `key` (`path` its path from the top menu) buttons; none frees its slot.
// False when it needs a slot and every one is in use.
bool set_menu_row_bind(u64 key, std::string_view path, u32 bind) noexcept;

}  // namespace gz::app
