#include "render/gpu/gpu_context.hpp"

#include <algorithm>
#include <array>
#include <string_view>

#include "platform/buttons.hpp"
#include "core/string.hpp"
#include "render/gpu/ui_text.hpp"

namespace gz::render::gpu {

using namespace gz::render::theme;  // the UI palette (this file only)

// Signed distance to a rounded box of half-extent `box` and corner radius `rad` (centred coords).
f32 rounded_box_sd(f32 px, f32 py, f32 box, f32 rad) noexcept {
  const f32 qx = (px < 0 ? -px : px) - (box - rad);
  const f32 qy = (py < 0 ? -py : py) - (box - rad);
  const f32 ox = qx > 0 ? qx : 0.0f;
  const f32 oy = qy > 0 ? qy : 0.0f;
  return fast_sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0 ? qx : 0.0f) : (qy < 0 ? qy : 0.0f)) -
         rad;
}

void paint_check_off(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 s = static_cast<f32>(w);
  const f32 half = s * 0.5f;
  const f32 rad = s * 0.24f;
  const f32 stroke = s * 0.11f;
  paint_rg8(base, ax, ay, w, h, [&](f32 fx, f32 fy) {
    const f32 sd = rounded_box_sd(fx - half, fy - half, half - 1.5f, rad);
    const f32 ring = (sd < 0 ? -sd : sd) - stroke * 0.5f;
    return Rg8{255u, cov8(std::clamp(0.5f - ring, 0.0f, 1.0f))};
  });
}

void paint_check_on(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 s = static_cast<f32>(w);
  const f32 half = s * 0.5f;
  const f32 rad = s * 0.24f;
  const f32 tick_r = s * 0.095f;
  paint_rg8(base, ax, ay, w, h, [&](f32 fx, f32 fy) {
    const f32 sd = rounded_box_sd(fx - half, fy - half, half - 1.5f, rad);
    // Dark checkmark tick carved inside the gold box (luminance 0 where tick sits).
    const f32 d1 = dist_seg(fx, fy, s * 0.24f, s * 0.52f, s * 0.43f, s * 0.72f);
    const f32 d2 = dist_seg(fx, fy, s * 0.43f, s * 0.72f, s * 0.76f, s * 0.30f);
    const f32 dt = d1 < d2 ? d1 : d2;
    const f32 tick = std::clamp(0.5f - (dt - tick_r), 0.0f, 1.0f);
    return Rg8{static_cast<u8>((1.0f - tick * 0.92f) * 255.0f + 0.5f),
               cov8(std::clamp(0.5f - sd, 0.0f, 1.0f))};
  });
}

// Chevron pointing right (or left when `mirror`), drawn as two thick anti-aliased segments.
void paint_chevron(u8* base, i32 ax, i32 ay, i32 w, i32 h, bool mirror) noexcept {
  const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
  const f32 thick = fh * 0.09f;
  const f32 xa = fw * (mirror ? 0.72f : 0.28f), xb = fw * (mirror ? 0.28f : 0.72f);
  paint_rg8(base, ax, ay, w, h, [&](f32 fx, f32 fy) {
    const f32 d1 = dist_seg(fx, fy, xa, fh * 0.20f, xb, fh * 0.50f);
    const f32 d2 = dist_seg(fx, fy, xb, fh * 0.50f, xa, fh * 0.80f);
    return Rg8{255u, cov8(std::clamp(0.5f - ((d1 < d2 ? d1 : d2) - thick), 0.0f, 1.0f))};
  });
}
void paint_chevron_r(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  paint_chevron(base, ax, ay, w, h, false);
}
void paint_chevron_l(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  paint_chevron(base, ax, ay, w, h, true);
}

void paint_disc(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 r = static_cast<f32>(w) * 0.5f;
  paint_rg8(base, ax, ay, w, h, [&](f32 fx, f32 fy) {
    const f32 dx = fx - r;
    const f32 dy = fy - r;
    return Rg8{255u, cov8(std::clamp(0.5f - (fast_sqrtf(dx * dx + dy * dy) - (r - 1.0f)), 0.0f, 1.0f))};
  });
}

void draw_checkbox(f32 x, f32 y, f32 sz, bool on, u32 rgb, f32 alpha) noexcept {
  const i32 s = static_cast<i32>(sz + 0.5f);
  if (s < 6)
    return;
  const u32 key = (on ? 0xF1010000u : 0xF1020000u) | static_cast<u32>(s);
  const auto* ae = get_or_paint_shape(key, s, s, on ? paint_check_on : paint_check_off);
  const GpuColor col = on ? rgb_to_gpu(kCheckOnRgb, 0.96f * alpha) : rgb_to_gpu(rgb, 0.72f * alpha);
  push_atlas_entry(ae, x, y, sz, sz, col);
}

