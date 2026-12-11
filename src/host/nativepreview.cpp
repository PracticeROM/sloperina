// Host PC preview of host/native_ui using a software CpuCanvas implementing IUiCanvas.
// Outputs a 1280x720 PPM image (default: obj/host/nativepreview.ppm).
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <vector>

#include "render/cpu_ui.hpp"
#include "render/font_bitmap.hpp"
#include "host/native_ui.hpp"
#include "platform/log.hpp"

using namespace gz;
using namespace gz::render;

namespace {

class CpuCanvas final : public IUiCanvas {
 public:
  CpuCanvas(i32 w, i32 h) : w_(w), h_(h), pixels_(static_cast<usize>(w * h * 3), 0x18u) {}

  void fill_rect(i32 x, i32 y, i32 w, i32 h, u32 rgba) noexcept override {
    const u8 a = static_cast<u8>((rgba >> 24) & 0xFFu);
    if (a == 0)
      return;
    const u8 r = static_cast<u8>((rgba >> 16) & 0xFFu);
    const u8 g = static_cast<u8>((rgba >> 8) & 0xFFu);
    const u8 b = static_cast<u8>(rgba & 0xFFu);
    const i32 x0 = std::max(0, x);
    const i32 y0 = std::max(0, y);
    const i32 x1 = std::min(w_, x + w);
    const i32 y1 = std::min(h_, y + h);
    for (i32 py = y0; py < y1; ++py) {
      for (i32 px = x0; px < x1; ++px) {
        blend(px, py, r, g, b, a);
      }
    }
  }

  void draw_text(i32 x, i32 y, std::string_view text, u32 rgba, i32 scale) noexcept override {
    const i32 sc = scale > 0 ? scale : 1;
    i32 cx = x;
    for (char ch : text) {
      const u8 c = static_cast<u8>(ch);
      if (c >= kFontFirst && c <= kFontLast) {
        const auto& rows = kFont8x8[static_cast<usize>(c - kFontFirst)];
        for (i32 gy = 0; gy < 8; ++gy) {
          for (i32 gx = 0; gx < 8; ++gx) {
            if (rows[static_cast<usize>(gy)] & (0x80u >> gx))
              fill_rect(cx + gx * sc, y + gy * sc, sc, sc, rgba);
          }
        }
      }
      cx += 8 * sc;
    }
  }

  bool write_ppm(const char* path) const {
    FILE* f = std::fopen(path, "wb");
    if (!f)
      return false;
    std::fprintf(f, "P6\n%d %d\n255\n", w_, h_);
    const usize ok = std::fwrite(pixels_.data(), 1, pixels_.size(), f);
    std::fclose(f);
    return ok == pixels_.size();
  }

 private:
  void blend(i32 x, i32 y, u8 r, u8 g, u8 b, u8 a) noexcept {
    u8* p = &pixels_[static_cast<usize>((y * w_ + x) * 3)];
    const u32 inv = 255u - a;
    p[0] = static_cast<u8>((r * a + p[0] * inv) / 255u);
    p[1] = static_cast<u8>((g * a + p[1] * inv) / 255u);
    p[2] = static_cast<u8>((b * a + p[2] * inv) / 255u);
  }

  i32 w_;
  i32 h_;
  std::vector<u8> pixels_;
};

}  // namespace

// cpu_ui's notices write to the module's log; the preview has none.
void gz::platform::log_printf(const char*, ...) noexcept {}

int main(int argc, char** argv) {
  const char* out_path = (argc > 1) ? argv[1] : "obj/host/nativepreview.ppm";

  CpuUiFrame frame{};
  frame.style = UiStyle::Native;
  frame.opacity = 0.92f;

  frame.menu.clear();
  frame.menu.visible = true;
  frame.menu.is_menu = true;
  frame.menu.x = 40;
  frame.menu.y = 40;
  frame.menu.cols = 34;
  frame.menu.rows = 6;
  frame.menu.set_row_meta(0, RowKind::Title, 0, false, "sloperinaGZ (C++23)", "v0.0.18");
  frame.menu.set_row_meta(1, RowKind::Submenu, 0, true, "link", ">");
  frame.menu.set_row_meta(2, RowKind::ToggleOn, 0, false, "infinite health", "on");
  frame.menu.set_row_meta(3, RowKind::ToggleOff, 0, false, "levitate", "off");
  frame.menu.set_row_meta(4, RowKind::Submenu, 0, false, "warps", ">");
  frame.menu.set_row_meta(5, RowKind::Hint, 0, false, "A: select  B: back");

  frame.watches.visible = true;
  frame.watches.corner = PanelCorner::TopRight;
  frame.watches.count = 2;
  std::strncpy(frame.watches.rows[0].label.data(), "pos", 15);
  std::strncpy(frame.watches.rows[0].value.data(), "12.34, 5.67, -89.01", 39);
  frame.watches.rows[0].rgb = 0xFFFFFFu;
  std::strncpy(frame.watches.rows[1].label.data(), "timer", 15);
  std::strncpy(frame.watches.rows[1].value.data(), "01:23.45", 39);
  frame.watches.rows[1].rgb = 0xFFFFFFu;
  frame.watches.rows[1].locked = true;

  frame.input_display.visible = true;
  frame.input_display.size = InputDisplaySize::Medium;
  frame.input_display.buttons = 0x45u;

  frame.guide.visible = true;
  std::strncpy(frame.guide.text.data(), "L-Stick: move   R-Stick: look   B: exit", 191);

  CpuCanvas canvas(1280, 720);
  render_native_frame(canvas, frame, 1280, 720);
  if (!canvas.write_ppm(out_path)) {
    std::fprintf(stderr, "nativepreview: failed to write %s\n", out_path);
    return 1;
  }
  std::printf("nativepreview: wrote %s (1280x720)\n", out_path);
  return 0;
}
