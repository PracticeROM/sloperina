#include "app/menu_path.hpp"

#include <variant>

#include "app/binds.hpp"
#include "app/ui/osk.hpp"
#include "render/ui_frame.hpp"

namespace gz::app {

namespace {

// A line of text has no name to a script, only its text as a value.
bool has_name(const MenuItem& it) noexcept {
  return !it.label.empty() && !std::holds_alternative<BackData>(it.data) &&
         !std::holds_alternative<LabelData>(it.data);
}

// After a part's name: an optional "#n", then the '/' before the next part or the end. Gives n and
// how much was read; false if something else follows (the name only began a longer one).
bool part_end(std::string_view after, i32& nth, usize& used) noexcept {
  usize p = 0;
  nth = 1;
  if (p < after.size() && after[p] == '#') {
    i32 n = 0;
    for (++p; p < after.size() && after[p] >= '0' && after[p] <= '9' && n < 10000; ++p)
      n = n * 10 + (after[p] - '0');
    if (n < 1)
      return false;
    nth = n;
  }
  while (p < after.size() && after[p] == ' ')
    ++p;
  if (p < after.size() && after[p] == '/')
    ++p;
  else if (p < after.size())
    return false;
  while (p < after.size() && after[p] == ' ')
    ++p;
  used = p;
  return true;
}

// The item of `page` that the start of `rest` names: "@7" is item 7; otherwise the longest name
// that fits (names may hold a '/'), "name#2" the second of that name. -1 if none.
i32 match_item(const MenuPage& page, std::string_view rest, usize& used) noexcept {
  i32 nth = 1;
  usize tail = 0;
  if (rest.starts_with('@')) {
    usize p = 1;
    i32 index = 0;
    if (p >= rest.size() || rest[p] < '0' || rest[p] > '9')
      return -1;
    for (; p < rest.size() && rest[p] >= '0' && rest[p] <= '9' && index < 100000; ++p)
      index = index * 10 + (rest[p] - '0');
    if (static_cast<usize>(index) >= page.items.size() || !part_end(sv_slice(rest, p), nth, tail) ||
        nth != 1)
      return -1;
    used = p + tail;
    return index;
  }
  usize best = 0;
  i32 best_nth = 1;
  for (const MenuItem& it : page.items) {
    if (!has_name(it))
      continue;
    const auto name = plain_label(it.label);
    if (name.size() > best && rest.starts_with(name.view()) &&
        part_end(sv_slice(rest, name.size()), nth, tail)) {
      best = name.size();
      best_nth = nth;
      used = best + tail;
    }
  }
  if (best == 0)
    return -1;
  const std::string_view want = sv_slice(rest, 0, best);
  for (usize i = 0; i < page.items.size(); ++i) {
    if (has_name(page.items[i]) && plain_label(page.items[i].label).view() == want && --best_nth == 0)
      return static_cast<i32>(i);
  }
  return -1;
}

}  // namespace

FixedString<96> plain_label(std::string_view s) noexcept { return FixedString<96>(plain_path(s).view()); }

FixedString<kRowPathMax> plain_path(std::string_view path) noexcept {
  FixedString<kRowPathMax> named;
  auto ns = named.sink();
  plain_name(path, ns);
  FixedString<kRowPathMax> out;
  const std::string_view v = named.view();
  for (usize i = 0; i < v.size(); ++i) {
    if (v[i] == ' ' && ((i > 0 && v[i - 1] == '/') || (i + 1 < v.size() && v[i + 1] == '/')))
      continue;
    out.push_back(v[i]);
  }
  return out;
}

void plain_name(std::string_view in, StringSink& out) noexcept {
  bool space = false;
  bool any = false;
  for (usize i = 0; i < in.size(); ++i) {
    const char c = in[i];
    if (c == '(') {
      usize end = i;
      bool has_bind = false;
      while (end < in.size() && in[end] != ')') {
        if (in[end] == '{')
          has_bind = true;
        ++end;
      }
      if (has_bind && end < in.size()) {
        i = end;
        continue;
      }
    }
    if (ascii_space(c) || c == '\n') {
      space = any;
      continue;
    }
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) >= 0x7F)
      continue;
    if (space)
      out.push_back(' ');
    space = false;
    out.push_back(ascii_lower(c));
    any = true;
  }
}