void draw_chevron(f32 x, f32 y, f32 h, bool right, GpuColor col) noexcept {
  const i32 ih = static_cast<i32>(h + 0.5f);
  const i32 iw = static_cast<i32>(h * 0.65f + 0.5f);
  if (ih < 6 || iw < 4)
    return;
  const u32 key = (right ? 0xF1030000u : 0xF1040000u) | static_cast<u32>(ih);
  const auto* ae = get_or_paint_shape(key, iw, ih, right ? paint_chevron_r : paint_chevron_l);
  push_atlas_entry(ae, x, y, static_cast<f32>(iw), h, col);
}

void draw_disc(f32 cx, f32 cy, f32 radius, GpuColor col) noexcept {
  const i32 d = static_cast<i32>(radius * 2.0f + 2.0f);
  if (d < 4)
    return;
  const u32 key = 0xF1050000u | static_cast<u32>(d);
  const auto* ae = get_or_paint_shape(key, d, d, paint_disc);
  push_atlas_entry(ae, cx - static_cast<f32>(d) * 0.5f, cy - static_cast<f32>(d) * 0.5f,
                   static_cast<f32>(d), static_cast<f32>(d), col);
}


f32 draw_or_measure_glyph(u32 cp, f32 x, f32 y, i32 px_h, GpuColor c, bool draw) noexcept {
  const i32 gem = static_cast<i32>(static_cast<f32>(px_h) * 1.75f);  // gz's GLYPH_EM: drawn small in their em
  const auto* rg = game_font_glyph(FontFace::Glyphs, cp, gem);
  if (!rg || rg->w <= 0)
    return 0.0f;
  if (draw) {
    if (const auto* ae = get_atlas_glyph(*rg)) {
      push_atlas_entry(ae, x, y + (static_cast<f32>(px_h) - static_cast<f32>(ae->h)) * 0.5f,
                       static_cast<f32>(ae->w), static_cast<f32>(ae->h), c);
    }
  }
  return static_cast<f32>(rg->w) + 2.0f;
}

struct ButtonWord {
  std::string_view word;
  u32 glyph1;
  u32 glyph2;
};

constexpr std::array<ButtonWord, 31> kButtonWords = {{
    {"L/R", glyph::kBtnL, glyph::kBtnR},
    {"ZL/ZR", glyph::kBtnZL, glyph::kBtnZR},
    {"d-left/right", glyph::kDpadLeftRight, 0},
    {"d-l/r", glyph::kDpadLeftRight, 0},
    {"d-up/down", glyph::kDpadUpDown, 0},
    {"d-u/d", glyph::kDpadUpDown, 0},
    {"d-left", glyph::kDpadLeft, 0},
    {"d-right", glyph::kDpadRight, 0},
    {"d-up", glyph::kDpadUp, 0},
    {"d-down", glyph::kDpadDown, 0},
    {"d-pad", glyph::kDpad, 0},
    {"LS", glyph::kLStick, 0},
    {"RS", glyph::kRStick, 0},
    {"L3", glyph::kLStickPress, 0},
    {"R3", glyph::kRStickPress, 0},
    {"ZL", glyph::kBtnZL, 0},
    {"ZR", glyph::kBtnZR, 0},
    {"L", glyph::kBtnL, 0},
    {"R", glyph::kBtnR, 0},
    {"A", glyph::kBtnA, 0},
    {"B", glyph::kBtnB, 0},
    {"X", glyph::kBtnX, 0},
    {"Y", glyph::kBtnY, 0},
    {"plus", glyph::kPlus, 0},
    {"minus", glyph::kMinus, 0},
    {"rs-down", glyph::kRStickDown, 0},
    {"ls-down", glyph::kLStickDown, 0},
    {"rs-up", glyph::kRStick, 0},
    {"rs-left", glyph::kRStick, 0},
    {"rs-right", glyph::kRStick, 0},
    {"ls-up", glyph::kLStick, 0},
}};

