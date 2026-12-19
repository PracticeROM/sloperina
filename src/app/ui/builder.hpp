#pragma once

#include <string_view>
#include <type_traits>
#include <utility>

#include "app/binds.hpp"
#include "app/settings.hpp"
#include "app/ui/menu.hpp"
#include "platform/log.hpp"

namespace gz::app {

// Fluent builder for declarative menu construction.
//
// A builder whose page could not be created (all kMaxMenuPages used) has page_id() == kNoPage and
// silently ignores every call, so feature on_menu() code never needs to check.
//
// The rows' functions are GZ_OUTLINE: every on_menu() calls them dozens of times, and a row's item
// (its callbacks included) built inline at each call would cost more than the call.
class MenuBuilder {
 public:
  static constexpr u16 kNoPage = 0xFFFFu;

  constexpr MenuBuilder(MenuSystem& sys, u16 page_id) noexcept : sys_(sys), page_id_(page_id) {}

  constexpr u16 page_id() const noexcept { return page_id_; }

  // --- Structure -------------------------------------------------------------------------------

  GZ_OUTLINE
  MenuBuilder& heading(std::string_view text) noexcept {
    if (push(MenuItem{.label = text, .indent = 0, .data = HeadingData{}}))
      grouping_ = true;
    return *this;
  }

  MenuBuilder& end_group() noexcept {
    grouping_ = false;
    return *this;
  }

  GZ_OUTLINE
  MenuBuilder& label(std::string_view text, bool plain = false) noexcept {
    push(item(text, LabelData{.plain = plain}));
    return *this;
  }

  MenuBuilder& blank() noexcept { return label("", false); }

  // A return row: not indented, and the group goes on after it.
  GZ_OUTLINE
  MenuBuilder& back(std::string_view text = "return") noexcept {
    push(MenuItem{.label = text, .indent = 0, .data = BackData{}});
    return *this;
  }

  // Returns a builder for the submenu `title` on this page, creating it if needed; a submenu with
  // the same title is reused so several features can add to e.g. "debug".
  MenuBuilder submenu(std::string_view title) noexcept {
    if (MenuPage* p = page()) {
      for (const auto& it : p->items) {
        if (const auto* sm = std::get_if<SubmenuData>(&it.data); sm && it.label == title)
          return MenuBuilder(sys_, sm->target_page);
      }
    }
    if (!page())
      return MenuBuilder(sys_, kNoPage);
    const auto sub_id = sys_.create_page(title);
    if (!sub_id.has_value())
      return MenuBuilder(sys_, kNoPage);
    if (push(item(title, SubmenuData{.target_page = *sub_id}))) {
      sys_.link_page(*sub_id, page_id_);
      if (MenuPage* sub = sys_.page(*sub_id))
        sub->key = last_item()->key;  // the page is the row that opens it
    }
    return MenuBuilder(sys_, *sub_id);
  }

  // A submenu row opening the existing page `target`.
  GZ_OUTLINE
  MenuBuilder& submenu_link(std::string_view title, u16 target) noexcept {
    if (push(item(title, SubmenuData{.target_page = target})))
      sys_.link_page(target, page_id_);
    return *this;
  }

  template <typename BuildFn>
    requires std::is_invocable_v<BuildFn&, MenuBuilder&>
  MenuBuilder& submenu(std::string_view title, BuildFn&& build_sub) noexcept {
    MenuBuilder sub = submenu(title);
    if (sub.page())
      build_sub(sub);
    return *this;
  }

  // --- Widgets ---------------------------------------------------------------------------------

  GZ_OUTLINE
  MenuBuilder& toggle(std::string_view text, bool& bound, SmallAction<> on_change = {}) noexcept {
    push(item(text, ToggleData{.ptr = &bound, .on_change = on_change}));
    return *this;
  }

  // A toggle backed by a setting in settings.ini.
  MenuBuilder& setting_toggle(std::string_view text, bool& bound, SmallAction<> on_change = {}) noexcept {
    return toggle(text, bound, on_change);
  }

  GZ_OUTLINE
  MenuBuilder& check(std::string_view text, SmallFn<bool(), 16> get,
                     SmallFn<void(bool), 16> set) noexcept {
    push(item(text, ToggleData{.get = get, .set = set}));
    return *this;
  }

  GZ_OUTLINE
  MenuBuilder& int_range(std::string_view text, i32& bound, i32 min_v, i32 max_v, i32 step = 1,
                         SmallAction<> on_change = {}) noexcept {
    push(item(text, IntRangeData{.ptr = &bound,
                                 .min_val = min_v,
                                 .max_val = max_v,
                                 .step = step,
                                 .on_change = on_change}));
    return *this;
  }

