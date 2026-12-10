#pragma once

#include <span>
#include <string_view>

#include "app/remote_args.hpp"
#include "core/string.hpp"

// Menu items by path for remote scripts. A path is item names separated by '/', in any case, from
// the top menu: "~/" starts at the menu on screen, "name#2" is the second item of that name and
// "@7" is item 7 of its page.
namespace gz::app::remote {

// do <path>, set <path> = <value>, get <path>, list [<path>], open [<path>], and menu (where the
// menu on screen is) / menu open|close|toggle.
std::span<const RemoteVerb> menu_verbs() noexcept;

// The value of the item at `path` as get gives it; false if the path names no item.
bool menu_path_value(std::string_view path, StringSink& out) noexcept;

// A label as a path names it: lower case, single spaces, no "(... {bind_x} ...)" groups and only
// printable ASCII.
void plain_name(std::string_view in, StringSink& out) noexcept;

}  // namespace gz::app::remote