// Draws or measures text where Switch button tokens (e.g. "L:", "R + rs-down", "d-left/right")
// are rendered as External font button glyphs (a ':' after one is the glyph's to say, so it's left
// out); two spaces or more between words are a wider gap, as gz's hints part their instructions.
f32 draw_or_measure_rich_text(f32 x, f32 y, std::string_view text, FontFace face, i32 px_h,
                              GpuColor text_col, GpuColor btn_col, bool draw) noexcept {
  f32 cx = x;
  usize pos = 0;
  const f32 sp_w = measure_text(" ", face, px_h);
  bool first = true;
  while (pos < text.size()) {
    usize spaces = 0;
    while (pos < text.size() && text[pos] == ' ') {
      ++spaces;
      ++pos;
    }
    if (pos >= text.size())
      break;
    if (!first)
      cx += spaces >= 2 ? static_cast<f32>(px_h) * 0.9f : sp_w * static_cast<f32>(spaces);
    else
      cx += sp_w * static_cast<f32>(spaces);
    first = false;
    const usize start = pos;
    while (pos < text.size() && text[pos] != ' ')
      ++pos;
    std::string_view tok = sv_slice(text, start, pos - start);

    // Strip leading '(' and trailing punctuation (':', ',', ')', '.').
    std::string_view pre{};
    std::string_view post{};
    if (!tok.empty() && tok.front() == '(') {
      pre = sv_slice(tok, 0, 1);
      tok.remove_prefix(1);
    }
    while (!tok.empty() &&
           (tok.back() == ':' || tok.back() == ',' || tok.back() == ')' || tok.back() == '.')) {
      post = sv_slice(text, start + pre.size() + tok.size() - 1,
                      pos - (start + pre.size() + tok.size() - 1));
      tok.remove_suffix(1);
    }

    u32 g1 = 0, g2 = 0;
    for (const auto& bw : kButtonWords) {
      if (tok == bw.word) {
        g1 = bw.glyph1;
        g2 = bw.glyph2;
        break;
      }
    }

    if (g1 != 0) {
      const f32 w1 = draw_or_measure_glyph(g1, cx, y, px_h, btn_col, false);
      if (w1 > 0.0f) {
        if (!pre.empty()) {
          if (draw) push_text(cx, y, pre, face, px_h, text_col);
          cx += measure_text(pre, face, px_h) + static_cast<f32>(px_h) * 0.08f;
        }
        cx += draw_or_measure_glyph(g1, cx, y, px_h, btn_col, draw);
        if (g2 != 0) {
          if (draw) push_text(cx, y, "/", face, px_h, text_col);
          cx += measure_text("/", face, px_h);
          cx += draw_or_measure_glyph(g2, cx, y, px_h, btn_col, draw);
        }
        if (!post.empty() && post.front() == ':')
          post.remove_prefix(1);
        if (!post.empty()) {
          if (draw) push_text(cx, y, post, face, px_h, text_col);
          cx += measure_text(post, face, px_h);
        }
        continue;
      }
    }

    const std::string_view full = sv_slice(text, start, pos - start);
    if (draw)
      push_text(cx, y, full, face, px_h, text_col);
    cx += measure_text(full, face, px_h);
  }
  return cx - x;
}

f32 draw_or_measure_bind_glyphs(f32 x, f32 y, u32 bind, i32 px_h, GpuColor dim_col,
                                GpuColor bright_col, bool draw) noexcept {
  const int n = platform::bind_length(bind);
  if (n == 0) {
    if (draw)
      push_text(x, y, ui_tr("unbound"), FontFace::Regular, px_h, dim_col);
    return measure_text(ui_tr("unbound"), FontFace::Regular, px_h);
  }
  f32 cx = x;
  const f32 gap = static_cast<f32>(px_h) * 0.25f;
  for (int b = 0; b < n; ++b) {
    if (b > 0) {
      cx += gap;
      if (draw)
        push_text(cx, y, "+", FontFace::Regular, px_h, dim_col);
      cx += measure_text("+", FontFace::Regular, px_h) + gap;
    }
    const int bi = platform::bind_button(bind, b);
    const u32 cp = button_index_to_glyph(bi);
    const f32 gw = cp != 0 ? draw_or_measure_glyph(cp, cx, y, px_h, bright_col, false) : 0.0f;
    if (gw > 0.0f) {
      cx += draw_or_measure_glyph(cp, cx, y, px_h, bright_col, draw);
    } else {
      const std::string_view bname = platform::button_name(bi);
      if (draw)
        push_text(cx, y, bname, FontFace::Regular, px_h, bright_col);
      cx += measure_text(bname, FontFace::Regular, px_h);
    }
  }
  return cx - x;
}

f32 draw_or_measure_controls(f32 x, f32 y, i32 px_h, const TextPanel& panel, bool draw) noexcept {
  struct Ctrl {
    std::string_view what;
    u32 bind;
  };
  const Ctrl ctrls[3] = {
      {"select", panel.bind_select},
      {"return", panel.bind_return},
      {"close", panel.bind_menu},
  };
  const GpuColor dim_col = rgb_to_gpu(kDimRgb, 1.0f);
  const GpuColor bright_col = rgb_to_gpu(kNormalRgb, 1.0f);
  const f32 gap = static_cast<f32>(px_h) * 0.30f;
  f32 cx = x;
  for (int i = 0; i < 3; ++i) {
    if (i > 0)
      cx += static_cast<f32>(px_h) * 1.25f;
    if (draw)
      push_text(cx, y, ctrls[i].what, FontFace::Regular, px_h, dim_col);
    cx += measure_text(ctrls[i].what, FontFace::Regular, px_h) + gap;
    cx += draw_or_measure_bind_glyphs(cx, y, ctrls[i].bind, px_h, dim_col, bright_col, draw);
  }
  return cx - x;
}

// --- gz's icons as characters in a line of text --------------------------------------------------