// Follows `path`; writes what's wrong to `problem` and returns false if it names nothing.
bool resolve_menu_path(std::string_view path, MenuTarget& t, StringSink& problem) noexcept {
  auto& ms = menu_system();
  const auto named = plain_path(path);  // as names are matched: no spaces round a '/'
  std::string_view rest = named.view();
  t = MenuTarget{};
  if (rest.starts_with('~')) {
    if (!ms.is_open() || ms.page_stack().empty()) {
      problem.cat("no menu on screen for ~");
      return false;
    }
    for (const u16 id : ms.page_stack())
      t.chain.push_back(id);
    rest.remove_prefix(1);
    while (rest.starts_with('/') || rest.starts_with(' '))
      rest.remove_prefix(1);
  } else {
    t.chain.push_back(ms.root_page());
  }
  while (!rest.empty()) {
    if (const MenuItem* prev = t.item()) {
      const auto* sm = std::get_if<SubmenuData>(&prev->data);
      if (!sm) {
        problem.cat("\"", prev->label, "\" isn't a menu");
        return false;
      }
      if (t.chain.full()) {
        problem.cat("too many menus deep");
        return false;
      }
      t.chain.push_back(sm->target_page);
    }
    const MenuPage* page = t.page();
    usize used = 0;
    t.index = page ? match_item(*page, rest, used) : -1;
    if (t.index < 0) {
      problem.cat("no \"", sv_slice(rest, 0, 120), "\" in ");
      problem.cat(page ? sv_slice(page->title, 0, 40) : std::string_view("the menu"));
      return false;
    }
    rest.remove_prefix(used);
  }
  return true;
}

// The item as a resolved path's last part; `problem` gets "which item?" for the root itself.
MenuItem* resolve_menu_item(std::string_view path, MenuTarget& t, StringSink& problem) noexcept {
  if (!resolve_menu_path(path, t, problem))
    return nullptr;
  MenuItem* it = t.item();
  if (!it)
    problem.cat("which item?");
  return it;
}

// Runs an item as the menu would on select, with the menu closed. Returns what's wrong, or "".
std::string_view choose_menu_item(MenuItem& it) noexcept {
  auto& ms = menu_system();
  const bool was_open = ms.is_open();
  // the page the menu opens on, and the page return goes to from it
  const u16 page_before = ms.current_page();
  const MenuPage* pb = ms.page(page_before);
  const u16 parent_before = pb ? pb->parent() : kNoMenuPage;
  std::string_view problem = std::visit(
      Overloaded{
          [](ActionData& a) noexcept -> std::string_view {
            if (!a.fn)
              return "nothing to do on it";
            a.fn();
            return {};
          },
          [](IntRangeData& ir) noexcept -> std::string_view {
            if (!ir.on_fill)
              return "nothing to do on it";
            ir.on_fill();
            return {};
          },
          [](NumberData& nd) noexcept -> std::string_view {
            if (!nd.fill)
              return "nothing to do on it";
            nd.fill();
            return {};
          },
          [](ButtonsData& b) noexcept -> std::string_view {
            if (!b.press)
              return "nothing to do on it";
            b.press(0);  // as a list's scroll arrow: its first part
            return {};
          },
          [](ToggleData& t) noexcept -> std::string_view {
            if (!t.has_binding())
              return "can't be changed";
            t.write(!t.read());
            t.on_change();
            return {};
          },
          [](ChoiceData& ch) noexcept -> std::string_view {
            if (!ch.has_binding() || ch.options.empty())
              return "can't be changed";
            const i32 cur = ch.read_index();
            ch.write_index(cur < 0 ? 0 : (cur + 1) % static_cast<i32>(ch.options.size()));
            ch.on_change();
            return {};
          },
          [](DynamicValueData& dv) noexcept -> std::string_view {
            if (!dv.selectable)  // a line of text
              return "not something to choose";
            if (!dv.on_activate)
              return "nothing to do on it";
            dv.on_activate();
            return {};
          },
          [](SubmenuData&) noexcept -> std::string_view {
            return "a menu: list it, or name an item in it";
          },
          [&ms](BackData&) noexcept -> std::string_view {
            if (!ms.is_open())
              return "no menu on screen to go back in";
            ms.back();
            return {};
          },
          [](BindData& bd) noexcept -> std::string_view {
            if (!bd.valid())
              return "not something to choose";
            bd.record();  // as L on the row: its new buttons are pressed next
            return {};
          },
          [](auto&) noexcept -> std::string_view { return "not something to choose"; },
      },
      it.data);
  const bool moved = ms.current_page() != page_before;  // a page gone to (goto_page) while closed
  if (problem.empty() && !was_open &&
      (ms.is_open() || ms.editing() || ui::osk().active() || binds().is_recording() || ms.picking_row() ||
       moved)) {
    if (moved) {  // the menu opens where it was
      ms.goto_page(page_before);
      if (MenuPage* p = ms.page(page_before))
        p->set_parent(parent_before);
    }
    // read before set_open(false) puts it away: a keyboard the row opened goes, one the user had
    // put away with the menu stays
    const bool keyboard = ui::osk().active();
    ms.set_open(false);
    if (keyboard)
      ui::osk().close();
    if (binds().is_recording())  // with the menu closed nothing would read its buttons
      binds().cancel_record();
    return "it opened something to type or pick in: that needs the menu";
  }
  return problem;
}

