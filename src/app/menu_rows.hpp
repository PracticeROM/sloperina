#pragma once

#include "app/binds.hpp"
#include "app/ui/menu.hpp"

// Menu rows in settings > rebind commands: any row of the menu that does something, added there by
// its path (app/menu_path.hpp) and given buttons like a command; with the menu closed they choose it.
namespace gz::app {

class MenuBuilder;

// settings > rebind commands: the commands, then the menu rows added.
void build_rebind_commands(MenuBuilder& rb) noexcept;
// settings > add menu rows to rebind, the row after rebind commands: walk through the menu adding
// rows to it.
void add_menu_rows_item(MenuBuilder& settings) noexcept;
// The rebind page built again if the menu rows changed since it was (added, taken off, rebound).
void sync_rebind_page() noexcept;
// The keys of menu rows known only by path (typed in settings.ini) looked for, once per change.
void find_row_keys() noexcept;
// Every frame before the menu takes its buttons: keys found, the page in step; adding ends back on it.
void menu_rows_frame(MenuSystem& ms) noexcept;

// The selected row added to rebind commands, or taken off it if it's there (a menu row's own bind row
// there too).
void toggle_menu_row(BindManager& bm, MenuSystem& ms) noexcept;
// While adding menu rows, L on a row that isn't a menu or return adds it (or takes it off).
bool picks_menu_row(const BindManager& bm, MenuSystem& ms) noexcept;
// With the menu closed: the rows whose buttons were pressed this frame chosen, as L on them would.
void run_menu_rows(const BindManager& bm) noexcept;

}  // namespace gz::app