namespace {

constexpr u8 kCheckOff = 0x01;
constexpr u8 kCheckOn = 0x02;
constexpr u8 kWideRest = 0x03;
constexpr u8 kPicture = 0x0E;  // the game's picture of an item, its number in the next character

enum Dir : int { kDirRight, kDirLeft, kDirUp, kDirDown };
constexpr int kDirs[4] = {kDirRight, kDirLeft, kDirUp, kDirDown};

// Coverage of a shape by 4 x 4 samples a pixel; `inside(x, y, w, h, arg)` at a sample.
template <typename Inside>
void paint_sampled(u8* base, i32 ax, i32 ay, i32 w, i32 h, Inside&& inside) noexcept {
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) noexcept {
    int n = 0;
    for (int sy = 0; sy < 4; ++sy)
      for (int sx = 0; sx < 4; ++sx)
        n += inside(px - 0.5f + (static_cast<f32>(sx) + 0.5f) / 4.0f,
                    py - 0.5f + (static_cast<f32>(sy) + 0.5f) / 4.0f)
                 ? 1
                 : 0;
    return Rg8{255u, static_cast<u8>(n * 255 / 16)};
  });
}

bool in_rounded(f32 x, f32 y, f32 x0, f32 y0, f32 x1, f32 y1, f32 r) noexcept {
  if (x < x0 || x > x1 || y < y0 || y > y1)
    return false;
  const f32 cx = x < x0 + r ? x0 + r : x > x1 - r ? x1 - r : x;
  const f32 cy = y < y0 + r ? y0 + r : y > y1 - r ? y1 - r : y;
  return (x - cx) * (x - cx) + (y - cy) * (y - cy) <= r * r;
}

// A chevron's two strokes, pointing its way (*arg: a Dir), filling its w x h.
void paint_chevron_dir(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  const int dir = *static_cast<const int*>(arg);
  const bool across = dir == kDirRight || dir == kDirLeft;
  const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
  f32 t = (across ? fw : fh) * 0.34f;
  t = t < 1.2f ? 1.2f : t;
  const f32 pad = t / 2.0f + 0.5f;
  f32 pax = pad, pay = pad, pbx = fw - pad, pby = fh / 2.0f, pcx = pad, pcy = fh - pad;  // right
  if (!across) {  // down: the tip at the bottom
    pbx = fw / 2.0f;
    pby = fh - pad;
    pcx = fw - pad;
    pcy = pad;
  }
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) noexcept {
    if (dir == kDirLeft)
      px = fw - px;
    if (dir == kDirUp)
      py = fh - py;
    const f32 d1 = dist_seg(px, py, pax, pay, pbx, pby);
    const f32 d2 = dist_seg(px, py, pbx, pby, pcx, pcy);
    return Rg8{255u, cov8(std::clamp(t / 2.0f + 0.5f - (d1 < d2 ? d1 : d2), 0.0f, 1.0f))};
  });
}

// A thin cross (arg null) or plus (arg set) filling its square.
void paint_cross(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  const f32 s = static_cast<f32>(w);
  const f32 t = s * 0.16f > 1.2f ? s * 0.16f : 1.2f;
  const f32 p = t / 2.0f + 0.5f;
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) noexcept {
    f32 d1, d2;
    if (arg) {
      d1 = dist_seg(px, py, s / 2.0f, p, s / 2.0f, s - p);
      d2 = dist_seg(px, py, p, s / 2.0f, s - p, s / 2.0f);
    } else {
      d1 = dist_seg(px, py, p, p, s - p, s - p);
      d2 = dist_seg(px, py, s - p, p, p, s - p);
    }
    return Rg8{255u, cov8(std::clamp(t / 2.0f + 0.5f - (d1 < d2 ? d1 : d2), 0.0f, 1.0f))};
  });
}

// The tick of a checked box (a badge's here).
void paint_tick(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 s = static_cast<f32>(w);
  const f32 t = s * 0.15f > 1.3f ? s * 0.15f : 1.3f;
  paint_rg8(base, ax, ay, w, h, [&](f32 ux, f32 uy) noexcept {
    const f32 d1 = dist_seg(ux, uy, s * 0.26f, s * 0.52f, s * 0.43f, s * 0.69f);
    const f32 d2 = dist_seg(ux, uy, s * 0.43f, s * 0.69f, s * 0.75f, s * 0.32f);
    return Rg8{255u, cov8(std::clamp(t / 2.0f + 0.5f - (d1 < d2 ? d1 : d2), 0.0f, 1.0f))};
  });
}

