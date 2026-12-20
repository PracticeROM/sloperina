// The rebind menu (app/rebind_menu): every command and menu row in one list by category, search, existing
// binds; menu rows given buttons in row slots (app/binds) and found by path or key (app/menu_path).
#include <array>
#include <cassert>
#include <cstdio>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/menu_path.hpp"
#include "app/rebind_menu.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "render/ui_frame.hpp"

using namespace gz;
using namespace gz::app;

namespace {

bool magic = false;
int warped = 0;
int other = 0;
int lost = 0;
u16 g_cheats = 0;
u16 g_warps = 0;
u16 g_saves = 0;
u16 g_rebind = 0;
int saved = 0;

constexpr usize kManyRows = 30;
constexpr std::array<std::string_view, kManyRows> kMany = {
    "row 00", "row 01", "row 02", "row 03", "row 04", "row 05", "row 06", "row 07", "row 08", "row 09",
    "row 10", "row 11", "row 12", "row 13", "row 14", "row 15", "row 16", "row 17", "row 18", "row 19",
    "row 20", "row 21", "row 22", "row 23", "row 24", "row 25", "row 26", "row 27", "row 28", "row 29",
};

// cheats > infinite magic, warps > (kokiri forest, kokiri forest, places > lost woods, ...), link > a row
// that is a command's, a page of many rows, and rebind commands.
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
        .submenu("places", [](MenuBuilder& p) { p.action("lost woods", []() noexcept { ++lost; }); })
        .buttons("pair", 2, [](int) noexcept {})
        .action("needs the menu", []() noexcept {})
        .no_row_bind();
  });
  root.submenu("link", [](MenuBuilder& l) {
    l.submenu("position", [](MenuBuilder& p) {
       p.action("save position ({savepos})", []() noexcept {})
           .action("levitate", []() noexcept {})    // a menu below: not "levitate on/off"
           .action("ragdoll", []() noexcept {});    // the command's whole name: it is
     })
        .action("void out", []() noexcept {})
        .action("Reload  Map", []() noexcept {})  // a command's name (in another category)
        .toggle("free camera", magic);            // "free camera on/off"
  });
  root.submenu("save / memfile management", [](MenuBuilder& m) {
    g_saves = m.page_id();
    m.action("save now", []() noexcept { ++saved; }).dynamic_value("", [](StringSink& o) noexcept { o.cat("x"); },
                                                                   true, []() noexcept {});
  });
  root.submenu("many", [](MenuBuilder& m) {
    for (const std::string_view name : kMany)
      m.action(name, []() noexcept {});
  });
  root.submenu("trips", [](MenuBuilder& t) {  // two menus named forest
    t.submenu("child", [](MenuBuilder& c) {
      c.submenu("forest", [](MenuBuilder& f) { f.action("entrance", []() noexcept {}); });
    });
    t.submenu("adult", [](MenuBuilder& a) {
      a.submenu("forest", [](MenuBuilder& f) { f.action("entrance", []() noexcept {}); });
      a.submenu("lake", [](MenuBuilder& f) { f.action("entrance", []() noexcept {}); });
    });
  });
  root.submenu("rebind commands", [](MenuBuilder& rb) {
    g_rebind = rb.page_id();
    build_rebind_commands(rb);
  });
  root.action("later row", []() noexcept {});
  root.back("close");
  ms.finalize_pages();
}

void clear_rows() {
  for (usize r = 0; r < kRowBindCount; ++r)
    binds().set_row(r, kBindNone, {});
}

