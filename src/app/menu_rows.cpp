#include "app/menu_rows.hpp"

#include <variant>

#include "app/menu_path.hpp"
#include "app/ui/builder.hpp"
#include "render/ui_frame.hpp"

namespace gz::app {

namespace {

void reset_binds() noexcept {
  binds().reset_defaults();
  render::post_notice("commands: back to their defaults");
}

// settings > rebind commands: the commands, then the menu rows added to it (built again when they change).
constinit u16 g_rebind_page = MenuBuilder::kNoPage;
constinit u32 g_rebind_rows_version = 0;

void fill_rebind_commands(MenuBuilder& rb) noexcept {
  for (usize g = 0; g < kCommandGroupCount; ++g) {
    rb.heading(kCommandGroupNames[g]);
    for (const CommandMeta& meta : kCommandMeta) {
      if (std::to_underlying(meta.group) == g)
        rb.bind_item(meta.id);
    }
  }
  const auto& bm = binds();
  bool heading = false;
  for (usize r = 0; r < kRowBindCount; ++r) {
    if (bm.row_path(r).empty())
      continue;
    if (!heading)
      rb.heading("menu rows");  // added with settings > add menu rows to rebind
    heading = true;
    rb.row_bind_item(r);
  }
  rb.end_group()
      .action("restore defaults", reset_binds)
      .hint("L: every command back to its default (gz's buttons)")
      .back("return");  // built again later: finalize_pages adds it only once
}

}  // namespace

void add_menu_rows_item(MenuBuilder& settings) noexcept {
  settings
      .action("add menu rows to rebind", []() noexcept {
        auto& ms = menu_system();
        ms.set_picking_row(true);
        ms.goto_page(ms.root_page());
        render::post_notice("adding menu rows: L on a row adds it to rebind commands");
      })
      .hint("walk through the menu: L on a row adds it to rebind commands, or takes it off again (B and return as ever)")
      .no_row_bind()
      .after("rebind commands");
}

void build_rebind_commands(MenuBuilder& rb) noexcept {
  g_rebind_page = rb.page_id();
  g_rebind_rows_version = binds().rows_version();
  fill_rebind_commands(rb);
}

void sync_rebind_page() noexcept {
  if (g_rebind_page == MenuBuilder::kNoPage || g_rebind_rows_version == binds().rows_version())
    return;
  g_rebind_rows_version = binds().rows_version();
  menu_system().rebuild_page(g_rebind_page, fill_rebind_commands);
}

void menu_rows_frame(MenuSystem& ms) noexcept {
  sync_rebind_page();
  if (ms.picking_row() && ms.current_page() == g_rebind_page)
    ms.set_picking_row(false);
}

// The selected row added to rebind commands, or taken off it if it's there.
void toggle_menu_row(BindManager& bm, MenuSystem& ms) noexcept {
  const MenuPage* p = ms.page(ms.current_page());
  if (!p || p->cursor >= p->items.size())
    return;
  if (const auto* bd = std::get_if<BindData>(&p->items[p->cursor].data); bd && bd->row < kRowBindCount) {
    const FixedString<kRowPathMax> was(bm.row_path(bd->row));  // a menu row's own bind row: taken off
    bm.set_row(bd->row, kBindNone, {});
    sync_rebind_page();
    render::post_noticef("taken off rebind commands: %s", was.c_str());
    return;
  }
  FixedString<kRowPathMax> path;
  auto ps = path.sink();
  if (!menu_item_runnable(p->items[p->cursor]).empty() || !menu_row_path(p->cursor, ps)) {
    render::post_notice("can't add this row to rebind commands");
    return;
  }
  const int row = bm.row_for_path(path.view());
  if (row >= 0 && bm.row_path(static_cast<usize>(row)) == path.view()) {
    bm.set_row(static_cast<usize>(row), kBindNone, {});
    sync_rebind_page();
    render::post_noticef("taken off rebind commands: %s", path.c_str());
    return;
  }
  if (row < 0) {
    render::post_noticef("rebind commands has %d menu rows already: take one off first",
                         static_cast<int>(kRowBindCount));
    return;
  }
  bm.set_row(static_cast<usize>(row), kBindNone, path.view());
  sync_rebind_page();
  render::post_noticef("added to rebind commands: %s", path.c_str());
}

// While adding menu rows, L on a row that isn't a menu or return adds it (or takes it off).
bool picks_menu_row(const BindManager& bm, MenuSystem& ms) noexcept {
  if (!ms.picking_row() || !bm.triggered(Command::MenuSelect))
    return false;
  const MenuPage* p = ms.page(ms.current_page());
  if (!p || p->cursor >= p->items.size())
    return false;
  const MenuItem& it = p->items[p->cursor];
  return !std::holds_alternative<SubmenuData>(it.data) && !std::holds_alternative<BackData>(it.data);
}

// Menu rows' buttons pressed this frame: their rows chosen, as L on them would (menu closed).
void run_menu_rows(const BindManager& bm) noexcept {
  for (usize r = 0; r < kRowBindCount; ++r) {
    if (!bm.row_triggered(r))
      continue;
    const FixedString<kRowPathMax> path(bm.row_path(r));
    FixedString<200> problem;
    auto ps = problem.sink();
    if (!run_menu_path(path.view(), ps))
      render::post_noticef("%s: %s", path.c_str(), problem.c_str());
  }
}

}  // namespace gz::app