// gz's folder as an outline: a body with a tab on its top left.
void paint_folder(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
  const f32 t = fh * 0.12f > 1.2f ? fh * 0.12f : 1.2f;
  const f32 r = fh * 0.14f;
  paint_sampled(base, ax, ay, w, h, [&](f32 x, f32 y) noexcept {
    const bool outer = in_rounded(x, y, 0, fh * 0.22f, fw, fh, r) || in_rounded(x, y, 0, 0, fw * 0.45f, fh * 0.4f, r);
    const bool inner = in_rounded(x, y, t, fh * 0.22f + t, fw - t, fh - t, r * 0.5f) ||
                       in_rounded(x, y, t, t, fw * 0.45f - t, fh * 0.4f, r * 0.5f);
    return outer && !inner;
  });
}

// A floppy disk as an outline: its top right corner cut, its shutter (filled) at the top and its
// label (an outline) at the bottom.
void paint_floppy(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
  const f32 t = fh * 0.12f > 1.2f ? fh * 0.12f : 1.2f;
  const f32 cut = fw * 0.24f;
  paint_sampled(base, ax, ay, w, h, [&](f32 x, f32 y) noexcept {
    const bool outer = in_rounded(x, y, 0, 0, fw, fh, fh * 0.1f) && x - (fw - cut) <= y;
    if (!outer)
      return false;
    const bool inner = x > t && x < fw - t && y > t && y < fh - t && x - (fw - cut) <= y - t * 1.4f;
    const bool shutter = x >= fw * 0.28f && x <= fw * 0.64f && y <= fh * 0.36f;
    const bool label = x >= fw * 0.2f && x <= fw * 0.8f && y >= fh * 0.56f &&
                       !(x > fw * 0.2f + t && x < fw * 0.8f - t && y > fh * 0.56f + t);
    return !inner || shutter || label;
  });
}

// gz's padlock: a body, its shackle above it (arg set: the shackle open).
void paint_lock(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  const bool open = arg != nullptr;
  const f32 fw = static_cast<f32>(w), fh = static_cast<f32>(h);
  const f32 t = fw * 0.15f > 1.2f ? fw * 0.15f : 1.2f;
  const f32 body = fh * 0.5f;
  paint_sampled(base, ax, ay, w, h, [&](f32 x, f32 y) noexcept {
    if (in_rounded(x, y, 0, body, fw, fh, fw * 0.14f))
      return true;
    // the shackle: an upturned U, an arc over two legs down into the body (open: no right leg)
    const f32 cx = fw / 2.0f, cy = fh * (open ? 0.28f : 0.32f), ro = fw * 0.32f, dx = x - cx;
    if (y > cy) {
      if (open && dx > 0)
        return false;
      return y < body + 1 && dx * dx <= ro * ro && dx * dx >= (ro - t) * (ro - t);
    }
    const f32 d = fast_sqrtf(dx * dx + (y - cy) * (y - cy));
    return d <= ro && d >= ro - t;
  });
}

// Shape keys: 0xF12S0000 | size (S the shape).
constexpr u32 kKeyChevron = 0xF1200000u;  // + dir << 16
constexpr u32 kKeyCross = 0xF1240000u;
constexpr u32 kKeyPlus = 0xF1250000u;
constexpr u32 kKeyTick = 0xF1260000u;
constexpr u32 kKeyFolder = 0xF1270000u;
constexpr u32 kKeyFloppy = 0xF1280000u;
constexpr u32 kKeyLock = 0xF1290000u;
constexpr u32 kKeyUnlock = 0xF12A0000u;

u32 shape_key(u32 kind, i32 a, i32 b = 0) noexcept {
  return kind | (static_cast<u32>(a) & 0xFFu) << 8 | (static_cast<u32>(b) & 0xFFu);
}

// A shape at (x, y), pixel-aligned as gz's atlas draws its shapes.
void push_shape(const AtlasEntry* ae, f32 x, f32 y, f32 w, f32 h, GpuColor col) noexcept {
  push_atlas_entry(ae, static_cast<f32>(static_cast<i32>(x + 0.5f)), static_cast<f32>(static_cast<i32>(y + 0.5f)), w,
                   h, col);
}

// A chevron of height h (pointing across) or width h (up or down) with its middle at (x, y).
void chevron_dir(int dir, f32 h, f32 x, f32 y, GpuColor col) noexcept {
  const i32 big = static_cast<i32>(h + 0.5f), small = static_cast<i32>(h * 0.56f + 0.5f);
  if (big < 3)
    return;
  const bool across = dir == kDirRight || dir == kDirLeft;
  const i32 w = across ? small : big, hh = across ? big : small;
  const auto* ae = get_or_paint_shape_arg(kKeyChevron | static_cast<u32>(dir) << 16 | shape_key(0, w, hh), w,
                                          hh, paint_chevron_dir, &kDirs[dir]);
  push_shape(ae, x - static_cast<f32>(w) / 2.0f, y - static_cast<f32>(hh) / 2.0f, static_cast<f32>(w),
                   static_cast<f32>(hh), col);
}

