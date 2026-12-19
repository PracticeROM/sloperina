#pragma once

#include <span>
#include <string_view>

#include "app/ui/menu.hpp"
#include "core/containers.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

// Menu items by path: item names separated by '/', in any case, from the top menu ("~/" starts at
// the menu on screen, "name#2" is the second item of that name, "@7" is item 7 of its page). The
// remote control's do/set/get/list and the row binds use them.
namespace gz::app {

using MenuChain = FixedVec<u16, kMaxMenuDepth>;

// What a path names: the pages from the root to the one its last part is in, and that item
// (index -1 for the empty path: the root page itself).
struct MenuTarget {
  MenuChain chain{};
  i32 index = -1;

  MenuPage* page() const noexcept { return menu_system().page(chain.back()); }
  MenuItem* item() const noexcept {
    MenuPage* p = page();
    return p && index >= 0 && static_cast<usize>(index) < p->items.size()
               ? &p->items[static_cast<usize>(index)]
               : nullptr;
  }
};

// A label as a script names it: lower case, single spaces, no "(... {key} ...)" groups and only
// printable ASCII.
void plain_name(std::string_view in, StringSink& out) noexcept;
// A name or a path as paths match them: plain_name's, without spaces round a '/' ("save/memfile
// management" for "save / memfile management").
FixedString<96> plain_label(std::string_view s) noexcept;
FixedString<kRowPathMax> plain_path(std::string_view path) noexcept;

// Follows `path`; writes what's wrong to `problem` and returns false if it names nothing.
bool resolve_menu_path(std::string_view path, MenuTarget& t, StringSink& problem) noexcept;
// The item as a resolved path's last part; `problem` gets "which item?" for the root itself.
MenuItem* resolve_menu_item(std::string_view path, MenuTarget& t, StringSink& problem) noexcept;

// Runs an item as the menu would on select, with the menu closed. Returns what's wrong, or "".
std::string_view choose_menu_item(MenuItem& it) noexcept;

// "" if a row bind can run `it` (choose_menu_item does something on it), else why not.
std::string_view menu_item_runnable(const MenuItem& it) noexcept;

// The path of row `index` of the page on screen, from the top menu, as resolve_menu_path takes it;
// false if it has none that names it again (a page not opened by rows from the top menu, a row
// without a name, too long a path).
bool menu_row_path(usize index, StringSink& out) noexcept;
// The same for row `index` of the last page of `chain` (root first), e.g. a resolved MenuTarget's.
bool menu_chain_path(std::span<const u16> chain, usize index, StringSink& out) noexcept;

// Runs the item at `path` as select on it would, with the menu closed, and posts the menu's notice
// for it. False, with what's wrong in `problem`, if it can't.
bool run_menu_path(std::string_view path, StringSink& problem) noexcept;
// The same for a row in hand.
bool run_menu_item(const MenuItem& it, StringSink& problem) noexcept;

// The row whose key (MenuItem::key) is `key`, and where it is: first where `page` and `index` say it
// was, else looked for on every page; nullptr if no row has it now.
MenuItem* find_menu_key(u64 key, u16& page, usize& index) noexcept;

}  // namespace gz::app
