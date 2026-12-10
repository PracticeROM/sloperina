#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#include "game/astc.hpp"
#include "render/cpu_ui.hpp"
#include "host/native_ui.hpp"
#include "render/nvn_types.hpp"
#include "render/overlay3d.hpp"
#include "render/scene_depth.hpp"

using namespace gz;
using namespace gz::render;

namespace {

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

  std::printf("test_render_format: all checks passed\n");
  return 0;
}