void cross_shape(bool plus, i32 size, f32 cx, f32 cy, GpuColor col) noexcept {
  if (size < 2)
    return;
  const auto* ae = get_or_paint_shape_arg(shape_key(plus ? kKeyPlus : kKeyCross, size, size), size, size,
                                          paint_cross, plus ? &kDirs[0] : nullptr);
  push_shape(ae, cx - static_cast<f32>(size) / 2.0f, cy - static_cast<f32>(size) / 2.0f,
                   static_cast<f32>(size), static_cast<f32>(size), col);
}

constexpr GpuColor kGreen{0x5C / 255.0f, 0xD6 / 255.0f, 0x5C / 255.0f, 1.0f};  // gz's accents
constexpr GpuColor kRed{0xF0 / 255.0f, 0x4A / 255.0f, 0x4A / 255.0f, 1.0f};

// The folder, floppy and padlock in a w x h place at (x, y), with their badges.
void boxed_icon(u8 c, f32 x, f32 y, f32 w, f32 h, GpuColor col) noexcept {
  if (w <= 0.0f || h <= 0.0f)
    return;
  const GpuColor shade{0.0f, 0.0f, 0.0f, 0.85f * col.a};
  const GpuColor green{kGreen.r, kGreen.g, kGreen.b, col.a};
  if (c == gfx_icon::kSave || c == gfx_icon::kSaveHere || c == gfx_icon::kSaveAdd) {
    const i32 s = static_cast<i32>(h * 0.62f + 0.5f);
    if (s < 3)
      return;
    const f32 fx = x + (w - static_cast<f32>(s)) / 2.0f, fy = y + (h - static_cast<f32>(s)) / 2.0f;
    push_shape(get_or_paint_shape(shape_key(kKeyFloppy, s, s), s, s, paint_floppy), fx, fy,
                     static_cast<f32>(s), static_cast<f32>(s), col);
    if (c == gfx_icon::kSaveHere) {
      const i32 size = static_cast<i32>(static_cast<f32>(s) * 0.8f + 0.5f);
      const i32 outline = static_cast<i32>(static_cast<f32>(s) * 1.05f + 0.5f);
      const f32 bx = fx + static_cast<f32>(s) - static_cast<f32>(size) * 0.35f;
      const f32 by = fy + static_cast<f32>(s) - static_cast<f32>(size) * 0.4f;
      push_shape(get_or_paint_shape(shape_key(kKeyTick, outline, outline), outline, outline, paint_tick),
                       bx - static_cast<f32>(outline) / 2.0f, by - static_cast<f32>(outline) / 2.0f,
                       static_cast<f32>(outline), static_cast<f32>(outline), shade);
      push_shape(get_or_paint_shape(shape_key(kKeyTick, size, size), size, size, paint_tick),
                       bx - static_cast<f32>(size) / 2.0f, by - static_cast<f32>(size) / 2.0f,
                       static_cast<f32>(size), static_cast<f32>(size), green);
    }
    if (c == gfx_icon::kSaveAdd) {  // a green + on its lower right corner, as the new folder's
      const i32 size = static_cast<i32>(static_cast<f32>(s) * 0.62f + 0.5f);
      const i32 outline = static_cast<i32>(static_cast<f32>(s) * 0.86f + 0.5f);
      const f32 bx = fx + static_cast<f32>(s) - static_cast<f32>(size) * 0.4f;
      const f32 by = fy + static_cast<f32>(s) - static_cast<f32>(size) * 0.4f;
      cross_shape(true, outline, bx, by, shade);
      cross_shape(true, size, bx, by, green);
    }
    return;
  }
  const bool folder = c == gfx_icon::kFolder || c == gfx_icon::kFolderAdd || c == gfx_icon::kFolderRemove ||
                      c == gfx_icon::kFolderUp;
  const bool lock = c == gfx_icon::kLock || c == gfx_icon::kUnlock;
  if (!folder && !lock)
    return;
  const i32 sh = static_cast<i32>(h * (folder ? 0.62f : 0.7f) + 0.5f);
  const i32 sw = folder ? static_cast<i32>(static_cast<f32>(sh) * 1.3f + 0.5f)
                        : static_cast<i32>(static_cast<f32>(sh) * 0.78f + 0.5f);
  if (sh < 3 || sw < 2)
    return;
  const f32 fx = x + (w - static_cast<f32>(sw)) / 2.0f, fy = y + (h - static_cast<f32>(sh)) / 2.0f;
  const AtlasEntry* ae =
      folder ? get_or_paint_shape(shape_key(kKeyFolder, sw, sh), sw, sh, paint_folder)
             : get_or_paint_shape_arg(shape_key(c == gfx_icon::kLock ? kKeyLock : kKeyUnlock, sw, sh), sw, sh,
                                      paint_lock, c == gfx_icon::kUnlock ? &kDirs[1] : nullptr);
  push_shape(ae, fx, fy, static_cast<f32>(sw), static_cast<f32>(sh), col);
  if (c == gfx_icon::kFolderUp) {  // a green ^ on its lower right corner, on a dark one a little bigger
    const f32 size = static_cast<f32>(sh) * 0.7f;
    const f32 bx = fx + static_cast<f32>(sw) - size * 0.5f, by = fy + static_cast<f32>(sh) - size * 0.4f;
    chevron_dir(kDirUp, static_cast<f32>(sh) * 0.95f, bx, by, shade);
    chevron_dir(kDirUp, size, bx, by, green);
  }
  if (c == gfx_icon::kFolderAdd || c == gfx_icon::kFolderRemove) {  // its badge on the lower right
    const bool add = c == gfx_icon::kFolderAdd;
    const i32 size = static_cast<i32>(static_cast<f32>(sh) * 0.62f + 0.5f);
    const i32 outline = static_cast<i32>(static_cast<f32>(sh) * 0.86f + 0.5f);
    const f32 bx = fx + static_cast<f32>(sw) - static_cast<f32>(size) * 0.55f;
    const f32 by = fy + static_cast<f32>(sh) - static_cast<f32>(size) * 0.55f;
    cross_shape(add, outline, bx, by, shade);
    cross_shape(add, size, bx, by, add ? green : GpuColor{kRed.r, kRed.g, kRed.b, col.a});
  }
}