  GZ_OUTLINE
  MenuBuilder& choice(std::string_view text, i32& bound,
                      std::span<const std::string_view> options,
                      SmallAction<> on_change = {}) noexcept {
    push(item(text, ChoiceData{.ptr = &bound, .options = options, .on_change = on_change}));
    return *this;
  }

  template <typename Enum>
    requires std::is_enum_v<Enum>
  MenuBuilder& choice(std::string_view text, Enum& bound,
                      std::span<const std::string_view> options,
                      SmallAction<> on_change = {}) noexcept {
    Enum* ptr = &bound;
    push(item(text, ChoiceData{.options = options,
                               .on_change = on_change,
                               .get = [ptr]() noexcept -> i32 {
                                 return static_cast<i32>(std::to_underlying(*ptr));
                               },
                               .set = [ptr](i32 v) noexcept { *ptr = static_cast<Enum>(v); }}));
    return *this;
  }

  // A choice over an index computed from / written back to some other state.
  GZ_OUTLINE
  MenuBuilder& choice(std::string_view text, SmallFn<i32(), 8> get, SmallFn<void(i32), 8> set,
                      std::span<const std::string_view> options,
                      SmallAction<> on_change = {}) noexcept {
    push(item(text, ChoiceData{.options = options, .on_change = on_change, .get = get, .set = set}));
    return *this;
  }

  // Choices backed by a setting in settings.ini.
  template <typename T>
    requires(std::same_as<T, i32> || std::is_enum_v<T>)
  MenuBuilder& setting_choice(std::string_view text, T& bound,
                              std::span<const std::string_view> options,
                              SmallAction<> on_change = {}) noexcept {
    return choice(text, bound, options, on_change);
  }

  GZ_OUTLINE
  MenuBuilder& action(std::string_view text, SmallAction<> fn) noexcept {
    push(item(text, ActionData{.fn = fn}));
    return *this;
  }

  // A number read and written through `get` / `set` (kNumUnknown: not known), from `min_v` up to
  // `max` (none: no maximum); `fill` runs on L.
  GZ_OUTLINE
  MenuBuilder& number(std::string_view text, SmallFn<i32(), 16> get, SmallFn<void(i32), 16> set,
                      i32 min_v = 0, SmallFn<i32(), 16> max = {}, SmallAction<16> fill = {}) noexcept {
    push(item(text, NumberData{.get = get, .set = set, .max = max, .min_val = min_v, .fill = fill}));
    return *this;
  }

  // An action row with a value shown after its label.
  GZ_OUTLINE
  MenuBuilder& action_value(std::string_view text, SmallAction<> fn,
                            SmallFn<void(StringSink&), 16> value) noexcept {
    push(item(text, ActionData{.fn = fn, .text = value}));
    return *this;
  }

  // Buttons in a row: `n_parts` buttons, d-left/right picks one, L presses it (`press(part)`);
  // `line` writes the row's text.
  GZ_OUTLINE
  MenuBuilder& buttons(std::string_view text, u8 n_parts, SmallFn<void(int), 16> press,
                       SmallFn<void(StringSink&), 16> line = {}) noexcept {
    push(item(text, ButtonsData{.press = press, .text = line, .n_parts = n_parts}));
    return *this;
  }

  GZ_OUTLINE
  MenuBuilder& bind_item(Command cmd) noexcept {
    // No fixed hint: MenuSystem's default_hint_for() follows the current MenuSelect bind.
    push(item(kCommandMeta[std::to_underlying(cmd)].label, BindData{.cmd = cmd}));
    return *this;
  }

  // Menu row `row`'s bind (settings > rebind commands), named by its path.
  GZ_OUTLINE
  MenuBuilder& row_bind_item(usize row) noexcept {
    push(item(binds().row_path(row), BindData{.row = static_cast<u8>(row)}));
    return *this;
  }

  GZ_OUTLINE
  MenuBuilder& dynamic_value(std::string_view text, SmallFn<void(StringSink&)> format,
                             bool selectable = false, SmallAction<> on_activate = {},
                             SmallFn<void(int)> on_change = {}) noexcept {
    push(item(text, DynamicValueData{.format = format,
                                     .selectable = selectable,
                                     .on_activate = on_activate,
                                     .on_change = on_change}));
    return *this;
  }

  // --- Modifiers of the last row ---------------------------------------------------------------

  // The name in the notice when the row changes ("": no notice).
  GZ_OUTLINE
  MenuBuilder& log_label(std::string_view text) noexcept {
    if (MenuItem* it = last_item())
      it->log_label = text;
    return *this;
  }

