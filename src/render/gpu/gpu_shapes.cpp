#include "render/gpu/gpu_context.hpp"

#include <algorithm>
#include <array>
#include <string_view>

#include "platform/buttons.hpp"
#include "core/string.hpp"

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
  const i32 gem = static_cast<i32>(static_cast<f32>(px_h) * 1.15f + 0.5f);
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
// are rendered as External font button glyphs.
f32 draw_or_measure_rich_text(f32 x, f32 y, std::string_view text, FontFace face, i32 px_h,
                              GpuColor text_col, GpuColor btn_col, bool draw) noexcept {
  f32 cx = x;
  usize pos = 0;
  const f32 sp_w = measure_text(" ", face, px_h);
  while (pos < text.size()) {
    if (text[pos] == ' ') {
      cx += sp_w;
      ++pos;
      continue;
    }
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
          cx += measure_text(pre, face, px_h);
        }
        cx += draw_or_measure_glyph(g1, cx, y, px_h, btn_col, draw);
        if (g2 != 0) {
          cx += draw_or_measure_glyph(g2, cx, y, px_h, btn_col, draw);
        }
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
      push_text(x, y, "unbound", FontFace::Regular, px_h, dim_col);
    return measure_text("unbound", FontFace::Regular, px_h);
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
