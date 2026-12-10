#include "app/ui/menu.hpp"

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/state_machine.hpp"
#include "core/string.hpp"

namespace gz::app {

namespace {

constexpr usize kMinVisibleRows = 6;
constexpr usize kMaxVisibleRows = 22;
constexpr u32 kColorTitle = 0xF5D685u;
constexpr u32 kColorNormal = 0xECE8DEu;
constexpr u32 kColorSelected = 0xFFFFFFu;
constexpr u32 kColorMuted = 0x969187u;
constexpr u32 kColorOn = 0xF5D685u;
constexpr u32 kColorOff = 0x969187u;

constinit MenuSystem g_menu{};

struct ItemPool {
  std::array<std::array<MenuItem, kMenuChunkItems>, kMenuChunks> chunks{};
  std::array<u16, kMenuChunks> given_back{};
  usize n_given_back = 0;
  usize n_used = 0;  // chunks handed out at least once
};
constinit ItemPool g_items{};

std::string_view default_hint_for(const MenuItem& it) noexcept {
  if (!it.hint.empty())
    return it.hint;
  return std::visit(Overloaded{
                        [](const BindData& bd) -> std::string_view {
                          if (bd.cmd < Command::Count &&
                              kCommandMeta[static_cast<usize>(bd.cmd)].required) {
                            return "L: rebind (press the new buttons in order, let go, then L to "
                                   "keep it; needed: can't be unbound)";
                          }
                          return "L: rebind (press the new buttons in order, let go, then L to keep "
                                 "it)   L held: unbound";
                        },
                        [](const auto&) -> std::string_view { return {}; },
                    },
                    it.data);
}

void format_int_value(const IntRangeData& ir, i32 val, StringSink& out) noexcept {
  if (ir.format)
    ir.format(val, out);
  else
    out.cat(val);
}

render::GamePic effective_icon(const MenuItem& it) noexcept {
  if (const auto* ch = std::get_if<ChoiceData>(&it.data)) {
    if (ch->has_binding() && !ch->choice_icons.empty()) {
      const i32 idx = ch->read_index();
      if (idx >= 0 && static_cast<usize>(idx) < ch->choice_icons.size())
        return ch->choice_icons[static_cast<usize>(idx)];
    }
  }
  return it.icon;
}

// Translates `raw` and expands its "{bind_*}" placeholders.
template <usize N>
FixedString<N> expand_tr(std::string_view raw) noexcept {
  FixedString<N> out;
  auto sink = out.sink();
  binds().expand(tr(raw), sink);
  return out;
}

// Item count excluding footer rows.
usize list_end_of(const MenuPage& p) noexcept {
  return p.items.size() > p.footer ? p.items.size() - p.footer : 0;
}


}  // namespace

MenuSystem& menu_system() noexcept { return g_menu; }

bool MenuItems::full() const noexcept {
  if (count_ >= kMaxItemsPerPage)
    return true;
  return count_ % kMenuChunkItems == 0 && g_items.n_given_back == 0 && g_items.n_used >= kMenuChunks;
}

MenuItem& MenuItems::operator[](usize i) noexcept {
  return g_items.chunks[chunks_[i / kMenuChunkItems] - 1u][i % kMenuChunkItems];
}

const MenuItem& MenuItems::operator[](usize i) const noexcept {
  return g_items.chunks[chunks_[i / kMenuChunkItems] - 1u][i % kMenuChunkItems];
}

bool MenuItems::push_back(const MenuItem& it) noexcept {
  if (full())
    return false;
  if (count_ % kMenuChunkItems == 0) {
    const u16 chunk = g_items.n_given_back > 0 ? g_items.given_back[--g_items.n_given_back]
                                               : static_cast<u16>(g_items.n_used++);
    chunks_[count_ / kMenuChunkItems] = static_cast<u16>(chunk + 1u);
  }
  (*this)[count_++] = it;
  return true;
}

void MenuItems::clear() noexcept {
  for (u16& c : chunks_) {
    if (c != 0)
      g_items.given_back[g_items.n_given_back++] = static_cast<u16>(c - 1u);
    c = 0;
  }
  count_ = 0;
}

void MenuItems::reset_pool() noexcept {
  g_items.n_given_back = 0;
  g_items.n_used = 0;
}

void MenuSystem::reset() noexcept {
  pages_.clear();
  MenuItems::reset_pool();
  stack_.clear();
  open_ = false;
  nav_dir_ = 0;
  select_held_ = false;
  select_used_as_mod_ = false;
  stop_edit();
  (void)create_page("sloperinaGZ");
}

std::optional<u16> MenuSystem::create_page(std::string_view title) noexcept {
  if (pages_.full())
    return std::nullopt;
  const auto id = static_cast<u16>(pages_.size());
  pages_.push_back(MenuPage{.title = title});
  return id;
}

void MenuSystem::rebuild_page(u16 page_id, SmallFn<void(MenuBuilder&)> build) noexcept {
  MenuPage* p = page(page_id);
  if (!p)
    return;
  p->items.clear();
  MenuBuilder b(*this, page_id);
  build(b);
  ensure_valid_cursor(*p);
}

MenuPage* MenuSystem::page(u16 id) noexcept {
  return id < pages_.size() ? &pages_[id] : nullptr;
}

void MenuSystem::set_visible_rows(usize rows) noexcept {
  if (rows < kMinVisibleRows)
    rows = kMinVisibleRows;
  if (rows > kMaxVisibleRows)
    rows = kMaxVisibleRows;
  visible_rows_ = rows;
}

void MenuSystem::ensure_valid_cursor(MenuPage& p) noexcept {
  if (p.items.empty()) {
    p.cursor = 0;
    p.scroll = 0;
    return;
  }
  const usize list_end = list_end_of(p);
  if (list_end == 0) {
    p.cursor = 0;
    p.scroll = 0;
    return;
  }
  if (p.cursor >= list_end)
    p.cursor = list_end - 1;
  if (!is_selectable(p.items[p.cursor])) {
    // Master menu_refresh: search down from previous cursor, then fall back up.
    const usize from = p.cursor;
    bool found = false;
    for (usize i = from; i < list_end && !found; ++i) {
      if ((found = is_selectable(p.items[i])))
        p.cursor = i;
    }
    for (usize i = from; i-- > 0 && !found;) {
      if ((found = is_selectable(p.items[i])))
        p.cursor = i;
    }
  }
  update_scroll(p);
}

MenuSystem::ScrollLayout MenuSystem::compute_scroll_layout(const MenuPage& p) const noexcept {
  ScrollLayout l;
  l.list_end = list_end_of(p);
  const usize pin_top = p.pinned < l.list_end ? p.pinned : l.list_end;
  const usize pin_bot = (p.pinned_end <= l.list_end - pin_top) ? p.pinned_end : 0;
  l.scroll_start = pin_top;
  l.scroll_end = l.list_end - pin_bot;
  l.scroll_count = l.scroll_end > l.scroll_start ? l.scroll_end - l.scroll_start : 0;
  const usize rows = effective_visible_rows();
  const usize overhead = pin_top + pin_bot + (p.footer > 0 ? p.footer + 1 : 0);
  l.avail = rows > overhead + 1 ? rows - overhead : 1;
  return l;
}

void MenuSystem::update_scroll(MenuPage& p) noexcept {
  const auto [list_end, scroll_start, scroll_end, scroll_count, avail] = compute_scroll_layout(p);
  (void)list_end;
  if (scroll_count <= avail) {
    p.scroll = 0;
    return;
  }
  if (p.cursor >= scroll_start && p.cursor < scroll_end) {
    const usize rel = p.cursor - scroll_start;
    // Pull immediately preceding unselectable heading/label into view.
    usize want_top = rel;
    while (want_top > 0 && !is_selectable(p.items[scroll_start + want_top - 1]))
      --want_top;
    if (want_top < p.scroll)
      p.scroll = want_top;
    if (rel >= p.scroll + avail)
      p.scroll = rel - avail + 1;
  }
  if (p.scroll + avail > scroll_count)
    p.scroll = scroll_count - avail;
  // Never let a Heading end the visible window.
  if (avail > 1 && p.scroll + avail <= scroll_count) {
    const usize last_vis = scroll_start + p.scroll + avail - 1;
    if (std::holds_alternative<HeadingData>(p.items[last_vis].data) && p.scroll > 0)
      --p.scroll;
  }
}

void MenuSystem::finalize_pages() noexcept {
  for (usize i = 0; i < pages_.size(); ++i) {
    auto& p = pages_[i];
    if (i > 0) {
      const usize list_end = list_end_of(p);
      bool has_back = false;
      for (usize k = 0; k < list_end && !has_back; ++k)
        has_back = std::holds_alternative<BackData>(p.items[k].data);
      if (!has_back && !p.items.full()) {
        // Insert return before the footer rows (appending when there are none).
        p.items.push_back(MenuItem{});
        for (usize k = p.items.size() - 1; k > list_end; --k)
          p.items[k] = p.items[k - 1];
        p.items[list_end] = MenuItem{.label = "return", .indent = 0, .data = BackData{}};
      }
    }
    ensure_valid_cursor(p);
  }
}

void MenuSystem::set_open(bool o) noexcept {
  open_ = o;
  nav_dir_ = 0;
  select_held_ = false;
  select_used_as_mod_ = false;
  if (!open_) {
    stop_edit();
    if (stack_.size() == 1 && stack_.back() != 0)
      stack_.clear();
    return;
  }
  if (stack_.empty() && !pages_.empty())
    stack_.push_back(0);
  if (auto* p = page(current_page())) {
    if (p->on_enter)
      p->on_enter();
    ensure_valid_cursor(*p);
  }
}

void MenuSystem::goto_page(u16 page_id) noexcept {
  if (page_id >= pages_.size())
    return;
  if (!stack_.full())
    stack_.push_back(page_id);
  nav_dir_ = 1;
  if (auto* sub = page(page_id)) {
    if (sub->on_enter)
      sub->on_enter();
    ensure_valid_cursor(*sub);
  }
}

void MenuSystem::refresh_page(u16 page_id) noexcept {
  if (auto* p = page(page_id))
    ensure_valid_cursor(*p);
}

void MenuSystem::start_edit(MenuEditFn fn, std::string_view hint, bool alone) noexcept {
  edit_fn_ = fn;
  edit_hint_ = hint;
  edit_alone_ = alone;
}

void MenuSystem::stop_edit() noexcept {
  edit_fn_ = {};
  edit_hint_ = {};
  edit_alone_ = false;
}

void MenuSystem::move_cursor(int delta) noexcept {
  MenuPage* p = page(current_page());
  if (!p || p->items.empty())
    return;
  const usize list_end = list_end_of(*p);
  if (list_end == 0)
    return;
  const isize n = static_cast<isize>(list_end);
  isize idx = static_cast<isize>(p->cursor);
  for (isize step = 0; step < n; ++step) {
    idx = (idx + delta + n) % n;
    if (is_selectable(p->items[static_cast<usize>(idx)]))
      break;
  }
  p->cursor = static_cast<usize>(idx);
  update_scroll(*p);
}

void MenuSystem::adjust_item(int delta, bool big) noexcept {
  MenuPage* p = page(current_page());
  if (!p || p->cursor >= p->items.size())
    return;
  MenuItem& it = p->items[p->cursor];
  std::visit(Overloaded{
                 [delta](ToggleData& t) noexcept {
                   // d-left sets false, d-right sets true.
                   const bool next = (delta > 0);
                   if (t.has_binding() && t.read() != next) {
                     t.write(next);
                     t.on_change();
                   }
                 },
                 [delta, big](IntRangeData& ir) noexcept {
                   if (!ir.ptr)
                     return;
                   const i32 lo = ir.min_val;
                   const i32 hi = ir.max_val;
                   const i32 step = ir.step > 0 ? ir.step : 1;
                   const i32 mult = big ? (ir.big_step > 1 ? ir.big_step : 10) : 1;
                   const i32 cur = *ir.ptr;
                   i32 v = cur + delta * step * mult;
                   if (big) {
                     // Big step stops at min/max unless already at the end, then wraps.
                     if (delta > 0) {
                       if (cur >= hi)
                         v = ir.wrap ? lo : hi;
                       else if (v > hi)
                         v = hi;
                     } else {
                       if (cur <= lo)
                         v = ir.wrap ? hi : lo;
                       else if (v < lo)
                         v = lo;
                     }
                   } else if (ir.wrap && hi >= lo) {
                     if (v > hi)
                       v = lo;
                     else if (v < lo)
                       v = hi;
                   } else {
                     if (v < lo)
                       v = lo;
                     if (v > hi)
                       v = hi;
                   }
                   if (v != cur) {
                     *ir.ptr = v;
                     ir.on_change();
                   }
                 },
                 [delta](ChoiceData& ch) noexcept {
                   if (!ch.has_binding() || ch.options.empty())
                     return;
                   const i32 cur = ch.read_index();
                   const i32 n = static_cast<i32>(ch.options.size());
                   const i32 next = ((cur + delta) % n + n) % n;
                   if (next != cur) {
                     ch.write_index(next);
                     ch.on_change();
                   }
                 },
                 [delta, big](DynamicValueData& dv) noexcept {
                   if (dv.on_change)
                     dv.on_change(big ? delta * 10 : delta);
                 },
                 [](auto&) noexcept {},
             },
             it.data);
}

void MenuSystem::activate_item() noexcept {
  MenuPage* p = page(current_page());
  if (!p || p->cursor >= p->items.size())
    return;
  MenuItem& it = p->items[p->cursor];
  std::visit(Overloaded{
                 [this](const SubmenuData& sm) noexcept {
                   if (!stack_.full())
                     goto_page(sm.target_page);
                 },
                 [](ToggleData& t) noexcept {
                   if (t.has_binding()) {
                     t.write(!t.read());
                     t.on_change();
                   }
                 },
                 [](IntRangeData& ir) noexcept {
                   if (ir.on_fill)
                     ir.on_fill();
                 },
                 [this](const ChoiceData&) noexcept { adjust_item(1, false); },
                 [](const DynamicValueData& dv) noexcept { dv.on_activate(); },
                 [](const ActionData& act) noexcept { act.fn(); },
                 [this](const BackData&) noexcept { go_back(); },
                 [](const BindData& bd) noexcept {
                   if (bd.cmd < Command::Count)
                     binds().start_record(bd.cmd);
                 },
                 [](const auto&) noexcept {},
             },
             it.data);
}

void MenuSystem::go_back() noexcept {
  if (edit_fn_) {
    stop_edit();
    return;
  }
  if (stack_.size() > 1) {
    stack_.pop_back();
    nav_dir_ = -1;
    if (auto* p = page(current_page()))
      ensure_valid_cursor(*p);
  } else {
    set_open(false);
  }
}

void MenuSystem::open_alone(u16 page_id) noexcept {
  if (page_id >= pages_.size())
    return;
  stack_.clear();
  stack_.push_back(page_id);
  set_open(true);
}

void MenuSystem::open_chain(std::span<const u16> chain) noexcept {
  if (chain.empty())
    return;
  stack_.clear();
  for (const u16 id : chain) {
    if (id < pages_.size() && !stack_.full())
      stack_.push_back(id);
  }
  open_ = false;
  set_open(true);
}

void MenuSystem::handle_input(u32 fired, bool select_pressed, bool back_pressed) noexcept {
  if (!open_)
    return;
  if (edit_fn_) {
    if (back_pressed || !edit_fn_(fired, select_pressed ? btn::L : 0u, fired))
      stop_edit();
    return;
  }
  if (back_pressed) {
    go_back();
    return;
  }
  if (fired & btn::DUp)
    move_cursor(-1);
  if (fired & btn::DDown)
    move_cursor(1);
  if (fired & btn::DLeft)
    adjust_item(-1, false);
  if (fired & btn::DRight)
    adjust_item(1, false);
  if (select_pressed)
    activate_item();
}

void MenuSystem::handle_binds(BindManager& bm, u32 held, u32 pressed) noexcept {
  if (!open_)
    return;
  if (bm.is_recording()) {
    (void)bm.record_frame(held, pressed);
    return;
  }
  if (edit_fn_) {
    if (bm.triggered(Command::MenuReturn) || bm.triggered(Command::MenuBack) ||
        !edit_fn_(held, pressed, pressed)) {
      stop_edit();
    }
    return;
  }
  if (bm.triggered(Command::MenuReturn) || bm.triggered(Command::MenuBack)) {
    go_back();
    return;
  }

  // On number rows (IntRangeData, and DynamicValueData with on_change), L + d-left/right steps
  // by 10x, and releasing L without having stepped activates the row.
  MenuPage* p = page(current_page());
  bool on_number = false;
  if (p && p->cursor < p->items.size()) {
    const auto& data = p->items[p->cursor].data;
    const auto* dv = std::get_if<DynamicValueData>(&data);
    on_number = std::holds_alternative<IntRangeData>(data) ||
                (dv && dv->on_change && !dv->activate_on_press);
  }
  const bool sel_down = bm.held(Command::MenuSelect, held);

  if (bm.repeated(Command::MenuUp))
    move_cursor(-1);
  if (bm.repeated(Command::MenuDown))
    move_cursor(1);

  using Step = std::pair<Command, int>;
  for (const auto& [cmd, dir] : {Step{Command::MenuLeft, -1}, Step{Command::MenuRight, 1}}) {
    if (!bm.repeated(cmd))
      continue;
    const bool big = on_number && sel_down;
    select_used_as_mod_ |= big;
    adjust_item(dir, big);
  }

  if (on_number) {
    if (bm.triggered(Command::MenuSelect)) {
      select_held_ = true;
      select_used_as_mod_ = false;
    } else if (select_held_ && !sel_down) {
      select_held_ = false;
      if (!select_used_as_mod_)
        activate_item();
      select_used_as_mod_ = false;
    }
  } else {
    select_held_ = false;
    select_used_as_mod_ = false;
    if (bm.triggered(Command::MenuSelect))
      activate_item();
  }
}

void MenuSystem::render(render::TextPanel& out, i32 scale) const noexcept {
  out.clear();
  if (!open_ || pages_.empty())
    return;

  const u16 pid = current_page();
  if (pid >= pages_.size())
    return;
  const MenuPage& p = pages_[pid];

  out.visible = true;
  out.is_menu = true;
  out.show_controls = !edit_alone_;
  out.edit_alone = edit_alone_;
  out.page_id = pid;
  out.nav_dir = nav_dir_;
  nav_dir_ = 0;
  out.selected_item_id = static_cast<i32>(p.cursor);
  out.x = 24;
  out.y = 24;
  out.scale = scale > 0 ? scale : 2;
  out.scale_units = core_settings().menu_scale;
  out.menu_opacity = core_settings().menu_opacity;

  const auto& bm = binds();
  out.bind_select = bm.bind(Command::MenuSelect);
  out.bind_return = bm.bind(Command::MenuReturn);
  out.bind_menu = bm.bind(Command::MenuOpen);

  // Build breadcrumb: "sloperinaGZ > link > position"
  FixedString<192> crumb;
  for (usize i = 0; i < stack_.size(); ++i) {
    const u16 id = stack_[i];
    if (id >= pages_.size())
      continue;
    if (i > 0)
      crumb.cat(" > ");
    crumb.cat(tr(pages_[id].title));
  }
  if (crumb.empty())
    crumb.cat(tr(p.title));
  out.set_crumb(crumb.view());

  out.put_text(0, 0, crumb.view(), kColorTitle);
  out.set_row_meta(0, render::RowKind::Title, 0, false, crumb.view());
  out.put_text(0, 1, "--------------------------------", kColorMuted);
  out.set_row_meta(1, render::RowKind::Gap, 0, false, {});

  // Pre-scan ALL items on the page so panel width/height stay stable while scrolling.
  FixedString<64> widest_lbl;
  FixedString<40> widest_val;
  FixedString<256> widest_hint;
  bool any_hint = !edit_hint_.empty();
  bool any_check = false;

  for (usize i = 0; i < p.items.size(); ++i) {
    const MenuItem& it = p.items[i];
    const auto lbl = expand_tr<128>(it.label);
    if (lbl.size() + static_cast<usize>(it.indent) * 2u > widest_lbl.size())
      widest_lbl.assign(lbl.view());
    if (std::holds_alternative<ToggleData>(it.data))
      any_check = true;
    const auto hraw = default_hint_for(it);
    if (!hraw.empty()) {
      any_hint = true;
      const auto hexp = expand_tr<256>(hraw);
      if (hexp.size() > widest_hint.size())
        widest_hint.assign(hexp.view());
    }
    if (const auto* ch = std::get_if<ChoiceData>(&it.data)) {
      for (const auto opt : ch->options) {
        const auto topt = tr(opt);
        if (topt.size() > widest_val.size())
          widest_val.assign(topt);
      }
    } else if (const auto* ir = std::get_if<IntRangeData>(&it.data)) {
      FixedString<32> tmp;
      auto s = tmp.sink();
      format_int_value(*ir, ir->max_val, s);
      if (tmp.size() > widest_val.size())
        widest_val.assign(tmp.view());
    } else if (const auto* bd = std::get_if<BindData>(&it.data)) {
      if (bd->cmd < Command::Count) {
        const auto btxt = format_bind(bm.bind(bd->cmd));
        if (btxt.size() > widest_val.size())
          widest_val.assign(btxt.view());
      }
    }
  }
  out.has_any_hint = any_hint;
  out.has_any_check = any_check;
  out.set_widest(widest_lbl.view(), widest_val.view(), widest_hint.view());

  if (edit_alone_) {
    out.set_hint(expand_tr<256>(edit_hint_).view());
    return;
  }

  // Emit visible rows: pinned top, scrolled middle, pinned bottom, optional gap + footer.
  const auto [list_end, scroll_start, scroll_end, scroll_count, avail] = compute_scroll_layout(p);

  const usize vis_end =
      (p.scroll + avail < scroll_count) ? (scroll_start + p.scroll + avail) : scroll_end;

  usize row = 2;
  auto emit_item = [&](usize i) {
    if (row >= render::kPanelRows)
      return;
    const MenuItem& it = p.items[i];
    const bool sel = (i == p.cursor) && is_selectable(it);
    const u32 fg = !is_selectable(it) ? kColorMuted : (sel ? kColorSelected : kColorNormal);
    const auto lbl = expand_tr<128>(it.label);
    const usize col_off = 2u + static_cast<usize>(it.indent) * 2u;
    const bool is_heading = std::holds_alternative<HeadingData>(it.data);

    out.put_text(0, row, sel ? "> " : "  ", fg);
    out.put_text(col_off, row, lbl.view(), is_heading ? kColorTitle : fg);

    auto& rm = out.row_meta[row];
    rm.item_id = static_cast<i32>(i);
    rm.icon = effective_icon(it);
    rm.gfx_icon = it.gfx_icon;
    rm.grid = it.grid;
    rm.squeeze_from = it.squeeze_from;

    std::visit(
        Overloaded{
            [&](const HeadingData&) noexcept {
              out.set_row_meta(row, render::RowKind::Heading, 0, false, lbl.view());
            },
            [&](const LabelData& ld) noexcept {
              if (lbl.empty()) {
                out.set_row_meta(row, render::RowKind::Gap, 0, false, {});
              } else {
                out.set_row_meta(row, render::RowKind::Line, it.indent, false, lbl.view());
                out.row_meta[row].plain = ld.plain;
              }
            },
            [&](const SubmenuData&) noexcept {
              out.put_text(32, row, ">", fg);
              out.set_row_meta(row, render::RowKind::Submenu, it.indent, sel, lbl.view(), ">");
            },
            [&](const ToggleData& t) noexcept {
              if (!t.has_binding()) {
                out.set_row_meta(row, render::RowKind::Item, it.indent, sel, lbl.view());
                return;
              }
              const bool on = t.read();
              out.put_text(30, row, on ? "[on]" : "[off]", on ? kColorOn : kColorOff);
              out.set_row_meta(row, on ? render::RowKind::ToggleOn : render::RowKind::ToggleOff,
                               it.indent, sel, lbl.view(), on ? "[on]" : "[off]");
            },
            [&](const IntRangeData& ir) noexcept {
              if (!ir.ptr) {
                out.set_row_meta(row, render::RowKind::Item, it.indent, sel, lbl.view());
                return;
              }
              FixedString<32> num;
              auto sink = num.sink();
              format_int_value(ir, *ir.ptr, sink);
              out.put_text(30, row, num.view(), fg);
              out.set_row_meta(row, render::RowKind::Item, it.indent, sel, lbl.view(), num.view());
              out.row_meta[row].is_choice = true;
            },
            [&](const BindData& bd) noexcept {
              if (bd.cmd >= Command::Count) {
                out.set_row_meta(row, render::RowKind::Item, it.indent, sel, lbl.view());
                return;
              }
              FixedString<64> btxt =
                  bm.is_recording(bd.cmd) ? bm.record_text() : format_bind(bm.bind(bd.cmd));
              out.put_text(28, row, btxt.view(), fg);
              out.set_row_meta(row, render::RowKind::Item, it.indent, sel, lbl.view(), btxt.view());
            },
            [&](const ChoiceData& ch) noexcept {
              std::string_view val = "?";
              if (ch.has_binding() && !ch.options.empty()) {
                const i32 idx = ch.read_index();
                if (idx >= 0 && static_cast<usize>(idx) < ch.options.size())
                  val = tr(ch.options[static_cast<usize>(idx)]);
              }
              out.put_text(28, row, val, fg);
              out.set_row_meta(row, render::RowKind::Item, it.indent, sel, lbl.view(), val);
              out.row_meta[row].is_choice = true;
            },
            [&](const DynamicValueData& dv) noexcept {
              FixedString<64> val;
              if (dv.format) {
                auto sink = val.sink();
                dv.format(sink);
              }
              const auto kind = dv.selectable ? render::RowKind::Item : render::RowKind::Line;
              if (lbl.empty()) {
                // No label: the value is the row's whole text.
                out.put_text(col_off, row, val.view(), fg);
                out.set_row_meta(row, kind, it.indent, sel, val.view());
                out.row_meta[row].plain = dv.plain;
                return;
              }
              if (!val.empty())
                out.put_text(28, row, val.view(), fg);
              out.set_row_meta(row, kind, it.indent, sel, lbl.view(), val.view());
              out.row_meta[row].plain = dv.plain;
            },
            [&](const BackData&) noexcept {
              out.set_row_meta(row, render::RowKind::Back, it.indent, sel, lbl.view());
            },
            [&](const ActionData&) noexcept {
              out.set_row_meta(row, render::RowKind::Item, it.indent, sel, lbl.view());
            },
        },
        it.data);
    if (const auto* dv = std::get_if<DynamicValueData>(&it.data); sel && dv && dv->cursor) {
      i16 start = 0;
      i16 len = 0;
      if (dv->cursor(start, len)) {
        rm.cursor_start = start;
        rm.cursor_len = len;
      }
    }
    ++row;
  };

  for (usize i = 0; i < scroll_start; ++i)
    emit_item(i);

  out.scroll_first = static_cast<i32>(row);
  for (usize i = scroll_start + p.scroll; i < vis_end; ++i)
    emit_item(i);
  out.scroll_visible = static_cast<i32>(vis_end - (scroll_start + p.scroll));
  out.scroll_total = static_cast<i32>(scroll_count);
  out.scroll_top = static_cast<i32>(p.scroll);

  for (usize i = scroll_end; i < list_end; ++i)
    emit_item(i);

  if (p.footer > 0 && row < render::kPanelRows) {
    out.set_row_meta(row++, render::RowKind::Gap, 0, false, {});
    for (usize i = list_end; i < p.items.size(); ++i)
      emit_item(i);
  }

  out.rows = row;

  // Hint for active bind recorder, edit mode, or currently selected item.
  std::string_view hint;
  if (bm.is_recording())
    hint = bm.record_hint();
  else if (edit_fn_ && !edit_hint_.empty())
    hint = edit_hint_;
  else if (p.cursor < p.items.size())
    hint = default_hint_for(p.items[p.cursor]);
  if (!hint.empty() || bm.is_recording()) {
    const auto hexp = expand_tr<256>(hint);
    out.set_hint(hexp.view());
  }
}

}  // namespace gz::app