std::string_view menu_item_runnable(const MenuItem& it) noexcept {
  if (it.no_row_bind)
    return "it needs the menu";
  if (!has_name(it))
    return "no name to find it by";
  return std::visit(
      Overloaded{
          [](const ActionData& a) noexcept -> std::string_view { return a.fn ? "" : "nothing to do on it"; },
          [](const IntRangeData& ir) noexcept -> std::string_view {
            return ir.on_fill ? "" : "a number: nothing to do on it";
          },
          [](const NumberData& nd) noexcept -> std::string_view {
            return nd.fill ? "" : "a number: nothing to do on it";
          },
          [](const ButtonsData& b) noexcept -> std::string_view {
            return !b.press ? "nothing to do on it" : b.n_parts > 1 ? "a row of several buttons" : "";
          },
          [](const ToggleData& t) noexcept -> std::string_view { return t.has_binding() ? "" : "can't be changed"; },
          [](const ChoiceData& ch) noexcept -> std::string_view {
            return ch.has_binding() && !ch.options.empty() ? "" : "can't be changed";
          },
          [](const DynamicValueData& dv) noexcept -> std::string_view {
            return dv.selectable && dv.on_activate ? "" : "nothing to do on it";
          },
          [](const SubmenuData&) noexcept -> std::string_view { return "a menu: name a row in it"; },
          [](const BindData&) noexcept -> std::string_view { return "already in the rebind menu"; },
          [](const auto&) noexcept -> std::string_view { return "not something to choose"; },
      },
      it.data);
}

bool menu_row_path(usize index, StringSink& out) noexcept {
  return menu_chain_path(menu_system().page_stack(), index, out);
}

bool menu_chain_path(std::span<const u16> stack, usize index, StringSink& out) noexcept {
  auto& ms = menu_system();
  if (stack.empty() || stack.front() != ms.root_page())
    return false;
  FixedString<kRowPathMax> path;
  bool first = true;
  // the row's name, "#n" for the nth of that name on its page
  auto add = [&](const MenuPage& page, usize i) noexcept {
    const MenuItem& it = page.items[i];
    if (!has_name(it))
      return false;
    const auto name = plain_label(it.label);
    if (name.empty())
      return false;
    i32 nth = 0;
    for (usize k = 0; k <= i; ++k) {
      if (has_name(page.items[k]) && plain_label(page.items[k].label).view() == name.view())
        ++nth;
    }
    if (!first)
      path.push_back('/');
    first = false;
    path.cat(name.view());
    if (nth > 1)
      path.cat("#", nth);
    return true;
  };
  for (usize s = 0; s + 1 < stack.size(); ++s) {
    const MenuPage* page = ms.page(stack[s]);
    if (!page)
      return false;
    bool found = false;
    for (usize i = 0; i < page->items.size() && !found; ++i) {
      const auto* sm = std::get_if<SubmenuData>(&page->items[i].data);
      if (sm && sm->target_page == stack[s + 1]) {
        if (!add(*page, i))
          return false;
        found = true;
      }
    }
    if (!found)
      return false;
  }
  const MenuPage* page = ms.page(stack.back());
  if (!page || index >= page->items.size() || !add(*page, index))
    return false;
  // it must name the row again (not cut short, not a longer name's start)
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  if (!resolve_menu_item(path.view(), t, ps) || t.chain.back() != stack.back() ||
      t.index != static_cast<i32>(index))
    return false;
  out.cat(path.view());
  return true;
}

bool run_menu_path(std::string_view path, StringSink& problem) noexcept {
  MenuTarget t;
  const MenuItem* it = resolve_menu_item(path, t, problem);
  return it && run_menu_item(*it, problem);
}

MenuItem* find_menu_key(u64 key, u16& page, usize& index) noexcept {
  auto& ms = menu_system();
  if (key == 0)
    return nullptr;
  if (MenuPage* p = ms.page(page); p && index < p->items.size() && p->items[index].key == key)
    return &p->items[index];  // where it was last time
  for (u16 id = 0; MenuPage* p = ms.page(id); ++id) {
    for (usize i = 0; i < p->items.size(); ++i) {
      if (p->items[i].key == key) {
        page = id;
        index = i;
        return &p->items[i];
      }
    }
  }
  return nullptr;
}

bool run_menu_item(const MenuItem& it_ref, StringSink& problem) noexcept {
  const MenuItem* it = &it_ref;
  if (const auto why = menu_item_runnable(*it); !why.empty()) {
    problem.cat(why);
    return false;
  }
  MenuItem item = *it;  // run from a copy: the action may build its page again over it
  const u32 notices = render::notice_count();
  if (const auto p = choose_menu_item(item); !p.empty()) {
    problem.cat(p);
    return false;
  }
  log_menu_item(item, notices);
  return true;
}

}  // namespace gz::app