// gz's checkbox, rounded: its outline, or (arg set) filled.
f32 box_distance(f32 px, f32 py, f32 s, f32 radius) noexcept {
  const f32 half = s / 2.0f - 0.5f;
  const f32 qx = (px - s / 2.0f < 0 ? s / 2.0f - px : px - s / 2.0f) - (half - radius);
  const f32 qy = (py - s / 2.0f < 0 ? s / 2.0f - py : py - s / 2.0f) - (half - radius);
  const f32 ox = qx > 0 ? qx : 0.0f, oy = qy > 0 ? qy : 0.0f;
  return fast_sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0 ? qx : 0.0f) : (qy < 0 ? qy : 0.0f)) - radius;
}

void paint_box(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  const f32 s = static_cast<f32>(w), line = s / 8.0f > 1.2f ? s / 8.0f : 1.2f;
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) noexcept {
    const f32 d = box_distance(px, py, s, s * 0.24f);
    const f32 edge = d + line / 2.0f < 0 ? -(d + line / 2.0f) : d + line / 2.0f;
    return Rg8{255u, cov8(std::clamp(arg ? 0.5f - d : line / 2.0f + 0.5f - edge, 0.0f, 1.0f))};
  });
}

constexpr u32 kKeyBox = 0xF12B0000u;
constexpr u32 kKeyBoxFilled = 0xF12C0000u;

}  // namespace

void draw_gz_chevron(int dir, f32 h, f32 cx, f32 cy, GpuColor col) noexcept { chevron_dir(dir, h, cx, cy, col); }

void draw_gz_cross(bool plus, i32 size, f32 cx, f32 cy, GpuColor col) noexcept {
  cross_shape(plus, size, cx, cy, col);
}

void draw_gz_boxed_icon(u8 c, f32 x, f32 y, f32 w, f32 h, GpuColor col) noexcept { boxed_icon(c, x, y, w, h, col); }

void draw_gz_checkbox(f32 x, f32 y, i32 size, bool on, GpuColor col) noexcept {
  if (size < 4)
    return;
  const f32 sz = static_cast<f32>(size);
  const f32 sx = static_cast<f32>(static_cast<i32>(x + 0.5f)), sy = static_cast<f32>(static_cast<i32>(y + 0.5f));
  if (on) {
    push_atlas_entry(get_or_paint_shape_arg(shape_key(kKeyBoxFilled, size, size), size, size, paint_box, &kDirs[0]),
                     sx, sy, sz, sz, rgb_to_gpu(kCheckOnRgb, col.a));
    push_atlas_entry(get_or_paint_shape(shape_key(kKeyTick, size, size), size, size, paint_tick), sx, sy, sz, sz,
                     rgb_to_gpu(kBandDarkRgb, col.a));
  } else {
    push_atlas_entry(get_or_paint_shape_arg(shape_key(kKeyBox, size, size), size, size, paint_box, nullptr), sx, sy,
                     sz, sz, GpuColor{col.r, col.g, col.b, 0.9f * col.a});
  }
}

void draw_gz_centred_glyph(u32 cp, i32 gem, f32 cx, f32 cy, GpuColor col) noexcept {
  const RasterGlyph* rg = game_font_glyph(FontFace::Glyphs, cp, gem);
  if (!rg)
    return;
  const AtlasEntry* ae = get_atlas_glyph_plain(*rg);
  if (!ae)
    return;
  // the pen and baseline that put its middle there, the glyph pixel-aligned on the pen as gz draws it
  const f32 pen = cx - static_cast<f32>(rg->w) / 2.0f - static_cast<f32>(rg->xoff);
  const f32 top = cy - static_cast<f32>(rg->h) / 2.0f;
  const auto at = [&](f32 p) noexcept { return static_cast<f32>(static_cast<i32>(p + 0.5f) + rg->xoff); };
  push_atlas_entry(ae, at(pen + 1.0f), top + 1.0f, static_cast<f32>(ae->w), static_cast<f32>(ae->h),
                   GpuColor{0, 0, 0, 0.5f * col.a});
  push_atlas_entry(ae, at(pen), top, static_cast<f32>(ae->w), static_cast<f32>(ae->h), col);
}