  // The hint while the row is being edited (MenuSystem::start_edit without a hint); `alone`: the
  // menu then shows only it.
  GZ_OUTLINE
  MenuBuilder& edit_hint(std::string_view text, bool alone = false) noexcept {
    if (MenuItem* it = last_item()) {
      it->edit_hint = text;
      it->edit_alone = alone;
    }
    return *this;
  }

  // A value shown after a checkbox's or an action's label.
  GZ_OUTLINE
  MenuBuilder& value(SmallFn<void(StringSink&), 16> fn) noexcept {
    if (auto* t = last_as<ToggleData>())
      t->text = fn;
    else if (auto* a = last_as<ActionData>())
      a->text = fn;
    return *this;
  }

  // d-up/down on the row first go to `fn`, which returns true if it used them.
  GZ_OUTLINE
  MenuBuilder& on_move(SmallFn<bool(int), 16> fn) noexcept {
    if (MenuItem* it = last_item())
      it->on_move = fn;
    return *this;
  }

  // The part of the row's line that shows the cursor while selected.
  GZ_OUTLINE
  MenuBuilder& item_cursor(MenuCursorFn fn) noexcept {
    if (MenuItem* it = last_item())
      it->cursor = fn;
    return *this;
  }

  // A buttons row's hint for each part; `repeat`: L held presses again; `first`: moved onto, the
  // first part is picked.
  MenuBuilder& part_hints(std::span<const std::string_view> hints, bool repeat = false,
                          bool first = false) noexcept {
    if (auto* b = last_as<ButtonsData>()) {
      b->part_hints = hints;
      b->press_repeat = repeat;
      b->first_part = first;
    }
    return *this;
  }

  // A buttons row's part picked when the page is built (as import/export starts on export).
  MenuBuilder& start_part(u8 part) noexcept {
    if (auto* b = last_as<ButtonsData>())
      b->part = part < b->n_parts ? part : u8{0};
    return *this;
  }

  // A number's value as shown (in place of the number; no "/ max" then).
  MenuBuilder& number_format(void (*fn)(i32 val, StringSink& out) noexcept) noexcept {
    if (auto* nd = last_as<NumberData>())
      nd->format = fn;
    else if (auto* ir = last_as<IntRangeData>())
      ir->format = fn;
    return *this;
  }

  MenuBuilder& hint(std::string_view text) noexcept {
    if (MenuItem* it = last_item())
      it->hint = text;
    return *this;
  }

  // The last row can't be given a row bind (its action needs the menu).
  MenuBuilder& no_row_bind() noexcept {
    if (MenuItem* it = last_item())
      it->no_row_bind = true;
    return *this;
  }

  // Moves the last row to the top of the page.
  MenuBuilder& to_front() noexcept {
    MenuPage* p = page();
    if (!p || p->items.size() < 2)
      return *this;
    const MenuItem moved = p->items.back();
    for (usize i = p->items.size() - 1; i > 0; --i)
      p->items[i] = p->items[i - 1];
    p->items[0] = moved;
    return *this;
  }

  // Moves the last row to just after the row labelled `label` (none such: it stays last).
  MenuBuilder& after(std::string_view label) noexcept {
    MenuPage* p = page();
    if (!p || p->items.size() < 2)
      return *this;
    usize at = p->items.size() - 1;
    for (usize i = 0; i + 1 < p->items.size(); ++i) {
      if (p->items[i].label == label)
        at = i + 1;
    }
    const MenuItem moved = p->items.back();
    for (usize i = p->items.size() - 1; i > at; --i)
      p->items[i] = p->items[i - 1];
    p->items[at] = moved;
    return *this;
  }

  MenuBuilder& indent(u8 level) noexcept {
    if (MenuItem* it = last_item())
      it->indent = level;
    return *this;
  }

  MenuBuilder& icon(render::GamePic pic) noexcept {
    if (MenuItem* it = last_item())
      it->icon = pic;
    return *this;
  }

  MenuBuilder& gfx_icon(u8 code) noexcept {
    if (MenuItem* it = last_item())
      it->gfx_icon = code;
    return *this;
  }

  MenuBuilder& grid(bool g = true, u8 squeeze_from = 0) noexcept {
    if (MenuItem* it = last_item()) {
      it->grid = g;
      it->squeeze_from = squeeze_from;
    }
    return *this;
  }

  MenuBuilder& choice_icons(std::span<const render::GamePic> icons) noexcept {
    if (auto* ch = last_as<ChoiceData>())
      ch->choice_icons = icons;
    return *this;
  }

