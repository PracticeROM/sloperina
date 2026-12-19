// Row binds: buttons that choose a menu row by its path (app/binds, app/menu_path).
#include <array>
#include <cassert>
#include <cstdio>
#include <string>
#include <string_view>
#include <variant>

#include "app/binds.hpp"
#include "app/menu_path.hpp"
#include "app/menu_rows.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"

using namespace gz;
using namespace gz::app;

namespace {

bool magic = false;
int warped = 0;
int other = 0;
u16 g_cheats = 0;
u16 g_warps = 0;
u16 g_saves = 0;
u16 g_rebind = 0;
int saved = 0;

// cheats > infinite magic, warps > (kokiri forest, kokiri forest, a menu), and a second warps page
// reached only by goto_page.
void build_menu() {
  auto& ms = menu_system();
  ms.reset();
  MenuBuilder root(ms, ms.root_page());
  root.submenu("cheats", [](MenuBuilder& c) {
    g_cheats = c.page_id();
    c.heading("toggles").toggle("infinite magic", magic);
  });
  root.submenu("warps", [](MenuBuilder& w) {
    g_warps = w.page_id();
    w.action("kokiri forest", []() noexcept { ++warped; })
        .action("Kokiri  Forest", []() noexcept { ++other; })
        .submenu("places", [](MenuBuilder&) {})
        .buttons("pair", 2, [](int) noexcept {})
        .action("needs the menu", []() noexcept {})
        .no_row_bind();
  });
  root.submenu("save / memfile management", [](MenuBuilder& m) {
    g_saves = m.page_id();
    m.action("save now", []() noexcept { ++saved; }).dynamic_value("", [](StringSink& o) noexcept { o.cat("x"); },
                                                                   true, []() noexcept {});
  });
  root.submenu("rebind commands", [](MenuBuilder& rb) {
    g_rebind = rb.page_id();
    build_rebind_commands(rb);
  });
  root.action("later row", []() noexcept {});
  add_menu_rows_item(root);  // right after rebind commands
  root.back("close");
  ms.finalize_pages();
}

void clear_rows() {
  for (usize r = 0; r < kRowBindCount; ++r)
    binds().set_row(r, kBindNone, {});
}

std::string row_path_of(u16 page, usize index) {
  auto& ms = menu_system();
  ms.open_chain(std::array<u16, 2>{ms.root_page(), page});
  FixedString<kRowPathMax> path;
  auto ps = path.sink();
  const bool ok = menu_row_path(index, ps);
  ms.set_open(false);
  return ok ? std::string(path.view()) : std::string("-");
}

void test_paths_of_rows() {
  build_menu();
  assert(row_path_of(g_cheats, 1) == "cheats/infinite magic");
  assert(row_path_of(g_cheats, 0) == "cheats/toggles");  // named (menu_item_runnable refuses it)
  assert(row_path_of(g_warps, 0) == "warps/kokiri forest");
  assert(row_path_of(g_warps, 1) == "warps/kokiri forest#2");  // the same name, as a path takes it
  assert(row_path_of(g_warps, 2) == "warps/places");

  // a page not opened by a row: no path
  auto& ms = menu_system();
  const u16 loose = *ms.create_page("loose");
  ms.rebuild_page(loose, [](MenuBuilder& b) noexcept { b.action("thing", []() noexcept {}); });
  ms.set_open(true);
  ms.goto_page(loose);
  FixedString<kRowPathMax> path;
  auto ps = path.sink();
  assert(!menu_row_path(0, ps));
  ms.set_open(false);
}

void test_runnable() {
  build_menu();
  const MenuPage* warps = menu_system().page(g_warps);
  assert(menu_item_runnable(warps->items[0]).empty());
  assert(!menu_item_runnable(warps->items[2]).empty());  // a menu
  const MenuPage* cheats = menu_system().page(g_cheats);
  assert(menu_item_runnable(cheats->items[1]).empty());
  assert(!menu_item_runnable(cheats->items[0]).empty());  // a heading
  assert(!menu_item_runnable(warps->items[3]).empty());  // several buttons: which one?
  assert(!menu_item_runnable(warps->items[4]).empty());  // marked as needing the menu
  assert(plain_path(" Warps / Kokiri  Forest#2 ").view() == "warps/kokiri forest#2");
}

void test_run_path() {
  build_menu();
  magic = false;
  warped = other = 0;
  FixedString<200> problem;
  auto ps = problem.sink();
  assert(run_menu_path("cheats/infinite magic", ps) && magic);
  assert(run_menu_path("warps/kokiri forest#2", ps) && other == 1 && warped == 0);
  assert(!run_menu_path("warps/lost woods", ps) && !problem.empty());
  problem.clear();
  auto ps2 = problem.sink();
  assert(!run_menu_path("warps/places", ps2) && !problem.empty());  // a menu
  assert(!menu_system().is_open());
}

void test_chords_fire_rows() {
  auto& bm = binds();
  bm.reset_defaults();
  clear_rows();
  bm.set_row(0, *parse_bind("R + d-up"), "cheats/infinite magic");
  bm.set_rows_enabled(true);
  bm.update(0);
  bm.update(btn::R);
  assert(!bm.row_triggered(0));
  bm.update(btn::R | btn::DUp);
  assert(bm.row_triggered(0));
  bm.update(btn::R | btn::DUp);
  assert(!bm.row_triggered(0));  // once per press
  bm.update(0);

  // the wrong order doesn't
  bm.update(btn::DUp);
  bm.update(btn::R | btn::DUp);
  assert(!bm.row_triggered(0));
  bm.update(0);

  // turned off (menu open): nothing
  bm.set_rows_enabled(false);
  bm.update(btn::R);
  bm.update(btn::R | btn::DUp);
  assert(!bm.row_triggered(0));
  bm.update(0);
  bm.set_rows_enabled(true);

  // a row of one button gives way to a command whose buttons hold it (the same as two commands)
  bm.set_row(1, *parse_bind("d-down"), "warps/kokiri forest");
  bm.set_bind(Command::SavePos, *parse_bind("d-down + d-left"));
  bm.set_enabled(Command::SavePos, true);
  bm.update(btn::DDown);
  assert(bm.row_triggered(1));
  bm.update(btn::DDown | btn::DLeft);
  assert(bm.triggered(Command::SavePos));
  bm.update(0);

  // no path: a free slot (no buttons: added, unbound)
  bm.set_row(2, kBindNone, "warps/places");
  assert(bm.row_path(2) == "warps/places");
  bm.set_row(2, *parse_bind("L"), "");
  assert(bm.row_bind(2) == kBindNone && bm.row_path(2).empty());
  clear_rows();
  bm.reset_defaults();
}

// Rows are known by key: the same row gets the same key when the menu is built again, rows of the
// same label on a page differ, and a free slot is the first without a path.
void test_row_keys() {
  build_menu();
  auto& ms = menu_system();
  const MenuPage* warps = ms.page(g_warps);
  const u64 forest = warps->items[0].key;
  const u64 forest2 = warps->items[1].key;  // "Kokiri  Forest": another label, another key
  const u64 magic = ms.page(g_cheats)->items[1].key;
  assert(forest != 0 && forest2 != 0 && magic != 0 && forest != forest2 && forest != magic);
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  assert(resolve_menu_item("warps/kokiri forest#2", t, ps)->key == forest2);
  build_menu();
  assert(ms.page(g_warps)->items[0].key == forest && ms.page(g_cheats)->items[1].key == magic);
  const u16 loose = *ms.create_page("loose");  // opened by no row of the top menu: no keys
  ms.rebuild_page(loose, [](MenuBuilder& b) noexcept { b.action("thing", []() noexcept {}); });
  assert(ms.page(loose)->items[0].key == 0);

  u16 page = 0;
  usize index = 0;
  assert(find_menu_key(magic, page, index) == &ms.page(g_cheats)->items[1] && page == g_cheats && index == 1);
  assert(!find_menu_key(12345, page, index));

  auto& bm = binds();
  clear_rows();
  assert(bm.free_row() == 0);
  bm.set_row(0, *parse_bind("L"), "cheats/infinite magic", magic);
  bm.set_row(1, kBindNone, "warps/kokiri forest", forest);
  assert(bm.row_of_key(forest) == 1 && bm.row_of_key(magic) == 0 && bm.row_of_key(forest2) == -1);
  assert(bm.free_row() == 2 && bm.row_of_key(0) == -1);
  bm.set_row(1, kBindNone, {}, forest);  // freed: its key goes too
  assert(bm.row_of_key(forest) == -1 && bm.row_key(1) == 0);
  bm.set_row(2, kBindNone, "typed/by hand");  // a path without a key until found
  assert(bm.row_key(2) == 0);
  bm.set_row_key(2, forest2);
  assert(bm.row_of_key(forest2) == 2);
  clear_rows();
}

// The recorder, as the menu drives it: let go, press the buttons in order, let go, then select (L)
// keeps them or back (B) leaves the row as it was.
void record(std::initializer_list<u32> frames) {
  auto& bm = binds();
  u32 was = 0;
  for (const u32 held : frames) {
    bm.update(held);
    (void)bm.record_frame(held, held & ~was);
    was = held;
  }
}

void test_recording_rows() {
  auto& bm = binds();
  bm.reset_defaults();
  clear_rows();

  // added: unbound, a free slot no more
  bm.set_row(0, kBindNone, "cheats/infinite magic");
  assert(bm.row_path(0) == "cheats/infinite magic" && bm.row_bind(0) == kBindNone);
  assert(bm.free_row() == 1);
  const u32 version = bm.rows_version();

  // a free slot isn't recorded
  bm.start_record_row(1);
  assert(!bm.is_recording());

  // recorded as a command's row is
  bm.start_record_row(0);
  assert(bm.is_recording_row(0));
  record({0, btn::R, btn::R | btn::DUp, 0, btn::L});
  assert(!bm.is_recording());
  assert(bm.row_bind(0) == *parse_bind("R + d-up"));
  assert(bm.row_path(0) == "cheats/infinite magic");
  assert(bm.rows_version() != version);

  // cancelled: the buttons stay
  bm.start_record_row(0);
  record({0, btn::ZL, 0, btn::B});
  assert(bm.row_bind(0) == *parse_bind("R + d-up"));

  // L held at the start: unbound, still added
  bm.update(btn::L);
  bm.start_record_row(0);
  std::array<u32, 40> holding{};
  holding.fill(btn::L);
  u32 was = btn::L;
  for (const u32 held : holding) {
    bm.update(held);
    (void)bm.record_frame(held, held & ~was);
    was = held;
  }
  assert(!bm.is_recording());
  assert(bm.row_path(0) == "cheats/infinite magic" && bm.row_bind(0) == kBindNone);
  bm.update(0);

  // the BindData of a menu row: its buttons and recording, never required
  bm.set_row(0, *parse_bind("zr"), "cheats/infinite magic");
  const BindData bd{.row = 0};
  assert(bd.valid() && bd.bind() == *parse_bind("zr") && !bd.required() && !bd.recording());
  bd.record();
  assert(bd.recording() && !BindData{.cmd = Command::MenuOpen}.recording());
  bm.cancel_record();

  // restore defaults leaves the menu rows
  bm.set_row(3, *parse_bind("zl"), "warps/places");
  bm.reset_defaults();
  assert(bm.row_path(3) == "warps/places");
  clear_rows();
}

// Adding menu rows ends with the menu; "add / remove the selected row" has no buttons to start with.
void test_picking() {
  build_menu();
  auto& ms = menu_system();
  ms.set_open(true);
  ms.set_picking_row(true);
  assert(ms.picking_row());
  ms.set_open(false);
  assert(!ms.picking_row());
  assert(kCommandMeta[std::to_underlying(Command::BindRow)].default_bind == kBindNone);
}

// A name holding " / " (save / memfile management): one spelling everywhere, so a row under it is found
// again after a reload; nameless rows can't be added; a row bind runs only what could be added.
void test_names_and_refusals() {
  build_menu();
  assert(row_path_of(g_saves, 0) == "save/memfile management/save now");
  FixedString<200> problem;
  auto ps = problem.sink();
  saved = 0;
  assert(run_menu_path("save / memfile management/save now", ps) && saved == 1);
  assert(run_menu_path(plain_path("save / memfile management/save now").view(), ps) && saved == 2);
  const MenuPage* saves = menu_system().page(g_saves);
  assert(!menu_item_runnable(saves->items[1]).empty());  // no name
  problem.clear();
  auto ps2 = problem.sink();
  assert(!run_menu_path("warps/needs the menu", ps2) && problem.view() == "it needs the menu");
}

// A recording of a menu row is cancelled when the row changes under it; held L on an unbound one takes
// it off rebind commands.
void test_recording_and_set_row() {
  auto& bm = binds();
  bm.reset_defaults();
  clear_rows();
  bm.set_row(0, kBindNone, "cheats/infinite magic");
  bm.start_record_row(0);
  bm.set_row(0, kBindNone, {});
  assert(!bm.is_recording());
  bm.set_row(1, kBindNone, "warps/places");
  bm.update(btn::L);
  bm.start_record_row(1);
  u32 was = btn::L;
  for (int i = 0; i < 40; ++i) {
    bm.update(btn::L);
    (void)bm.record_frame(btn::L, btn::L & ~was);
    was = btn::L;
  }
  assert(!bm.is_recording() && bm.row_path(1).empty());
  bm.update(0);
  clear_rows();
}

// Rebind commands: built again when the menu rows change, with its return row; the selected row added
// and taken off; a menu row's own bind row taken off there.
void test_rebind_page() {
  build_menu();
  clear_rows();
  auto& ms = menu_system();
  auto count_rows = [&](auto is) {
    usize n = 0;
    for (const MenuItem& it : ms.page(g_rebind)->items)
      n += is(it) ? 1 : 0;
    return n;
  };
  auto is_back = [](const MenuItem& it) { return std::holds_alternative<BackData>(it.data); };
  auto is_row = [](const MenuItem& it) {
    const auto* bd = std::get_if<BindData>(&it.data);
    return bd && bd->row < kRowBindCount;
  };
  assert(count_rows(is_back) == 1 && count_rows(is_row) == 0);

  ms.open_chain(std::array<u16, 2>{ms.root_page(), g_cheats});
  ms.show_item(1);  // infinite magic
  toggle_menu_row(binds(), ms);
  assert(binds().row_path(0) == "cheats/infinite magic" && binds().row_bind(0) == kBindNone);
  assert(count_rows(is_back) == 1 && count_rows(is_row) == 1);
  toggle_menu_row(binds(), ms);
  assert(binds().row_path(0).empty() && count_rows(is_row) == 0 && count_rows(is_back) == 1);

  binds().set_row(2, kBindNone, "warps/places-gone");  // a row that's gone: taken off from its bind row
  sync_rebind_page();
  ms.open_chain(std::array<u16, 2>{ms.root_page(), g_rebind});
  const MenuPage* rp = ms.page(g_rebind);
  for (usize i = 0; i < rp->items.size(); ++i) {
    if (is_row(rp->items[i]))
      ms.show_item(i);
  }
  toggle_menu_row(binds(), ms);
  assert(binds().row_path(2).empty() && count_rows(is_row) == 0);

  // "add menu rows to rebind" needs the menu: chosen with it closed, it's put back
  ms.set_open(false);
  FixedString<200> problem;
  auto ps = problem.sink();
  assert(!run_menu_path("add menu rows to rebind", ps));
  MenuTarget t;
  MenuItem* add = resolve_menu_item("add menu rows to rebind", t, ps);
  assert(add);
  const MenuPage* top = ms.page(ms.root_page());
  assert(t.index >= 1 && top->items[static_cast<usize>(t.index) - 1].label == "rebind commands");
  MenuItem copy = *add;
  assert(!choose_menu_item(copy).empty() && !ms.picking_row() && !ms.is_open());
  clear_rows();
}

}  // namespace

int main() {
  test_paths_of_rows();
  test_runnable();
  test_run_path();
  test_chords_fire_rows();
  test_row_keys();
  test_recording_rows();
  test_picking();
  test_names_and_refusals();
  test_recording_and_set_row();
  test_rebind_page();
  std::printf("test_row_binds: all checks passed\n");
  return 0;
}
