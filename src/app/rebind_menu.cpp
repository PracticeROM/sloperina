#include "app/rebind_menu.hpp"

#include <algorithm>
#include <array>
#include <variant>

#include "app/lang.hpp"
#include "app/menu_path.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/osk.hpp"
#include "core/containers.hpp"
#include "render/ui_frame.hpp"

namespace gz::app {

namespace {

// --- what can be given buttons -------------------------------------------------------------------
//
// Every command and every row of the menu that a row bind can run (menu_item_runnable), found by
// walking the pages from the top menu, sorted by category and then by name. Built again when the
// menu changes (menu_version) or the language does.

constexpr usize kBindablesMax = 2048;
constexpr usize kTextMax = 64 * 1024;
constexpr usize kCategoriesMax = 32;

struct Bindable {
  u64 key = 0;  // a menu row's
  u32 text = 0;
  u16 len = 0;
  u16 page = 0;   // where the row was
  u16 index = 0;
  // Where in the text its own name starts, the name of the menu it's in, and that menu's menu's (the
  // text is those menus' names from the category's down, " / " between)
  u16 name_at = 0;
  u16 leaf_at = 0;
  u16 parent_at = 0;
  u32 group = 0;  // its sub-group's name in the text pool (none: it's in the category's own menu)
  u16 group_len = 0;
  u8 cat = 0;
  bool is_cmd = false;  // a command (cmd), else a menu row (all zero, so the index stays in .bss)
  Command cmd{};
};

struct Index {
  std::array<Bindable, kBindablesMax> items{};
  usize n = 0;
  std::array<char, kTextMax> text{};
  usize text_len = 0;
  std::array<std::string_view, kCategoriesMax> cats{};
  usize n_cats = 0;
  // The page each page was walked from (its row's path goes through it).
  std::array<u16, kMaxMenuPages> parent{};
  FixedString<160> widest{};  // the longest name, with room for buttons after it
  u32 menu_version = 0;
  uptr lang = 0;
  u32 gen = 0;  // changes with every build
  usize logged = 0;  // the count last said in the log
  bool built = false;
  bool warned = false;
};
constinit Index g_index{};
constinit u16 g_rebind_page = MenuBuilder::kNoPage;

std::string_view text_of(const Bindable& b) noexcept { return {g_index.text.data() + b.text, b.len}; }
std::string_view name_of(const Bindable& b) noexcept { return sv_slice(text_of(b), b.name_at); }
std::string_view group_of(const Bindable& b) noexcept { return {g_index.text.data() + b.group, b.group_len}; }
// The names of the menus it's in from its category's down, of the one it's in, and of the one above that.
std::string_view prefix_of(const Bindable& b) noexcept {
  return b.name_at >= 3 ? sv_slice(text_of(b), 0, b.name_at - 3u) : std::string_view{};
}
std::string_view leaf_of(const Bindable& b) noexcept {
  return b.name_at >= 3 ? sv_slice(text_of(b), b.leaf_at, b.name_at - 3u - b.leaf_at) : std::string_view{};
}
std::string_view parent_of(const Bindable& b) noexcept {
  return b.leaf_at >= 3 ? sv_slice(text_of(b), b.parent_at, b.leaf_at - 3u - b.parent_at) : std::string_view{};
}

uptr lang_stamp() noexcept {
  const auto& t = lang_table();
  return reinterpret_cast<uptr>(t.language_name().data()) ^ (static_cast<uptr>(t.count()) << 1);
}

// A row's name as the list shows it: translated, without its "(... {key} ...)" groups, single spaces.
void shown_name(std::string_view label, StringSink& out, bool translated = true) noexcept {
  const std::string_view in = translated ? tr(label) : label;
  bool space = false;
  bool any = false;
  for (usize i = 0; i < in.size(); ++i) {
    const char c = in[i];
    if (c == '(') {
      usize end = i;
      bool has_bind = false;
      for (; end < in.size() && in[end] != ')'; ++end)
        has_bind = has_bind || in[end] == '{';
      if (has_bind && end < in.size()) {
        i = end;
        continue;
      }
    }
    if (ascii_space(c) || c == '\n') {
      space = any;
      continue;
    }
    if (space)
      out.push_back(' ');
    space = false;
    out.push_back(c);
    any = true;
  }
}

usize add_category(std::string_view name) noexcept {
  for (usize c = 0; c < g_index.n_cats; ++c) {
    if (plain_label(g_index.cats[c]).view() == plain_label(name).view())
      return c;
  }
  if (g_index.n_cats >= kCategoriesMax)
    return 0;
  g_index.cats[g_index.n_cats] = name;
  return g_index.n_cats++;
}

void add_bindable(u8 cat, Command cmd, u64 key, u16 page, u16 index, std::string_view text, usize name_at = 0,
                  usize leaf_at = 0, usize parent_at = 0) noexcept {
  auto& x = g_index;
  if (x.n >= kBindablesMax || x.text_len + text.size() > kTextMax) {
    if (!x.warned)
      platform::log_printf("rebind commands: more to list than room for (%d)", static_cast<int>(x.n));
    x.warned = true;
    return;
  }
  std::copy(text.begin(), text.end(), x.text.begin() + static_cast<isize>(x.text_len));
  x.items[x.n++] = Bindable{.key = key,
                            .text = static_cast<u32>(x.text_len),
                            .len = static_cast<u16>(text.size()),
                            .page = page,
                            .index = index,
                            .name_at = static_cast<u16>(name_at),
                            .leaf_at = static_cast<u16>(leaf_at),
                            .parent_at = static_cast<u16>(parent_at),
                            .cat = cat,
                            .is_cmd = cmd < Command::Count,
                            .cmd = cmd < Command::Count ? cmd : Command{}};
  x.text_len += text.size();
}

// A row that is a command, listed as the command only: the command's buttons in its label ("save position
// ({savepos})"), its name ("reload map"), or in its category's own menu its name without " on/off" ("free
// camera" for "free camera on/off", but not mark coordinates > free camera).
bool names_command(std::string_view label, bool in_own_menu) noexcept {
  FixedString<kRowPathMax> name;  // in English, as the commands' names are
  auto ns = name.sink();
  shown_name(label, ns, false);
  for (const CommandMeta& meta : kCommandMeta) {
    const std::string_view cmd = meta.label;
    constexpr std::string_view kOnOff = " on/off";
    if (iequals(name.view(), cmd) || (in_own_menu && cmd.ends_with(kOnOff) &&
                                      iequals(name.view(), sv_slice(cmd, 0, cmd.size() - kOnOff.size())))) {
      if (!g_index.built)  // said once, so a row left out by mistake is seen
        platform::log_printf("rebind commands: %.*s listed as the command %.*s", static_cast<int>(label.size()),
                             label.data(), static_cast<int>(meta.key.size()), meta.key.data());
      return true;
    }
  }
  for (usize at = label.find('{'); at != std::string_view::npos; at = label.find('{', at + 1)) {
    const std::string_view rest = sv_slice(label, at + 1);
    for (const CommandMeta& meta : kCommandMeta) {
      const std::string_view k = meta.bare_key();
      if (rest.size() > k.size() && rest.starts_with(k) && rest[k.size()] == '}')
        return true;
    }
  }
  return false;
}

// The rows of page `id` (and the pages its rows open) in category `cat`, their names after `prefix`, whose
// last name starts at `leaf_at` and the one before it at `parent_at`.
void walk(u16 id, u8 cat, std::string_view prefix, usize leaf_at, usize parent_at, usize depth) noexcept {
  auto& ms = menu_system();
  const MenuPage* p = ms.page(id);
  if (!p)
    return;
  for (usize i = 0; i < p->items.size(); ++i) {
    const MenuItem& it = p->items[i];
    FixedString<kRowPathMax> name(prefix);
    if (!name.empty())
      name.append(" / ");
    const usize own_at = name.size();
    auto ns = name.sink();
    shown_name(it.label, ns);
    if (const auto* sm = std::get_if<SubmenuData>(&it.data)) {
      const MenuPage* sub = ms.page(sm->target_page);
      if (!sub || sub->key == 0 || g_index.parent[sm->target_page] != kNoMenuPage || depth + 1 >= kMaxMenuDepth)
        continue;
      g_index.parent[sm->target_page] = id;
      const bool top = id == ms.root_page();  // a category: its name starts the names again
      if (top)
        walk(sm->target_page, static_cast<u8>(add_category(it.label)), {}, 0, 0, depth + 1);
      else
        walk(sm->target_page, cat, name.view(), own_at, leaf_at, depth + 1);
    } else if (it.key != 0 && menu_item_runnable(it).empty() && !names_command(it.label, own_at == 0)) {
      add_bindable(cat, Command::Count, it.key, id, static_cast<u16>(i), name.view(), own_at, leaf_at, parent_at);
    }
  }
}

// Each menu row's sub-group, once the rows are sorted by the menus they're in: the menu it's in, by its
// name, and "<the menu above>: <its name>" for one two or more menus down (dungeon items: deku tree,
// overworld (child): kokiri forest). Rows in the category's own menu have none. The widest line too.
void name_groups() noexcept {
  auto& x = g_index;
  constexpr std::string_view kButtons = "  < R + A + d-right >";  // room for buttons after a name
  x.widest.clear();
  for (usize i = 0; i < x.n;) {
    usize end = i;
    while (end < x.n && x.items[end].cat == x.items[i].cat)
      ++end;
    for (usize k = i; k < end; ++k) {
      Bindable& b = x.items[k];
      const std::string_view prefix = prefix_of(b);
      if (prefix.empty()) {
        b.group_len = 0;
      } else if (k > i && prefix_of(x.items[k - 1]) == prefix) {
        b.group = x.items[k - 1].group;
        b.group_len = x.items[k - 1].group_len;
      } else if (const std::string_view parent = parent_of(b);
                 !parent.empty() && x.text_len + parent.size() + 2 + leaf_of(b).size() <= kTextMax) {
        b.group = static_cast<u32>(x.text_len);
        for (const std::string_view part : {parent, std::string_view(": "), leaf_of(b)}) {
          std::copy(part.begin(), part.end(), x.text.begin() + static_cast<isize>(x.text_len));
          x.text_len += part.size();
        }
        b.group_len = static_cast<u16>(x.text_len - b.group);
      } else {
        b.group = b.text + b.leaf_at;
        b.group_len = static_cast<u16>(leaf_of(b).size());
      }
      const usize w = name_of(b).size() + (b.group_len ? 2 : 0) + kButtons.size();
      if (w > x.widest.size()) {
        x.widest.assign(b.group_len ? "  " : "");
        x.widest.append(name_of(b));
        x.widest.append(kButtons);
      }
    }
    i = end;
  }
}

void build_index() noexcept {
  auto& ms = menu_system();
  auto& x = g_index;
  x.n = 0;
  x.text_len = 0;
  x.n_cats = 0;
  x.widest.clear();
  x.parent.fill(kNoMenuPage);
  // the categories: menu, the command groups not in the top menu, then the top menu's rows
  (void)add_category(kCommandGroupNames[0]);
  const MenuPage* root = ms.page(ms.root_page());
  auto in_root = [root](std::string_view name) noexcept {
    for (usize i = 0; root && i < root->items.size(); ++i) {
      if (std::holds_alternative<SubmenuData>(root->items[i].data) &&
          plain_label(root->items[i].label).view() == plain_label(name).view())
        return true;
    }
    return false;
  };
  for (const std::string_view g : kCommandGroupNames)
    if (!in_root(g))
      (void)add_category(g);
  for (usize i = 0; root && i < root->items.size(); ++i) {
    if (std::holds_alternative<SubmenuData>(root->items[i].data))
      (void)add_category(root->items[i].label);
  }
  for (const CommandMeta& meta : kCommandMeta) {
    FixedString<96> name;
    auto ns = name.sink();
    shown_name(meta.label, ns);
    add_bindable(static_cast<u8>(add_category(kCommandGroupNames[std::to_underlying(meta.group)])), meta.id, 0, 0, 0,
                 name.view());
  }
  x.parent[ms.root_page()] = ms.root_page();
  if (g_rebind_page != MenuBuilder::kNoPage)  // not its own rows (nor its pages')
    x.parent[g_rebind_page] = ms.root_page();
  walk(ms.root_page(), 0, {}, 0, 0, 0);
  // by category, then by the menus they're in (their own category's menu first), then by name
  const auto before = [](std::string_view a, std::string_view b) noexcept {
    for (usize i = 0; i < a.size() && i < b.size(); ++i) {
      const char ca = ascii_lower(a[i]);
      const char cb = ascii_lower(b[i]);
      if (ca != cb)
        return ca < cb;
    }
    return a.size() < b.size();
  };
  const auto by_name = [&before](const Bindable& a, const Bindable& b) noexcept {
    if (a.cat != b.cat)
      return a.cat < b.cat;
    const std::string_view pa = prefix_of(a);
    const std::string_view pb = prefix_of(b);
    if (!iequals(pa, pb))
      return before(pa, pb);
    if (!iequals(name_of(a), name_of(b)))
      return before(name_of(a), name_of(b));
    return a.page != b.page ? a.page < b.page : a.index < b.index;  // as on the page
  };
  std::sort(x.items.begin(), x.items.begin() + static_cast<isize>(x.n), by_name);
  name_groups();
  // then by sub-group as shown, A-Z (the category's own menu's rows first), then by name
  const auto by_group = [&before](const Bindable& a, const Bindable& b) noexcept {
    if (a.cat != b.cat)
      return a.cat < b.cat;
    if (!iequals(group_of(a), group_of(b)))
      return before(group_of(a), group_of(b));
    if (!iequals(name_of(a), name_of(b)))
      return before(name_of(a), name_of(b));
    return a.page != b.page ? a.page < b.page : a.index < b.index;
  };
  std::sort(x.items.begin(), x.items.begin() + static_cast<isize>(x.n), by_group);
  if (x.n != x.logged) {
    platform::log_printf("rebind commands: %d things to give buttons, in %d categories", static_cast<int>(x.n),
                         static_cast<int>(x.n_cats));
    x.logged = x.n;
  }
  x.menu_version = menu_version();
  x.lang = lang_stamp();
  ++x.gen;
  x.built = true;
}

// The index, built again if the menu or the language changed.
const Index& index() noexcept {
  auto& x = g_index;
  if (!x.built || x.menu_version != menu_version() || x.lang != lang_stamp())
    build_index();
  return x;
}

const Bindable* bindable_of_key(u64 key) noexcept {
  const auto& x = index();
  for (usize i = 0; key != 0 && i < x.n; ++i) {
    if (x.items[i].key == key)
      return &x.items[i];
  }
  return nullptr;
}

// The path from the top menu of a menu row in the index (as resolve_menu_path takes it).
bool bindable_path(const Bindable& b, StringSink& out) noexcept {
  auto& ms = menu_system();
  std::array<u16, kMaxMenuDepth> chain{};
  usize n = 0;
  for (u16 id = b.page; n < chain.size(); id = g_index.parent[id]) {
    chain[n++] = id;
    if (id == ms.root_page() || id >= kMaxMenuPages || g_index.parent[id] == kNoMenuPage)
      break;
  }
  if (n == 0 || chain[n - 1] != ms.root_page())
    return false;
  std::reverse(chain.begin(), chain.begin() + static_cast<isize>(n));
  return menu_chain_path(std::span<const u16>(chain.data(), n), b.index, out);
}

bool has_buttons(const Bindable& b) noexcept {
  return b.is_cmd ? binds().bind(b.cmd) != kBindNone : binds().row_of_key(b.key) >= 0;
}

// --- the lists -------------------------------------------------------------------------------------
//
// Each list page shows a window of its list, as many rows as fit on screen, filled in again every frame: a heading, a
// command's or a menu row's bind. d-up/down past either end of the window scrolls it, d-left/right go
// to the previous or next category.

constexpr usize kWindowMin = 4;
constexpr usize kWindowMax = 24;
constexpr usize kWindowFirst = 10;  // before the page has been drawn
constexpr usize kViewMax = kBindablesMax + kCategoriesMax + kRowBindCount + 1;
constexpr u16 kSubCode = 0x4000;      // | its first line (a sub-group's heading)
constexpr u16 kHeadingCode = 0x8000;  // | category
constexpr u16 kSlotCode = 0xC000;     // | row slot (one whose row isn't in the menu now)
constexpr u16 kLostHeading = 0xBFFF;

// A category's heading (or the heading of the rows not in the menu now).
bool is_heading(u16 code) noexcept { return code >= kHeadingCode && code < kSlotCode; }
bool is_sub(u16 code) noexcept { return code >= kSubCode && code < kHeadingCode; }

struct View {
  FixedVec<u16, kViewMax> codes{};
};

void make_view(View& v, RebindList which, std::string_view filter) noexcept {
  const auto& x = index();
  v.codes.clear();
  usize last_cat = kCategoriesMax;
  std::string_view last_group{};
  for (usize i = 0; i < x.n; ++i) {
    const Bindable& b = x.items[i];
    if (which == RebindList::Bound && !has_buttons(b))
      continue;
    if (which == RebindList::Search && !icontains(text_of(b), filter) && !icontains(tr(x.cats[b.cat]), filter))
      continue;
    if (b.cat != last_cat)
      (void)v.codes.push_back(static_cast<u16>(kHeadingCode | b.cat));
    if (b.group_len != 0 && (b.cat != last_cat || group_of(b).data() != last_group.data() ||
                             group_of(b).size() != last_group.size()))
      (void)v.codes.push_back(static_cast<u16>(kSubCode | i));
    last_cat = b.cat;
    last_group = group_of(b);
    (void)v.codes.push_back(static_cast<u16>(i));
  }
  if (which == RebindList::Search)
    return;
  // row slots whose rows aren't in the menu now (bound, so in existing binds; and in the whole list, to
  // unbind them)
  bool heading = false;
  for (usize r = 0; r < kRowBindCount; ++r) {
    const auto& bm = binds();
    if (bm.row_path(r).empty())
      continue;
    bool listed = false;
    for (usize i = 0; i < x.n && !listed; ++i)
      listed = x.items[i].key != 0 && x.items[i].key == bm.row_key(r);
    if (listed)
      continue;
    if (!heading)
      (void)v.codes.push_back(kLostHeading);
    heading = true;
    (void)v.codes.push_back(static_cast<u16>(kSlotCode | r));
  }
}

// (all zero, so the lists stay in .bss)
struct List {
  View view{};
  u16 page_plus1 = 0;  // its page, plus one (0: none yet)
  u16 first = 0;       // the window's first row on the page
  u16 rows = 0;        // and how many rows it has
  usize top = 0;       // the view's line in it
  u32 made_for = 0;    // the index's gen and the filter's, when fresh
  bool fresh = false;
  u16 page() const noexcept { return page_plus1 ? static_cast<u16>(page_plus1 - 1u) : MenuBuilder::kNoPage; }
};
constexpr usize kLists = 3;
constinit std::array<List, kLists> g_lists{};
constinit View g_scratch{};
constinit FixedString<64> g_filter{};
constinit FixedString<96> g_filter_label{};
constinit u32 g_filter_version = 0;

constexpr usize kFilterMax = 40;

void set_filter(std::string_view text) noexcept {
  g_filter.assign(sv_slice(text, 0, kFilterMax));
  g_filter_label.clear();
  g_filter_label.cat(tr("name has: "), g_filter.empty() ? tr("anything") : g_filter.view());
  ++g_filter_version;
}

List& list(RebindList which) noexcept { return g_lists[std::to_underlying(which)]; }

usize max_top(const List& l) noexcept {
  return l.view.codes.size() > l.rows ? l.view.codes.size() - l.rows : 0;
}

bool selectable(u16 code) noexcept { return code < kSubCode || code >= kSlotCode; }

// The window's rows as the view from l.top on.
void fill(List& l) noexcept {
  MenuPage* p = menu_system().page(l.page());
  if (!p || p->items.size() < l.first + l.rows)
    return;
  const auto& x = g_index;
  l.top = std::min(l.top, max_top(l));
  for (usize r = 0; r < l.rows; ++r) {
    MenuItem& it = p->items[l.first + r];
    const usize at = l.top + r;
    it.hint = {};
    it.indent = 1;
    if (at >= l.view.codes.size()) {
      it.label = {};
      it.data = LabelData{};
      continue;
    }
    const u16 code = l.view.codes[at];
    if (code == kLostHeading) {
      it.label = "not in the menu now";
      it.indent = 0;
      it.data = HeadingData{};
    } else if (is_heading(code)) {
      it.label = x.cats[code & 0xFFu];
      it.indent = 0;
      it.data = HeadingData{};
    } else if (is_sub(code)) {  // a sub-group: dim, a level in, its rows a level further
      it.label = (code & 0x3FFFu) < x.n ? group_of(x.items[code & 0x3FFFu]) : std::string_view{};
      it.data = LabelData{.shifted = true};
    } else if (code >= kSlotCode) {
      const usize slot = code & 0xFFu;
      it.label = binds().row_path(slot);
      if (it.label.empty())  // unbound since the list was made: its slot is free
        it.data = LabelData{};
      else
        it.data = BindData{.row = static_cast<u8>(slot)};
    } else if (code >= x.n) {  // made before the index was built again: filled in next frame
      it.label = {};
      it.data = LabelData{};
    } else {
      const Bindable& b = x.items[code];
      it.label = name_of(b);
      it.indent = b.group_len != 0 ? 2 : 1;
      it.data = b.is_cmd ? BindData{.cmd = b.cmd} : BindData{.key = b.key};
    }
  }
  p->inner_first = static_cast<i32>(l.first);
  p->inner_rows = static_cast<i32>(l.rows);
  p->inner_items = static_cast<i32>(std::max<usize>(l.view.codes.size(), l.rows));
  p->inner_top = static_cast<i32>(l.top);
  p->inner_widest = x.widest.view();
  p->inner_indent = 1;
  p->inner_bar_only = true;
  if (&l == &list(RebindList::Search) && l.first > 0)  // the filter, as typed now
    p->items[l.first - 1].label = g_filter_label.view();
  // the cursor off a heading or an empty row: the nearest line that can be chosen, else the row above
  auto can_choose = [&](usize row) noexcept {
    const usize at = l.top + row - l.first;
    return row >= l.first && row < l.first + l.rows && at < l.view.codes.size() && selectable(l.view.codes[at]);
  };
  if (p->cursor >= l.first && p->cursor < l.first + l.rows && !can_choose(p->cursor)) {
    usize to = l.first > 0 ? l.first - 1 : l.first + l.rows;
    for (usize d = 1; d < l.rows; ++d) {
      if (can_choose(p->cursor + d) || (p->cursor >= d && can_choose(p->cursor - d))) {
        to = can_choose(p->cursor + d) ? p->cursor + d : p->cursor - d;
        break;
      }
    }
    p->cursor = std::min(to, p->items.size() - 1);
  }
}

// The list on its page made again if what it shows changed.
void refresh(List& l, RebindList which) noexcept {
  const auto& x = index();
  // search: and its filter; the whole list: and the row slots (those whose rows aren't in the menu)
  const u32 made_for = x.gen * 7919u + (which == RebindList::Search ? g_filter_version
                                        : which == RebindList::All  ? binds().rows_version()
                                                                    : 0u);
  if (l.fresh && l.made_for == made_for)
    return;
  make_view(l.view, which, g_filter.view());
  l.made_for = made_for;
  l.fresh = true;
  l.top = std::min(l.top, max_top(l));
}

void put_cursor(List& l, usize at) noexcept {
  if (MenuPage* p = menu_system().page(l.page()); p && at >= l.top && at < l.top + l.rows)
    p->cursor = l.first + (at - l.top);
}

// d-up/down (-1, 1) or d-left/right (-2, 2) on window row `row`: true if the list moved.
bool move_in(RebindList which, usize row, int dir) noexcept {
  List& l = list(which);
  const auto& codes = l.view.codes;
  const usize at = l.top + row;
  if (at >= codes.size())
    return false;
  if (dir == 2 || dir == -2) {  // the next or previous category
    isize h = -1;
    if (dir > 0) {
      for (usize k = at + 1; k < codes.size() && h < 0; ++k)
        h = is_heading(codes[k]) ? static_cast<isize>(k) : -1;
    } else {
      isize own = static_cast<isize>(at);
      while (own >= 0 && !is_heading(codes[static_cast<usize>(own)]))
        --own;
      h = own > 0 ? own - 1 : own;
      while (h > 0 && !is_heading(codes[static_cast<usize>(h)]))
        --h;
    }
    if (h < 0)
      return true;
    usize target = static_cast<usize>(h);
    while (target < codes.size() && !selectable(codes[target]))
      ++target;
    if (target >= codes.size())
      return true;
    l.top = std::min(static_cast<usize>(h), max_top(l));
    fill(l);
    put_cursor(l, target);
    return true;
  }
  isize e = static_cast<isize>(at) + dir;
  while (e >= 0 && static_cast<usize>(e) < codes.size() && !selectable(codes[static_cast<usize>(e)]))
    e += dir;
  if (e < 0 && l.top > 0) {  // the list's start: its heading shown before leaving it
    l.top = 0;
    fill(l);
    put_cursor(l, at);
    return true;
  }
  if (e < 0 || static_cast<usize>(e) >= codes.size())
    return false;  // off the list: the menu moves on
  const usize to = static_cast<usize>(e);
  if (to >= l.top && to < l.top + l.rows)
    return false;  // in the window: the menu moves there (past the headings)
  if (dir > 0) {
    l.top = to + 1 - l.rows;
  } else {
    l.top = to > 0 && !selectable(codes[to - 1]) ? to - 1 : to;  // its heading too
    if (l.top > 0 && is_sub(codes[l.top]) && is_heading(codes[l.top - 1]))
      --l.top;  // and its category's
  }
  fill(l);
  put_cursor(l, to);
  return true;
}

// Into the list from the row above it (its start) or below it (its end): true if it took the cursor.
bool enter(RebindList which, bool from_above) noexcept {
  List& l = list(which);
  const auto& codes = l.view.codes;
  usize target = codes.size();
  for (usize k = 0; k < codes.size(); ++k) {
    const usize at = from_above ? k : codes.size() - 1 - k;
    if (selectable(codes[at])) {
      target = at;
      break;
    }
  }
  if (target >= codes.size())
    return false;
  l.top = from_above ? 0 : max_top(l);
  fill(l);
  put_cursor(l, target);
  return true;
}

// The window's `rows` rows on the page being built, after the row the list is entered from above by.
void add_window(MenuBuilder& b, RebindList which, usize rows) noexcept {
  List& l = list(which);
  b.on_move([which](int dir) noexcept { return dir == 1 && enter(which, true); });  // none on an empty page
  l.page_plus1 = static_cast<u16>(b.page_id() + 1u);
  const MenuPage* p = menu_system().page(b.page_id());
  l.first = static_cast<u16>(p ? p->items.size() : 0);
  l.rows = static_cast<u16>(rows);
  l.fresh = false;
  for (usize r = 0; r < rows; ++r) {
    b.label("").on_move([which, r](int dir) noexcept { return move_in(which, r, dir); });
  }
}

// The row under the window: d-up goes to the list's end.
void below_window(MenuBuilder& b, RebindList which) noexcept {
  b.on_move([which](int dir) noexcept { return dir == -1 && enter(which, false); });
}

void reset_binds() noexcept {
  binds().reset_defaults();
  render::post_notice("commands: back to their defaults");
}

// The pages, with windows of `rows` rows (built again when another number fits on screen).
void fill_bound(MenuBuilder& b, usize rows) noexcept {
  add_window(b, RebindList::Bound, rows);
  b.end_group().action("restore defaults", reset_binds).hint("L: every command back to its default (gz's buttons)");
  below_window(b, RebindList::Bound);
  b.back("return").on_move([](int dir) noexcept { return dir == 1 && enter(RebindList::Bound, true); });  // round
}

void fill_search(MenuBuilder& b, usize rows) noexcept {
  b.action(g_filter_label.view(),
           []() noexcept {
             ui::open_text_input("name has", g_filter.view(), kFilterMax, core_settings().system_keyboard,
                                 []() noexcept { set_filter(ui::osk().text()); });
           })
      .hint("L: type a piece of the name (any case), e.g. warp, magic, memfile")
      .log_label("")
      .no_row_bind();
  add_window(b, RebindList::Search, rows);
  b.back("return");
  below_window(b, RebindList::Search);
}

void fill_all(MenuBuilder& rb, usize rows) noexcept {
  rb.submenu_link("existing binds", list(RebindList::Bound).page())
      .hint("everything that has buttons now, to rebind it there too")
      .submenu_link("search", list(RebindList::Search).page())
      .hint("find what to give buttons by name");
  add_window(rb, RebindList::All, rows);
  rb.end_group().back("return");
  below_window(rb, RebindList::All);
}

// The list's page built again if its window should have another number of rows to fit on screen (the
// page's hint rows are measured for any bind's hint, so this doesn't depend on what the window shows).
void fit_window(RebindList which) noexcept {
  List& l = list(which);
  auto& ms = menu_system();
  const MenuPage* p = ms.page(l.page());
  if (!p || p->items.size() < l.rows)
    return;
  const usize besides = p->items.size() - l.rows;  // the page's other rows
  const usize shown = ms.rows_shown(*p);
  const usize want = std::clamp(shown > besides ? shown - besides : 0, kWindowMin, kWindowMax);
  if (want == l.rows)
    return;
  const usize at = p->cursor >= l.first && p->cursor < l.first + l.rows ? l.top + (p->cursor - l.first) : kViewMax;
  const usize top = l.top;
  ms.rebuild_page(l.page(), [which, want](MenuBuilder& b) noexcept {
    if (which == RebindList::All)
      fill_all(b, want);
    else if (which == RebindList::Search)
      fill_search(b, want);
    else
      fill_bound(b, want);
  });
  l.top = top;
  refresh(l, which);
  fill(l);
  if (at < l.view.codes.size()) {  // the cursor on the line it was on
    l.top = std::min(l.top, at);
    if (at >= l.top + l.rows)
      l.top = at + 1 - l.rows;
    fill(l);
    put_cursor(l, at);
  }
}

// Where each row slot's row was last found (find_menu_key starts there).
struct RowSpot {
  u16 page = 0;
  usize index = 0;
};
constinit std::array<RowSpot, kRowBindCount> g_row_spots{};
constinit u32 g_keys_found_version = 0xFFFFFFFFu;


// A list's page gone into: filled in before it's drawn (existing binds made again, its cursor on its first
// line).
void enter_page(RebindList which) noexcept {
  List& l = list(which);
  if (which == RebindList::Bound)
    l.fresh = false;
  refresh(l, which);
  fill(l);
  fit_window(which);
  if (which == RebindList::Bound)
    (void)enter(which, true);
}

void set_on_enter(u16 page, RebindList which) noexcept {
  if (MenuPage* p = menu_system().page(page)) {
    if (which == RebindList::All)
      p->on_enter = []() noexcept { enter_page(RebindList::All); };
    else if (which == RebindList::Search)
      p->on_enter = []() noexcept { enter_page(RebindList::Search); };
    else
      p->on_enter = []() noexcept { enter_page(RebindList::Bound); };
  }
}

}  // namespace

void build_rebind_commands(MenuBuilder& rb) noexcept {
  g_rebind_page = rb.page_id();
  if (g_filter_label.empty())
    set_filter({});
  rb.submenu("existing binds", [](MenuBuilder& b) {
    set_on_enter(b.page_id(), RebindList::Bound);
    fill_bound(b, kWindowFirst);
  });
  rb.submenu("search", [](MenuBuilder& b) {
    set_on_enter(b.page_id(), RebindList::Search);
    fill_search(b, kWindowFirst);
  });
  // the page itself: the two rows opening them again, as the page is built again later
  if (MenuPage* p = menu_system().page(rb.page_id()))
    p->items.clear();
  set_on_enter(rb.page_id(), RebindList::All);
  fill_all(rb, kWindowFirst);
}

void find_row_keys() noexcept {
  auto& bm = binds();
  if (g_keys_found_version == bm.rows_version())
    return;
  for (usize r = 0; r < kRowBindCount; ++r) {
    if (bm.row_path(r).empty() || bm.row_key(r) != 0)
      continue;
    MenuTarget t;
    FixedString<200> problem;
    auto ps = problem.sink();
    if (const MenuItem* it = resolve_menu_item(bm.row_path(r), t, ps))
      bm.set_row_key(r, it->key);
  }
  g_keys_found_version = bm.rows_version();
}

void rebind_menu_frame(MenuSystem& ms) noexcept {
  find_row_keys();
  if (!ms.is_open())
    return;
  for (usize i = 0; i < kLists; ++i) {
    List& l = g_lists[i];
    if (l.page() != ms.current_page())
      continue;
    // existing binds stays as it was while on screen (a command unbound there stays, to bind again)
    refresh(l, static_cast<RebindList>(i));
    fill(l);
    fit_window(static_cast<RebindList>(i));
  }
}

void record_menu_row(u64 key) noexcept {
  auto& bm = binds();
  if (const int slot = bm.row_of_key(key); slot >= 0) {
    bm.start_record_row(static_cast<usize>(slot));
    return;
  }
  const Bindable* b = bindable_of_key(key);
  FixedString<kRowPathMax> path;
  auto ps = path.sink();
  if (!b) {
    render::post_notice("this row can't be given buttons: it isn't in the menu now");
    return;
  }
  if (!bindable_path(*b, ps)) {
    render::post_notice("this row can't be given buttons: its path doesn't name it again");
    return;
  }
  if (bm.start_record_new_row(path.view(), key) < 0)
    render::post_noticef("all %d row binds are in use: unbind one first", static_cast<int>(kRowBindCount));
}

bool rebind_row_path(u64 key, StringSink& out) noexcept {
  const Bindable* b = bindable_of_key(key);
  return b && bindable_path(*b, out);
}

bool set_menu_row_bind(u64 key, std::string_view path, u32 bind) noexcept {
  auto& bm = binds();
  int slot = bm.row_of_key(key);
  if (slot < 0 && bind == kBindNone)
    return true;
  if (slot < 0)
    slot = bm.free_row();
  if (slot < 0)
    return false;
  bm.set_row(static_cast<usize>(slot), bind, path, key);
  return true;
}

void rebind_lines(RebindList which, std::string_view filter, SmallFn<bool(const RebindLine&), 16> fn) noexcept {
  make_view(g_scratch, which, filter);
  const auto& x = g_index;
  for (const u16 code : g_scratch.codes) {
    if (is_sub(code))  // the lines say each row's whole path
      continue;
    RebindLine line;
    if (code == kLostHeading) {
      line.text = "not in the menu now";
    } else if (is_heading(code)) {
      line.category = x.cats[code & 0xFFu];
      line.text = line.category;
    } else if (code >= kSlotCode) {
      line.kind = RebindLine::Kind::Lost;
      line.slot = static_cast<u8>(code & 0xFFu);
      line.text = binds().row_path(line.slot);
    } else {
      const Bindable& b = x.items[code];
      line.kind = b.is_cmd ? RebindLine::Kind::Command : RebindLine::Kind::Row;
      line.category = x.cats[b.cat];
      line.text = text_of(b);
      line.cmd = b.cmd;
      line.key = b.key;
    }
    if (!fn(line))
      return;
  }
}

// Row slots' buttons pressed this frame: their rows chosen, as L on them would (menu closed).
void run_menu_rows(BindManager& bm) noexcept {
  for (usize r = 0; r < kRowBindCount; ++r) {
    if (!bm.row_triggered(r))
      continue;
    const FixedString<kRowPathMax> path(bm.row_path(r));
    FixedString<200> problem;
    auto ps = problem.sink();
    const MenuItem* it = find_menu_key(bm.row_key(r), g_row_spots[r].page, g_row_spots[r].index);
    if (!it) {  // its key names no row now (a label changed, a path edited by hand): by its path, then that key
      MenuTarget t;
      auto ps2 = problem.sink();
      it = resolve_menu_item(path.view(), t, ps2);
      problem.clear();
      if (it && it->key != 0)
        bm.set_row_key(r, it->key);
    }
    if (!it)
      render::post_noticef("%s: not in the menu now", path.c_str());
    else if (!run_menu_item(*it, ps))
      render::post_noticef("%s: %s", path.c_str(), problem.c_str());
  }
}

}  // namespace gz::app