  MenuBuilder& on_fill(SmallAction<> fn) noexcept {
    if (auto* ir = last_as<IntRangeData>())
      ir->on_fill = fn;
    return *this;
  }

  // L activates the last value row when pressed (not on release, as on number rows).
  MenuBuilder& activate_on_press() noexcept {
    if (auto* dv = last_as<DynamicValueData>())
      dv->activate_on_press = true;
    return *this;
  }

  MenuBuilder& cursor(bool (*fn)(i16& start, i16& len) noexcept) noexcept {
    if (auto* dv = last_as<DynamicValueData>())
      dv->cursor = fn;
    return *this;
  }

  MenuBuilder& on_change(SmallFn<void(int)> fn) noexcept {
    if (auto* dv = last_as<DynamicValueData>())
      dv->on_change = fn;
    return *this;
  }

  // --- Page-level settings ---------------------------------------------------------------------

  MenuBuilder& pinned(usize top, usize bottom = 0) noexcept {
    if (MenuPage* p = page()) {
      p->pinned = top;
      p->pinned_end = bottom;
    }
    return *this;
  }

  // A page of text: d-up/down scroll it, L presses its selected row (the return).
  MenuBuilder& scroll_text(bool on = true) noexcept {
    if (MenuPage* p = page())
      p->scroll_text = on;
    return *this;
  }

  // A list inside the page: rows [first, + rows) show `items` things from `top` on, with a scroll
  // bar of their own; the panel is kept as wide as `widest` (at `indent`).
  MenuBuilder& inner_list(i32 first, i32 rows, i32 items, i32 top, std::string_view widest = {},
                          u8 indent = 0) noexcept {
    if (MenuPage* p = page()) {
      p->inner_first = first;
      p->inner_rows = rows;
      p->inner_items = items;
      p->inner_top = top;
      p->inner_widest = widest;
      p->inner_indent = indent;
    }
    return *this;
  }

  MenuBuilder& footer_rows(usize n) noexcept {
    if (MenuPage* p = page())
      p->footer = n;
    return *this;
  }

  MenuBuilder& on_enter(SmallAction<> fn) noexcept {
    if (MenuPage* p = page())
      p->on_enter = fn;
    return *this;
  }

 private:
  MenuPage* page() const noexcept { return sys_.page(page_id_); }

  MenuItem item(std::string_view text, MenuItemPayload data) const noexcept {
    return MenuItem{.label = text, .indent = grouping_ ? u8{1} : u8{0}, .data = data};
  }

  GZ_OUTLINE
  bool push(const MenuItem& it) noexcept {
    MenuPage* p = page();
    if (!p)
      return false;
    if (p->items.full()) {  // said in the log each time: which of the two limits it met
      if (p->items.size() >= kMaxItemsPerPage)
        platform::log_printf("menu %.*s: more than %d items", static_cast<int>(p->title.size()), p->title.data(),
                             static_cast<int>(kMaxItemsPerPage));
      else
        platform::log_printf("menu pool full (%.*s)", static_cast<int>(p->title.size()), p->title.data());
      return false;
    }
    MenuItem keyed = it;
    const u64 page_key = page_id_ == sys_.root_page() ? kMenuRootKey : p->key;
    if (page_key != 0 && !it.label.empty()) {
      u32 nth = 1;
      for (const MenuItem& other : p->items)
        nth += other.label.size() == it.label.size() && other.label == it.label ? 1u : 0u;
      keyed.key = menu_key(page_key, it.label, nth);
    }
    return p->items.push_back(keyed);
  }

  MenuItem* last_item() noexcept {
    MenuPage* p = page();
    return (p && !p->items.empty()) ? &p->items.back() : nullptr;
  }

  template <typename T>
  T* last_as() noexcept {
    MenuItem* it = last_item();
    return it ? std::get_if<T>(&it->data) : nullptr;
  }

  MenuSystem& sys_;
  u16 page_id_;
  bool grouping_ = false;
};

// The page `name` under scene > environment: `body` adds its rows, then a "return" row and a
// one-row footer showing `status`. `hint` is the hint of the row that opens it.
template <typename Body>
  requires std::is_invocable_v<Body&, MenuBuilder&>
void environment_page(MenuBuilder& root, std::string_view name, std::string_view hint, Body&& body,
                      SmallFn<void(StringSink&)> status) noexcept {
  root.submenu("scene").submenu("environment", [&](MenuBuilder& env) {
    env.submenu(name, [&](MenuBuilder& m) {
         body(m);
         m.back("return").dynamic_value("", status, false).footer_rows(1);
       }).hint(hint);
  });
}

}  // namespace gz::app
