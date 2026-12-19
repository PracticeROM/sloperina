#include "app/menu_rows.hpp"

#include <array>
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

// Where each menu row's row was last found (find_menu_key starts there).
struct RowSpot {
  u16 page = 0;
  usize index = 0;
};
constinit std::array<RowSpot, kRowBindCount> g_row_spots{};
constinit u32 g_keys_found_version = 0xFFFFFFFFu;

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

void menu_rows_frame(MenuSystem& ms) noexcept {
  find_row_keys();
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
  const MenuItem& it = p->items[p->cursor];
  FixedString<kRowPathMax> path;
  auto ps = path.sink();
  if (it.key == 0 || !menu_item_runnable(it).empty() || !menu_row_path(p->cursor, ps)) {
    render::post_notice("can't add this row to rebind commands");
    return;
  }
  if (const int row = bm.row_of_key(it.key); row >= 0) {
    bm.set_row(static_cast<usize>(row), kBindNone, {});
    sync_rebind_page();
    render::post_noticef("taken off rebind commands: %s", path.c_str());
    return;
  }
  const int row = bm.free_row();
  if (row < 0) {
    render::post_noticef("rebind commands has %d menu rows already: take one off first",
                         static_cast<int>(kRowBindCount));
    return;
  }
  bm.set_row(static_cast<usize>(row), kBindNone, path.view(), it.key);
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
    const MenuItem* it = find_menu_key(bm.row_key(r), g_row_spots[r].page, g_row_spots[r].index);
    if (!it)
      render::post_noticef("%s: not in the menu now", path.c_str());
    else if (!run_menu_item(*it, ps))
      render::post_noticef("%s: %s", path.c_str(), problem.c_str());
  }
}

}  // namespace gz::app