u64 key_of(std::string_view path) {
  MenuTarget t;
  FixedString<200> problem;
  auto ps = problem.sink();
  const MenuItem* it = resolve_menu_item(path, t, ps);
  assert(it);
  return it->key;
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

// A list as lines: "# category", "c name" (a command), "r name" (a menu row), "x path" (a lost slot).
std::vector<std::string> lines_of(RebindList which, std::string_view filter = {}) {
  std::vector<std::string> out;
  rebind_lines(which, filter, [&out](const RebindLine& line) noexcept {
    const char* kind = line.kind == RebindLine::Kind::Heading   ? "# "
                       : line.kind == RebindLine::Kind::Command ? "c "
                       : line.kind == RebindLine::Kind::Row     ? "r "
                                                                : "x ";
    out.push_back(std::string(kind) + std::string(line.text));
    return true;
  });
  return out;
}

usize find_line(const std::vector<std::string>& lines, const std::string& want) {
  for (usize i = 0; i < lines.size(); ++i)
    if (lines[i] == want)
      return i;
  return lines.size();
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

// A name holding " / " (save / memfile management): one spelling everywhere, so a row under it is found
// again after a reload; a row bind runs only what could be given buttons.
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

  // no buttons or no path: a free slot
  bm.set_row(2, kBindNone, "warps/places");
  assert(bm.row_path(2).empty() && bm.free_row() == 2);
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
  const u64 magic_key = ms.page(g_cheats)->items[1].key;
  assert(forest != 0 && forest2 != 0 && magic_key != 0 && forest != forest2 && forest != magic_key);
  assert(key_of("warps/kokiri forest#2") == forest2);
  build_menu();
  assert(ms.page(g_warps)->items[0].key == forest && ms.page(g_cheats)->items[1].key == magic_key);
  const u16 loose = *ms.create_page("loose");  // opened by no row of the top menu: no keys
  ms.rebuild_page(loose, [](MenuBuilder& b) noexcept { b.action("thing", []() noexcept {}); });
  assert(ms.page(loose)->items[0].key == 0);

  u16 page = 0;
  usize index = 0;
  assert(find_menu_key(magic_key, page, index) == &ms.page(g_cheats)->items[1] && page == g_cheats && index == 1);
  assert(!find_menu_key(12345, page, index));

  auto& bm = binds();
  clear_rows();
  assert(bm.free_row() == 0);
  bm.set_row(0, *parse_bind("L"), "cheats/infinite magic", magic_key);
  bm.set_row(1, *parse_bind("ZL"), "warps/kokiri forest", forest);
  assert(bm.row_of_key(forest) == 1 && bm.row_of_key(magic_key) == 0 && bm.row_of_key(forest2) == -1);
  assert(bm.free_row() == 2 && bm.row_of_key(0) == -1);
  bm.set_row(1, kBindNone, {}, forest);  // freed: its key goes too
  assert(bm.row_of_key(forest) == -1 && bm.row_key(1) == 0);
  bm.set_row(2, *parse_bind("ZR"), "typed/by hand");  // a path without a key until found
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

void hold_l_to_unbind() {
  auto& bm = binds();
  u32 was = btn::L;
  for (int i = 0; i < 40; ++i) {
    bm.update(btn::L);
    (void)bm.record_frame(btn::L, btn::L & ~was);
    was = btn::L;
  }
  bm.update(0);
}

// A menu row takes a slot when its buttons are recorded, keeps it while it has buttons, and gives it
// back when they're cancelled or unbound.
void test_recording_rows() {
  build_menu();
  auto& bm = binds();
  bm.reset_defaults();
  clear_rows();
  const u64 magic_key = key_of("cheats/infinite magic");
  const BindData bd{.key = magic_key};
  assert(bd.valid() && bd.slot() == -1 && bd.bind() == kBindNone && !bd.required() && !bd.recording());

  // L on it: a slot taken, with its path, while its buttons are recorded
  bd.record();
  assert(bm.is_recording_row(0) && bd.recording() && bd.slot() == 0);
  assert(bm.row_path(0) == "cheats/infinite magic" && bm.free_row() == 1);
  record({0, btn::R, btn::R | btn::DUp, 0, btn::L});
  assert(!bm.is_recording() && bd.bind() == *parse_bind("R + d-up") && bm.row_key(0) == magic_key);
  const u32 version = bm.rows_version();

  // again: the same slot; cancelled, the buttons stay
  bd.record();
  assert(bm.is_recording_row(0));
  record({0, btn::ZL, 0, btn::B});
  assert(bd.bind() == *parse_bind("R + d-up") && bm.rows_version() == version);

  // L held at the start: unbound, the slot free again
  bm.update(btn::L);
  bd.record();
  hold_l_to_unbind();
  assert(!bm.is_recording() && bd.slot() == -1 && bm.row_path(0).empty() && bm.rows_version() != version);

  // a new one cancelled (back, or the menu closed): its slot free again
  bd.record();
  record({0, btn::ZL, 0, btn::B});
  assert(bd.slot() == -1 && bm.row_path(0).empty());
  bd.record();
  bm.cancel_record();
  assert(bd.slot() == -1 && bm.row_path(0).empty());
  bd.record();
  menu_system().set_open(true);
  menu_system().set_open(false);
  assert(!bm.is_recording() && bd.slot() == -1);

  // a recording ends when its slot is set under it
  bm.set_row(0, *parse_bind("zr"), "cheats/infinite magic", magic_key);
  bd.record();
  bm.set_row(0, *parse_bind("zl"), "cheats/infinite magic", magic_key);
  assert(!bm.is_recording() && bd.bind() == *parse_bind("zl"));

  // the same new row recorded again: the same slot, its path kept
  bm.set_row(0, kBindNone, {});
  bd.record();
  bd.record();
  assert(bm.is_recording_row(0) && bm.row_path(0) == "cheats/infinite magic");
  record({0, btn::ZL, 0, btn::L});
  assert(bm.row_bind(0) == *parse_bind("ZL") && bm.row_of_key(magic_key) == 0);

  // a recording started over a new row's: that row's slot given back
  bd.record();
  assert(bm.row_of_key(magic_key) == 0);
  BindData{.cmd = Command::SavePos}.record();
  assert(bm.is_recording(Command::SavePos) && bm.row_of_key(magic_key) == 0);  // it had buttons: kept
  bm.cancel_record();
  bm.set_row(0, kBindNone, {});
  bd.record();
  BindData{.cmd = Command::SavePos}.record();
  assert(bm.row_path(0).empty() && bm.free_row() == 0);
  bm.cancel_record();

  // every slot in use: nothing is recorded
  for (usize r = 0; r < kRowBindCount; ++r)
    bm.set_row(r, *parse_bind("zl"), "x/y", 1000 + r);
  BindData{.key = key_of("warps/kokiri forest")}.record();
  assert(!bm.is_recording());

  // restore defaults leaves the menu rows
  bm.reset_defaults();
  assert(bm.row_path(3) == "x/y");
  clear_rows();
}

// The whole list: menu first, then the command groups not in the top menu, then the top menu's rows in
// their order; A-Z in each; a row named as a command of its category is left to the command.
void test_whole_list() {
  build_menu();
  clear_rows();
  binds().reset_defaults();
  const auto all = lines_of(RebindList::All);
  std::vector<std::string> heads;
  for (const auto& l : all)
    if (l[0] == '#')
      heads.push_back(l);
  const std::vector<std::string> want_heads = {"# menu",  "# frame advance", "# scene", "# watches",
                                               "# debug", "# cheats",        "# warps", "# link",
                                               "# save / memfile management",  "# many", "# trips"};
  assert(heads == want_heads);
  // menu: its commands and the top menu's own row, A-Z
  const usize menu = find_line(all, "# menu");
  assert(all[menu + 1] == "c back" && all[menu + 2] == "r later row" && all[menu + 3] == "c menu down");
  // cheats: the toggle (not its heading)
  const usize cheats = find_line(all, "# cheats");
  assert(all[cheats + 1] == "r infinite magic" && all[cheats + 2] == "# warps");
  // warps: both forests, a row a page down by its page's name; not the buttons pair or what needs the menu
  const usize warps = find_line(all, "# warps");
  assert(iequals(all[warps + 1], "r kokiri forest") && iequals(all[warps + 2], "r kokiri forest"));
  assert(all[warps + 3] == "r places / lost woods" && all[warps + 4] == "# link");
  // link: save position once, the command's (its row, a page down, has the command's buttons in its name)
  usize saves = 0;
  for (const auto& l : all)
    saves += l.find("save position") != std::string::npos ? 1 : 0;
  assert(saves == 1 && find_line(all, "c save position") < find_line(all, "r void out"));
  usize reloads = 0;
  usize cams = 0;
  for (const auto& l : all) {
    reloads += iequals(l.substr(2), "reload map") ? 1 : 0;
    cams += l.find("free camera") != std::string::npos ? 1 : 0;
  }
  assert(reloads == 1 && cams == 1 && find_line(all, "c reload map") < all.size());
  assert(find_line(all, "r position / levitate") < all.size() && find_line(all, "r position / ragdoll") == all.size());
  assert(find_line(all, "r void out") > find_line(all, "# link"));
  // nothing of rebind commands' own
  assert(find_line(all, "r restore defaults") == all.size() && find_line(all, "# rebind commands") == all.size());
  assert(find_line(all, "r save now") < all.size() && find_line(all, "r row 29") < all.size());
}

// In another language: the rows named as commands are still left to them (the names compared in English).
void test_translated() {
  static char json[] = R"({"language": "test", "Reload  Map": "karte neu laden", "reload map": "karte neu laden"})";
  assert(lang_table().load_json(std::span<char>(json, sizeof(json) - 1)));
  build_menu();
  const auto all = lines_of(RebindList::All);
  usize reloads = 0;
  for (const auto& l : all)
    reloads += l.find("karte neu laden") != std::string::npos ? 1 : 0;
  assert(reloads == 1 && find_line(all, "c karte neu laden") < all.size());
  lang_table().clear();
}

// Search: what has the text in its name (any case) or its category; existing binds: what has buttons,
// and row slots whose rows aren't in the menu.
void test_search_and_bound() {
  build_menu();
  clear_rows();
  auto& bm = binds();
  bm.reset_defaults();
  const auto forest = lines_of(RebindList::Search, "FOREST");
  assert(forest.size() == 6 && forest[0] == "# warps" && forest[3] == "# trips");  // a menu's name too
  assert(forest[4] == "r adult / forest / entrance");  // the lines name each row's whole path
  const auto warps = lines_of(RebindList::Search, "warps");  // the category's name
  assert(warps.size() == 4 && warps[3] == "r places / lost woods");
  assert(lines_of(RebindList::Search, "nothing like it").empty());

  auto bound = lines_of(RebindList::Bound);
  assert(find_line(bound, "c show/hide menu") < bound.size() && find_line(bound, "c reload map") == bound.size());
  assert(find_line(bound, "# cheats") == bound.size());
  assert(set_menu_row_bind(key_of("cheats/infinite magic"), "cheats/infinite magic", *parse_bind("R + d-up")));
  bm.set_row(5, *parse_bind("ZL"), "warps/gone");
  bound = lines_of(RebindList::Bound);
  assert(find_line(bound, "# cheats") + 1 == find_line(bound, "r infinite magic"));
  assert(bound[bound.size() - 2] == "# not in the menu now" && bound.back() == "x warps/gone");
  const auto all = lines_of(RebindList::All);  // the whole list has it too, to unbind it
  assert(all.back() == "x warps/gone");

  FixedString<kRowPathMax> path;
  auto ps = path.sink();
  assert(rebind_row_path(key_of("warps/places/lost woods"), ps) && path.view() == "warps/places/lost woods");
  assert(set_menu_row_bind(key_of("cheats/infinite magic"), "cheats/infinite magic", kBindNone));
  assert(bm.row_of_key(key_of("cheats/infinite magic")) == -1);
  clear_rows();
}

MenuPage& rebind_page() { return *menu_system().page(g_rebind); }

std::string row_label(usize i) { return std::string(rebind_page().items[i].label); }

bool row_is_heading(usize i) { return std::holds_alternative<HeadingData>(rebind_page().items[i].data); }

// The page: existing binds, search, a window on the list as tall as fits, return.
// d-up/down past the window's ends scroll it, d-left/right go a category on, into it from above or below
// goes to its start or its end.
void test_window() {
  build_menu();
  clear_rows();
  auto& bm = binds();
  bm.reset_defaults();
  auto& ms = menu_system();
  ms.open_chain(std::array<u16, 2>{ms.root_page(), g_rebind});
  rebind_menu_frame(ms);
  MenuPage& p = rebind_page();
  constexpr usize kFirst = 2;
  const usize kRows = static_cast<usize>(p.inner_rows);
  assert(kRows == ms.rows_shown(p) - 3 && kRows > 10);  // the page fits on screen, built again for it
  assert(p.items.size() == kFirst + kRows + 1 && p.inner_bar_only);
  assert(row_label(0) == "existing binds" && row_label(1) == "search");
  assert(row_label(kFirst + kRows) == "return");
  assert(row_label(kFirst) == "menu" && row_is_heading(kFirst));
  assert(row_label(kFirst + 1) == "back");
  const auto* bd = std::get_if<BindData>(&p.items[kFirst + 1].data);
  assert(bd && bd->cmd == Command::MenuBack);
  assert(p.inner_first == static_cast<i32>(kFirst) && p.inner_rows == static_cast<i32>(kRows));
  const auto all = lines_of(RebindList::All);
  // the lines and the window's sub-group headings (position, places, adult: forest, lake, child: forest)
  assert(p.inner_items == static_cast<i32>(all.size() + 5) && p.inner_top == 0);

  // as tall as fits, frame after frame, with nothing held (the page's height doesn't depend on what it shows)
  static render::TextPanel panel{};
  for (int f = 0; f < 120; ++f) {
    bm.update(0);
    rebind_menu_frame(ms);
    ms.handle_binds(bm, 0, 0);
    ms.render(panel, 2);
    assert(static_cast<usize>(p.inner_rows) == kRows && p.items.size() == kFirst + kRows + 1);
  }

  // down from search: the list's first line
  p.cursor = 1;
  assert(p.items[1].on_move(1) && p.cursor == kFirst + 1);
  // down within the window: the menu moves; past its last row: it scrolls a line
  assert(!p.items[kFirst + 1].on_move(1));
  p.cursor = kFirst + kRows - 1;
  const std::string last = row_label(p.cursor);
  assert(p.items[p.cursor].on_move(1));
  assert(p.inner_top >= 1 && p.cursor == kFirst + kRows - 1 && row_label(p.cursor) != last);
  // up from the first line shown, the list's first: its heading shown first, then off the list
  p.cursor = kFirst;
  while (row_is_heading(p.cursor))
    ++p.cursor;
  const std::string first = row_label(p.cursor);
  assert(p.items[p.cursor].on_move(-1) && p.inner_top == 0 && row_label(kFirst) == "menu");
  assert(row_label(p.cursor) == first && !p.items[p.cursor].on_move(-1));

  // d-right: the next category, at the window's top
  p.cursor = kFirst + 1;
  assert(p.items[p.cursor].on_move(2));
  assert(row_label(kFirst) == "frame advance" && p.cursor == kFirst + 1);
  assert(p.items[p.cursor].on_move(2) && row_label(kFirst) == "scene");
  // d-left: the one before
  assert(p.items[p.cursor].on_move(-2) && row_label(kFirst) == "frame advance");

  // up from return: the list's last line
  p.cursor = kFirst + kRows;
  assert(p.items[p.cursor].on_move(-1));
  assert(all.back() == "r child / forest / entrance" && row_label(p.cursor) == "entrance");

  // the menu's own d-right (bound to the command) reaches the list
  p.cursor = 1;
  assert(p.items[1].on_move(1));  // back to the top
  bm.update(0);
  bm.update(btn::DRight);
  ms.handle_binds(bm, btn::DRight, btn::DRight);
  bm.update(0);
  assert(row_label(kFirst) == "frame advance");

  // a row in a menu below its category's: under that menu's name, by its own name
  while (row_label(kFirst) != "warps")
    assert(p.items[p.cursor].on_move(2));
  assert(row_label(kFirst + 3) == "places" && std::holds_alternative<LabelData>(p.items[kFirst + 3].data));
  assert(row_label(kFirst + 4) == "lost woods" && p.items[kFirst + 4].indent == 2 && p.items[kFirst + 1].indent == 1);
  // a menu two down: named with the one above it, A-Z by those names; up/down pass the sub-groups
  // (the last category: the window ends with it, so it's lower down)
  for (int i = 0; i < 6; ++i)
    assert(p.items[p.cursor].on_move(2));
  const usize at = kFirst + kRows - 7;
  const std::vector<std::string> trips = {"trips",    "adult: forest", "entrance", "adult: lake",
                                          "entrance", "child: forest", "entrance"};
  for (usize i = 0; i < trips.size(); ++i)
    assert(row_label(at + i) == trips[i]);
  assert(p.cursor == at + 2 && !p.items[p.cursor].on_move(1));  // the menu moves, past "adult: lake"
  while (row_label(kFirst) != "cheats")
    assert(p.items[p.cursor].on_move(-2));

  // L on a menu row in the list records its buttons
  p.cursor = kFirst + 1;
  const auto* magic_row = std::get_if<BindData>(&p.items[kFirst + 1].data);
  assert(magic_row && magic_row->key == key_of("cheats/infinite magic"));
  magic_row->record();
  assert(bm.is_recording_row(0) && bm.row_path(0) == "cheats/infinite magic");
  bm.cancel_record();
  assert(bm.row_path(0).empty());
  ms.set_open(false);
}

// Existing binds: as it was when gone into, so a line unbound there stays to be bound again.
void test_existing_binds_page() {
  build_menu();
  clear_rows();
  auto& bm = binds();
  bm.reset_defaults();
  auto& ms = menu_system();
  const u16 bound_page = std::get<SubmenuData>(rebind_page().items[0].data).target_page;
  ms.open_chain(std::array<u16, 3>{ms.root_page(), g_rebind, bound_page});
  ms.page(bound_page)->on_enter();
  rebind_menu_frame(ms);
  const MenuPage& p = *ms.page(bound_page);
  assert(p.items[0].label == "menu" && std::holds_alternative<HeadingData>(p.items[0].data));
  assert(p.items[1].label == "back" && p.cursor == 1);  // gone into: on its first line
  assert(p.items[p.items.size() - 2].label == "restore defaults" && p.items[p.items.size() - 1].label == "return");
  bm.set_bind(Command::MenuBack, kBindNone);
  rebind_menu_frame(ms);
  assert(p.items[1].label == "back");  // unbound, still there
  ms.page(bound_page)->on_enter();
  rebind_menu_frame(ms);
  assert(p.items[1].label != "back");  // gone into again: gone
  // a row slot whose row isn't in the menu, unbound there: its line empty, not a bind of nothing
  bm.set_row(5, *parse_bind("ZL"), "warps/gone");
  ms.page(bound_page)->on_enter();
  rebind_menu_frame(ms);
  assert(ms.page(bound_page)->items[p.items.size() - 2].on_move(-1));  // up from restore defaults: the end
  usize lost_at = 0;
  for (usize i = 0; i < p.items.size(); ++i)
    if (p.items[i].label == "warps/gone")
      lost_at = i;
  assert(lost_at > 0 && std::holds_alternative<BindData>(p.items[lost_at].data));
  bm.set_row(5, kBindNone, {});
  rebind_menu_frame(ms);
  assert(std::holds_alternative<LabelData>(p.items[lost_at].data) && p.items[lost_at].label.empty());
  ms.set_open(false);
  bm.reset_defaults();
}

// With the menu closed, a menu row's buttons choose it, found by its key.
void test_running_rows() {
  build_menu();
  clear_rows();
  auto& bm = binds();
  bm.reset_defaults();
  magic = false;
  lost = 0;
  assert(set_menu_row_bind(key_of("cheats/infinite magic"), "cheats/infinite magic", *parse_bind("ZL")));
  assert(set_menu_row_bind(key_of("warps/places/lost woods"), "warps/places/lost woods", *parse_bind("ZR")));
  bm.set_rows_enabled(true);
  bm.update(0);
  bm.update(btn::ZL);
  run_menu_rows(bm);
  assert(magic && lost == 0);
  bm.update(0);
  bm.update(btn::ZR);
  run_menu_rows(bm);
  assert(lost == 1);
  bm.update(0);
  // a key that names no row now (a label changed): found by its path, and given that row's key
  clear_rows();
  magic = false;
  bm.set_row(0, *parse_bind("ZL"), "cheats/infinite magic", 0xdeadbeefull);
  bm.update(0);
  bm.update(btn::ZL);
  run_menu_rows(bm);
  assert(magic && bm.row_key(0) == key_of("cheats/infinite magic"));
  bm.update(0);
  // a path typed in settings.ini, without a key: found once, then by key
  clear_rows();
  bm.set_row(0, *parse_bind("ZL"), "cheats/infinite magic");
  find_row_keys();
  assert(bm.row_key(0) == key_of("cheats/infinite magic"));
  clear_rows();
}

}  // namespace

int main() {
  test_paths_of_rows();
  test_runnable();
  test_run_path();
  test_names_and_refusals();
  test_chords_fire_rows();
  test_row_keys();
  test_recording_rows();
  test_whole_list();
  test_translated();
  test_search_and_bound();
  test_window();
  test_existing_binds_page();
  test_running_rows();
  std::printf("test_rebind_menu: all checks passed\n");
  return 0;
}
