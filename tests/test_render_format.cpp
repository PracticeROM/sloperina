#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "render/gpu/ui_text.hpp"
#include "game/astc.hpp"
#include "render/cpu_ui.hpp"
#include "host/native_ui.hpp"
#include "render/nvn_types.hpp"
#include "render/overlay3d.hpp"
#include "render/scene_depth.hpp"

using namespace gz;
using namespace gz::render;

namespace {

// A menu command given for one frame, as the menu reads it.
void press(gz::app::Command c) {
  auto& bm = gz::app::binds();
  bm.update(0);
  bm.fire(c);
  gz::app::menu_system().handle_binds(bm, 0, 0);
  bm.cancel(c);
  bm.update(0);
}

class CountingCanvas final : public IUiCanvas {
 public:
  void fill_rect(i32, i32, i32, i32, u32) noexcept override { ++rects; }
  void draw_band(i32, i32, i32, i32, u32, i32) noexcept override { ++bands; }
  void draw_text(i32, i32, std::string_view, u32, i32) noexcept override { ++texts; }

  int rects = 0;
  int bands = 0;
  int texts = 0;
};

}  // namespace

int main() {
  // 1. Supported swapchain formats have a pixel size; unsupported ones don't.
  constexpr std::array<int, 5> kSupported = {
      kNvnFmtRgba8, kNvnFmtRgba8Srgb, kNvnFmtRgbx8Srgb, kNvnFmtRgb10A2, kNvnFmtRgba16F,
  };
  for (int a : kSupported)
    assert(nvn_format_bpp(a) > 0);
  for (int bad = 0; bad < 20; ++bad)
    assert(nvn_format_bpp(200 + bad) == 0);

  // 2. Overlay3D batching (lines, tris, quads, bars, labels) & near-plane clipping.
  Overlay3DList list{};
  Overlay3D ov(list);
  Mat44 cam{};  // everything drawn here is on its picture
  cam.m[0][0] = 0.01f;
  cam.m[1][1] = 0.01f;
  cam.m[2][3] = 10.0f;
  ov.set_camera(cam);
  ov.box({-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}, 0xFF00FF00u);
  assert(ov.line_count() == 12);
  ov.ring({0.0f, 0.0f, 0.0f}, 5.0f, 16, 0xFFFF00FFu);
  assert(ov.line_count() == 28);
  ov.beam({1.0f, 2.0f, 3.0f}, 2.0f, 10.0f, 0xFFFF00FFu);
  assert(ov.line_count() == 45);
  ov.quad({0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0}, 0x8000FFFFu);
  assert(ov.tri_count() == 1);
  OverlayBar bar{};
  bar.world_pos = {1.0f, 2.0f, 3.0f};
  bar.hp_frac = 0.5f;
  bar.label.assign("Stalfos");
  ov.bar(bar);
  assert(ov.bar_count() == 1);
  ov.label({0.0f, 0.0f, 0.0f}, "marker", 0xFFFFFFFFu);
  assert(ov.label_count() == 1);

  Mat44 identity{};
  auto p = project_world_point(identity, {0.0f, 0.0f, 0.0f}, 1280, 720);
  assert(p.has_value() && p->x == 640.0f && p->y == 360.0f);
  Mat44 neg_w{};
  neg_w.m[3][3] = -1.0f;
  assert(!project_world_point(neg_w, {0.0f, 0.0f, 0.0f}, 1280, 720).has_value());

  // Near-plane clipping: line crossing w=0 plane clips cleanly.
  Mat44 persp{};
  persp.m[0][0] = 1.0f;
  persp.m[1][1] = 1.0f;
  persp.m[2][2] = 1.0f;
  persp.m[3][2] = 1.0f;  // clip.w = z
  persp.m[3][3] = 0.0f;
  auto clipped = clip_and_project_line(persp, {0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, 2.0f}, 1280, 720);
  assert(clipped.has_value());
  assert(!clip_and_project_line(persp, {0.0f, 0.0f, -2.0f}, {0.0f, 0.0f, -1.0f}, 1280, 720).has_value());

  // 3. Shared native_ui rendering across all 4 panel types.
  CpuUiFrame frame{};
  frame.menu.visible = true;
  frame.menu.cols = 24;
  frame.menu.rows = 2;
  frame.menu.set_row_meta(0, RowKind::Title, 0, false, "menu");
  frame.menu.set_row_meta(1, RowKind::ToggleOn, 0, true, "cheats", "on");
  frame.watches.visible = true;
  frame.watches.count = 1;
  std::strncpy(frame.watches.rows[0].label.data(), "x", 15);
  std::strncpy(frame.watches.rows[0].value.data(), "1.0", 39);
  frame.input_display.visible = true;
  frame.input_display.buttons = 1u;
  frame.guide.visible = true;
  std::strncpy(frame.guide.text.data(), "A: ok", 191);
  frame.log_notices.count = 1;
  std::strncpy(frame.log_notices.entries[0].text.data(), "saved", 95);

  CountingCanvas cc;
  render_native_frame(cc, frame, 1280, 720);
  assert(cc.bands >= 5 && cc.texts >= 6 && cc.rects >= 4);

  // 4. SceneDepth bar alpha defaults to 1.0 when depth unavailable.
  scene_depth_reset();
  assert(scene_depth_bar_alpha(0x1000u, 12345ull) == 1.0f);

  // 5. ASTC void-extent block decode.
  std::array<u8, 16> blk{};
  blk[0] = 0xFC;
  blk[1] = 0x01;
  blk[9] = 0xAA;
  blk[11] = 0xBB;
  blk[13] = 0xCC;
  blk[15] = 0xFF;
  std::array<u8, 64> rgba{};
  assert(game::astc_decode_block_4x4(blk, rgba));
  assert(rgba[0] == 0xAA && rgba[1] == 0xBB && rgba[2] == 0xCC && rgba[3] == 0xFF);

  // 6. Swapchain format changes: drawing goes on through one of the same pixel size; frame
  // advance's kept picture is copied only into a texture of its own size and format.
  constexpr std::array<usize, 5> kBpp = {4, 4, 4, 4, 8};
  constexpr std::array<int, 5> kFormats = {kNvnFmtRgba8, kNvnFmtRgbx8Srgb, kNvnFmtRgba8Srgb,
                                           kNvnFmtRgb10A2, kNvnFmtRgba16F};
  for (usize a = 0; a < kFormats.size(); ++a)
    for (usize b = 0; b < kFormats.size(); ++b)
      assert(nvn_format_change_ok(kFormats[a], kFormats[b]) == (kBpp[a] == kBpp[b]));
  for (int a : kFormats)
    for (int bad : {0, -1, 38, 999})
      assert(!nvn_format_change_ok(a, bad));
  assert(nvn_same_target(2560, 1440, kNvnFmtRgba8, 2560, 1440, kNvnFmtRgba8));
  assert(!nvn_same_target(2560, 1440, kNvnFmtRgb10A2, 2560, 1440, kNvnFmtRgba8));
  assert(!nvn_same_target(1920, 1440, kNvnFmtRgba8, 2560, 1440, kNvnFmtRgba8));
  assert(!nvn_same_target(2560, 1080, kNvnFmtRgba8, 2560, 1440, kNvnFmtRgba8));

  // 7. The CPU panel at the largest menu size still fits its buffer (at a smaller scale).
  {
    TextPanel big{};
    big.clear();
    big.visible = true;
    big.cols = 40;
    big.rows = 20;
    big.scale = 48;
    std::vector<u8> buf(0x180000);
    const RasterSize sz = rasterize_panel(big, kNvnFmtRgba8, buf.data(), buf.size());
    assert(sz.w > 0 && sz.h > 0 && static_cast<usize>(sz.w) * static_cast<usize>(sz.h) * 4 <= buf.size());
    // gz's panel: a cell of margin each side, rows 10 font pixels apart with half a cell above and below,
    // at least 16 cells wide (nvn.c's PANEL_W / PANEL_H); the HUD's text a font pixel lower
    TextPanel small{};
    small.clear();
    small.visible = true;
    small.cols = 5;
    small.rows = 2;
    small.scale = 2;
    small.yoff = 1;
    small.put_text(0, 1, "x", 0xFFFFFFu);
    const RasterSize ss = rasterize_panel(small, kNvnFmtRgba8, buf.data(), buf.size());
    assert(ss.w == (16 + 2) * 8 * 2 && ss.h == (2 * 10 + 8) * 2);
    // 'x' (8x8 font) in row 1 starts at font pixel (8, 4 + 1 + 10): nothing of it above that row
    bool lit_above = false, lit_in = false;
    for (i32 y = 0; y < ss.h; ++y)
      for (i32 x = 0; x < ss.w; ++x) {
        const u8* p = buf.data() + (static_cast<usize>(y) * static_cast<usize>(ss.w) + static_cast<usize>(x)) * 4;
        if (p[0] == 0xFF && p[1] == 0xFF) {
          lit_above |= y < (4 + 1 + 10) * 2 || x < 8 * 2;
          lit_in = true;
        }
      }
    assert(lit_in && !lit_above);
  }

  // 8. The menu: default hints, notices for changes, numbers, the rows that fit on screen.
  {
    using namespace gz::app;
    auto& ms = menu_system();
    ms.reset();
    static bool check = false;
    static i32 choice = 0;
    static i32 number = 5;
    static constexpr std::array<std::string_view, 3> kChoices = {"one", "two", "three"};
    MenuBuilder root(ms, ms.root_page());
    root.submenu("test", [](MenuBuilder& m) {
      m.toggle("air walls", check)
          .choice("position", choice, kChoices)
          .number("count", []() noexcept { return number; }, [](i32 v) noexcept { number = v; },
                  1, []() noexcept { return 20; });
      for (int i = 0; i < 40; ++i)
        m.label("line");
    });
    ms.finalize_pages();
    ms.set_open(true);
    const u16 page = ms.page(ms.root_page())->items[0].data.index() == 2
                         ? std::get<SubmenuData>(ms.page(ms.root_page())->items[0].data).target_page
                         : u16{1};
    ms.goto_page(page);
    TextPanel out{};
    set_menu_rows_fit(16);
    ms.render(out, 0);
    assert(out.visible && out.hint[0] == '\0');  // a checkbox has no default hint
    const u32 before = notice_count();
    press(Command::MenuRight);  // air walls on
    assert(check && notice_count() == before + 1);
    press(Command::MenuDown);
    ms.render(out, 0);
    assert(std::string_view(out.hint.data()) == "d-left/right or L: change");
    press(Command::MenuRight);  // position: two
    assert(choice == 1 && notice_count() == before + 2);
    press(Command::MenuDown);
    ms.render(out, 0);
    assert(std::string_view(out.hint.data()) == "d-left/right: change (L held: by 10)");
    press(Command::MenuLeft);  // numbers aren't in the notices
    assert(number == 4 && notice_count() == before + 2);
    number = 1;
    press(Command::MenuLeft);  // a single step wraps round with a maximum
    assert(number == 20);
    // 16 rows less the title and a gap, a gap and the hint: 12 rows of the list on screen.
    assert(out.scroll_visible == 12 && out.title_rows == 1);
    // "< 20 > / 20": the maximum after the value's chevrons
    ms.render(out, 0);
    usize count_row = 0;
    while (count_row < kPanelRows && std::string_view(out.row_meta[count_row].label.data()) != "count")
      ++count_row;
    assert(count_row < kPanelRows);
    const std::string_view value(out.row_meta[count_row].value.data());
    assert(value == std::string_view("20\x1F/ 20") && value[2] == render::gpu::kValueAfter);
    set_menu_rows_fit(0);
  }

  // 9. An option whose value isn't one of its choices shows "-"; either direction goes to the first.
  {
    using namespace gz::app;
    auto& ms = menu_system();
    ms.reset();
    static i32 unknown = -1;
    static constexpr std::array<std::string_view, 3> kChoices = {"a", "b", "c"};
    MenuBuilder root(ms, ms.root_page());
    root.choice("pick", unknown, kChoices);
    ms.finalize_pages();
    ms.set_open(true);
    TextPanel out{};
    ms.render(out, 0);
    assert(std::string_view(out.row_meta[2].value.data()) == "-");
    press(Command::MenuLeft);
    assert(unknown == 0);
    ms.set_open(false);
  }

  // 9b. gz's menu model: a page goes back to its parent however it was reached; an edit ends when
  // the page or the row changes; d-left/right always run a checkbox's setter; return keeps the group.
  {
    using namespace gz::app;
    auto& ms = menu_system();
    ms.reset();
    static int sets = 0;
    static bool box = false;
    MenuBuilder root(ms, ms.root_page());
    MenuBuilder debug = root.submenu("debug");
    MenuBuilder memory = debug.submenu("memory");
    memory.action("x", [] {});
    MenuBuilder watches = root.submenu("watches");
    watches.check("box", []() noexcept { return box; }, [](bool on) noexcept { box = on; ++sets; })
        .heading("group")
        .label("a")
        .back("return")
        .label("b");
    ms.finalize_pages();
    const MenuPage* wp = ms.page(watches.page_id());
    assert(wp->items[2].indent == 1 && wp->items[3].indent == 0 && wp->items[4].indent == 1);
    ms.set_open(true);
    ms.goto_page(watches.page_id());
    ms.goto_page(memory.page_id());  // a watch's wrench to debug > memory
    ms.goto_page(watches.page_id());  // memory's "watch it" back to the watches
    ms.goto_page(memory.page_id());
    assert(ms.page_stack().size() == 3);  // sloperinaGZ > debug > memory, not deeper
    ms.go_back();
    assert(ms.current_page() == debug.page_id());
    ms.goto_page(watches.page_id());
    // an edit started on the box's row ends when a remote "open" goes elsewhere
    ms.start_edit([](u32, u32, u32) noexcept { return true; }, "editing");
    assert(ms.editing());
    const u16 chain[2] = {ms.root_page(), debug.page_id()};
    ms.open_chain(chain);
    assert(!ms.editing() && ms.current_page() == debug.page_id());
    // ... and when the cursor leaves its row
    ms.goto_page(watches.page_id());
    ms.start_edit([](u32, u32, u32) noexcept { return true; }, "editing");
    ms.page(watches.page_id())->cursor = 4;
    press(Command::MenuDown);
    assert(!ms.editing());
    // d-left on an unticked box still runs its setter (bomb t-pose: unticking clears a real one)
    ms.show_item(0);
    box = false;
    sets = 0;
    press(Command::MenuLeft);
    assert(sets == 1 && !box);
    // a footer as long as the page is none: its rows can still be chosen
    MenuPage* p = ms.page(watches.page_id());
    p->footer = p->items.size();
    ms.refresh_page(watches.page_id());
    press(Command::MenuDown);
    assert(p->cursor != 0);
    p->footer = 0;
    // the render thread's words come from the frame, translated on the game thread
    TextPanel words{};
    ms.render(words, 0);
    render::gpu::use_ui_words(&words);
    assert(render::gpu::ui_tr("watches") == "watches" && render::gpu::ui_tr("other") == "other");
    render::gpu::use_ui_words(nullptr);
    ms.set_open(false);
  }

  // 10. The keyboard opens on its text line ("name_"), where L is done; over the menu, laid out as gz's.
  {
    using namespace gz::app;
    auto& k = ui::osk();
    k.open("name", "ab", 12, {});
    TextPanel out{};
    k.render(out);
    assert(std::string_view(out.row_meta[2].label.data()) == "ab_" && out.row_meta[2].selected);
    {
      auto& ms = menu_system();
      ms.reset();
      MenuBuilder root(ms, ms.root_page());
      MenuBuilder a = root.submenu("save / memfile management");
      MenuBuilder b = a.submenu("memfiles");
      MenuBuilder c = b.submenu("import/export");
      c.action("x", [] {});
      ms.finalize_pages();
      const u16 chain[4] = {ms.root_page(), a.page_id(), b.page_id(), c.page_id()};
      ms.open_chain(chain);
      k.open("name", "ab", 12, {});  // (going to a page closes the keyboard: opened from it again)
      TextPanel o2{};
      k.render(o2);
      // as gz's menu lays out its page: the crumb wrapped at 38 cells ("..." for the start), the widest of
      // its lines, its hints wrapped at 36 and its crumb's (here the crumb's: 33)
      assert(o2.title_rows == 2 && o2.cols == 33);
      assert(std::string_view(o2.crumb.data()) == "... > save / memfile management >\n  memfiles > import/export > name");
      ms.set_open(false);
    }
    assert(std::string_view(out.row_meta[3].label.data()) == "1 2 3 4 5 6 7 8 9 0");
    assert(std::string_view(out.row_meta[7].label.data()) == "shift space back del ok");
    assert(std::string_view(out.hint.data()).find("done") != std::string_view::npos);
    k.close();
  }

  // 11. The overlay's depth: no notice left for the game's thread unless its memory ran out.
  assert(scene_depth_take_notice() == nullptr);

  // gz's style (no GPU UI): the watches as "label (12 cells) value", the padlock after a locked
  // label; the log right-aligned, newest at the bottom; corners and custom places kept on screen.
  {
    WatchFrame w{};
    w.visible = true;
    w.show_header = true;
    w.count = 2;
    std::strcpy(w.rows[0].label.data(), "speed");
    std::strcpy(w.rows[0].value.data(), "12.5");
    std::strcpy(w.rows[1].label.data(), "jump height");
    std::strcpy(w.rows[1].value.data(), "3");
    w.rows[1].locked = true;
    TextPanel p{};
    gz_watches_panel(w, 3, p);
    assert(p.visible && p.scale == 3 && p.rows == 3);
    assert(p.cells[0].ch == 'w' && p.cells[0].rgb == kGzTitleRgb);
    assert(p.cells[kPanelCols + 0].ch == 's' && p.cells[kPanelCols + 13].ch == '1');
    assert(p.cells[2 * kPanelCols + 10].ch == 't' && p.cells[2 * kPanelCols + 11].ch == 128);
    LogFrame log{};
    log.count = 2;
    std::strcpy(log.entries[0].text.data(), "new");
    std::strcpy(log.entries[1].text.data(), "older one");
    gz_log_panel(log, 2, p);
    assert(p.visible && p.rows == 2 && p.cols == 9);
    assert(p.cells[kPanelCols + 6].ch == 'n' && p.cells[0].ch == 'o');
    InputDisplayFrame in{};
    in.visible = true;
    in.show_lstick = true;
    in.lx = 32767;
    gz_input_panel(in, 2, p);
    assert(p.visible && p.cells[1].ch == '1' && p.cells[2].ch == '0' && p.cells[3].ch == '0');
    assert(gz_auto_scale(1080) == 3 && gz_auto_scale(720) == 2 && gz_auto_scale(200) == 1);
    const PanelPos br = gz_place(PanelCorner::BottomRight, 0, 0, 100, 50, 1920, 1080, 24);
    assert(br.x == 1920 - 124 && br.y == 1080 - 74);
    const PanelPos c = gz_place(PanelCorner::Custom, 990, 10, 100, 50, 1920, 1080, 24);
    assert(c.x == 1920 - 124 && c.y == 24);
  }

  std::printf("test_render_format: all checks passed\n");
  return 0;
}