bool is_text_icon(u8 k) noexcept {
  return (k >= kCheckOff && k <= 0x09 && k != kWideRest) || k == gfx_icon::kRight || k == gfx_icon::kLeft ||
         k == kPicture || (k >= gfx_icon::kFolderAdd && k <= gfx_icon::kSaveAdd) || k == gfx_icon::kLock ||
         k == gfx_icon::kUnlock;
}

usize text_icon_len(std::string_view text, usize at, int& cells) noexcept {
  const u8 k = static_cast<u8>(text[at]);
  if (k == kPicture) {  // two cells, the picture's number in the second
    cells = 2;
    return at + 1 < text.size() ? 2 : 1;
  }
  const bool wide = at + 1 < text.size() && static_cast<u8>(text[at + 1]) == kWideRest;
  cells = wide ? 2 : 1;
  return wide ? 2 : 1;
}

f32 text_cell_w(i32 px_h) noexcept { return static_cast<f32>(px_h) * 8.0f / 9.0f; }

f32 draw_text_icon(u8 k, int cells, f32 left, f32 mid_y, i32 em, GpuColor col, bool draw) noexcept {
  const f32 cell_w = text_cell_w(em);
  const f32 width = static_cast<f32>(cells) * cell_w;
  if (!draw || k == kPicture)
    return width;
  const f32 fem = static_cast<f32>(em);
  if (k == kCheckOff || k == kCheckOn) {  // at the right of its cells
    const i32 size = static_cast<i32>(fem * 0.8f + 0.5f);
    const f32 sz = static_cast<f32>(size);
    if (size < 6)
      return width;
    const bool on = k == kCheckOn;
    const auto* ae = get_or_paint_shape((on ? 0xF1010000u : 0xF1020000u) | static_cast<u32>(size), size, size,
                                        on ? paint_check_on : paint_check_off);
    const GpuColor c = on ? rgb_to_gpu(kCheckOnRgb, 0.96f * col.a) : GpuColor{col.r, col.g, col.b, 0.72f * col.a};
    push_atlas_entry(ae, left + width - sz - fem * 0.4f, mid_y - sz / 2.0f, sz, sz, c);
    return width;
  }
  const f32 cx = left + width / 2.0f;
  const int dir = k == gfx_icon::kUp     ? kDirUp
                  : k == gfx_icon::kDown ? kDirDown
                  : k == gfx_icon::kLeft ? kDirLeft
                  : k == gfx_icon::kRight ? kDirRight
                                          : -1;
  if (dir >= 0) {
    chevron_dir(dir, fem * 0.62f, cx, mid_y, col);
    return width;
  }
  if (k == gfx_icon::kRemove || k == gfx_icon::kAdd) {
    cross_shape(k == gfx_icon::kAdd, static_cast<i32>(fem * 0.5f + 0.5f), cx, mid_y, col);
    return width;
  }
  if (k == gfx_icon::kWrench) {  // the game's gear, as big as the text's capitals
    draw_centred_glyph(glyph::kGear, static_cast<i32>(fem * 1.25f), cx, mid_y, col, true);
    return width;
  }
  const f32 h = 10.0f * fem / 9.0f;  // gz's cell height
  boxed_icon(k, left, mid_y - h / 2.0f, width, h, col);
  return width;
}

void draw_centred_glyph(u32 cp, i32 em, f32 cx, f32 cy, GpuColor col, bool shadow) noexcept {
  if (em < 6) em = 6;
  const RasterGlyph* rg = game_font_glyph(FontFace::Glyphs, cp, em);
  if (!rg || rg->w <= 0 || rg->h <= 0)
    return;
  const AtlasEntry* ae = get_atlas_glyph(*rg);
  if (!ae)
    return;
  const f32 gx = cx - static_cast<f32>(rg->w) * 0.5f;
  const f32 gy = cy - static_cast<f32>(rg->h) * 0.5f;
  if (shadow) {
    const f32 off = static_cast<f32>(em) > 18.0f ? 2.0f : 1.0f;
    push_atlas_entry(ae, gx + off, gy + off, static_cast<f32>(rg->w), static_cast<f32>(rg->h),
                     GpuColor{0.0f, 0.0f, 0.0f, 0.55f * col.a});
  }
  push_atlas_entry(ae, gx, gy, static_cast<f32>(rg->w), static_cast<f32>(rg->h), col);
}


}  // namespace gz::render::gpu
