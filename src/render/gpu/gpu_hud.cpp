#include "render/gpu/gpu_hud_internal.hpp"

#include <algorithm>
#include <string_view>

#include "core/string.hpp"
#include "render/gpu/ui_text.hpp"

namespace gz::render::gpu {

using namespace gz::render::theme;  // the UI palette (this file only)

namespace {

// A w x h panel in its corner (or centred at the top or bottom) of the visible area; a custom one
// where it was put (in thousandths of the area), kept whole on screen inside the margin.
void place_corner_rect(PanelCorner corner, i32 custom_x, i32 custom_y, f32 w, f32 h, i32 tex_w,
                       i32 tex_h, f32 margin, f32& out_x, f32& out_y) noexcept {
  const f32 aw = static_cast<f32>(tex_w);
  const f32 ah = static_cast<f32>(tex_h);
  const bool right = corner == PanelCorner::TopRight || corner == PanelCorner::BottomRight;
  const bool bottom = corner == PanelCorner::BottomLeft || corner == PanelCorner::BottomRight ||
                      corner == PanelCorner::BottomCentre;
  const bool centre = corner == PanelCorner::TopCentre || corner == PanelCorner::BottomCentre;
  out_x = centre ? (aw - w) * 0.5f : (right ? aw - w - margin : margin);
  out_y = bottom ? ah - h - margin : margin;
  if (corner == PanelCorner::Custom) {
    // custom_x/y: thousandths of the visible area
    out_x = std::max(std::min(static_cast<f32>(tex_w * custom_x / 1000), aw - w - margin), margin);
    out_y = std::max(std::min(static_cast<f32>(tex_h * custom_y / 1000), ah - h - margin), margin);
  }
}

// A watch's label: its text in the dim colour, then (the lock of a watch held) its icon half an em
// after it in the normal one, as gz's; returns its width.
f32 draw_or_measure_watch_label(f32 x, f32 y, std::string_view label, i32 px, bool draw) noexcept {
  usize text_end = 0;
  while (text_end < label.size() && !is_text_icon(static_cast<u8>(label[text_end])))
    ++text_end;
  std::string_view text = sv_slice(label, 0, text_end);
  while (!text.empty() && text.back() == ' ')
    text.remove_suffix(1);
  f32 w = measure_text(text, FontFace::Regular, px);
  if (draw)
    push_text(x, y, text, FontFace::Regular, px, rgb_to_gpu(kDimRgb, 1.0f));
  if (text_end < label.size()) {
    const std::string_view icons = sv_slice(label, text_end);
    w += static_cast<f32>(px) * 0.5f;
    if (draw)
      push_text(x + w, y, icons, FontFace::Regular, px, rgb_to_gpu(kNormalRgb, 1.0f));
    w += measure_text(icons, FontFace::Regular, px);
  }
  return w;
}

void measure_watches_gpu(const WatchFrame& watches, f32 fp_px, f32& out_w, f32& out_h) noexcept {
  const i32 row_px = static_cast<i32>(9.0f * fp_px + 0.5f);
  const f32 cap_h = watches.show_header ? (12.0f * fp_px) : 0.0f;
  const f32 row_h = 11.0f * fp_px;
  const f32 pad_x = 10.0f * fp_px;
  const f32 pad_y = 6.0f * fp_px;
  const f32 fl = 12.0f * fp_px;
  const f32 fr = 16.0f * fp_px;

  // As wide as the labels, a gap of an em and a half and the widest value; the widest value kept
  // while the same labels are shown at the same size, so the band holds still as they change.
  static constinit u32 kept_key = 0;
  static constinit f32 kept_val = 0.0f;
  u32 key = 2166136261u ^ static_cast<u32>(row_px);
  f32 max_lbl = 0.0f;
  f32 max_val = 0.0f;
  for (usize i = 0; i < watches.count && i < watches.rows.size(); ++i) {
    const auto& r = watches.rows[i];
    for (const char c : std::string_view(r.label.data()))
      key = (key ^ static_cast<u8>(c)) * 16777619u;
    const f32 lw = draw_or_measure_watch_label(0.0f, 0.0f, r.label.data(), row_px, false);
    const f32 vw = measure_text(r.value.data(), FontFace::Regular, row_px);
    if (lw > max_lbl) max_lbl = lw;
    if (vw > max_val) max_val = vw;
  }
  if (key != kept_key) {
    kept_key = key;
    kept_val = 0.0f;
  }
  kept_val = std::max(kept_val, max_val);
  const f32 content_w = max_lbl + 1.5f * static_cast<f32>(row_px) + kept_val;
  out_w = fl + pad_x + content_w + pad_x + fr;
  out_h = pad_y * 2.0f + cap_h + static_cast<f32>(watches.count) * row_h;
}

void draw_watches_at_gpu(const WatchFrame& watches, f32 x, f32 y, f32 band_w, f32 band_h,
                         f32 fp_px, f32 opacity) noexcept {
  const i32 cap_px = static_cast<i32>(7.5f * fp_px + 0.5f);
  const i32 row_px = static_cast<i32>(9.0f * fp_px + 0.5f);
  const f32 cap_h = watches.show_header ? (12.0f * fp_px) : 0.0f;
  const f32 row_h = 11.0f * fp_px;
  const f32 pad_x = 10.0f * fp_px;
  const f32 pad_y = 6.0f * fp_px;
  const f32 fl = 12.0f * fp_px;
  const f32 fr = 16.0f * fp_px;

  draw_band(x, y, band_w, band_h, fl, fr, 0.0f, 0.0f, opacity);
  const f32 cx = x + fl + pad_x;
  const f32 rx = x + band_w - fr - pad_x;
  f32 cy = y + pad_y;
  if (watches.show_header) {
    push_text(cx, cy + (cap_h - static_cast<f32>(cap_px)) * 0.38f, ui_tr("watches"), FontFace::Bold,
              cap_px, rgb_to_gpu(kTitleRgb, 0.92f));
    draw_faded_strip(cx, rx, cy + cap_h - 2.5f * fp_px, 1.0f * fp_px, 0.02f, 0.35f, kTitleRgb,
                     0.55f);
    cy += cap_h;
  }
  for (usize i = 0; i < watches.count && i < watches.rows.size(); ++i) {
    const auto& r = watches.rows[i];
    const f32 ty = cy + (row_h - static_cast<f32>(row_px)) * 0.5f;
    (void)draw_or_measure_watch_label(cx, ty, r.label.data(), row_px, true);
    const u32 vcol = r.rgb ? r.rgb : kNormalRgb;
    const f32 vw = measure_text(r.value.data(), FontFace::Regular, row_px);
    push_text(rx - vw, ty, r.value.data(), FontFace::Regular, row_px, rgb_to_gpu(vcol, 1.0f));
    cy += row_h;
  }
}

// The controls bar fades in when it's wanted and out when it isn't (a tenth a present), the last
// text kept meanwhile.
constexpr f32 kGuideFadeStep = 0.1f;
constinit std::array<char, 192> g_guide_shown{};
constinit f32 g_guide_alpha = 0.0f;

void emit_guide_gpu(const GuideFrame& in, i32 tex_w, i32 tex_h, f32 fp_px, f32 opacity) noexcept {
  const bool wanted = in.visible && in.text[0] != '\0';
  if (wanted)
    g_guide_shown = in.text;
  g_guide_alpha = wanted ? std::min(g_guide_alpha + kGuideFadeStep, 1.0f)
                         : std::max(g_guide_alpha - kGuideFadeStep, 0.0f);
  if (g_guide_alpha <= 0.0f)
    return;
  GuideFrame guide{};
  guide.alpha = g_guide_alpha;
  const std::string_view text(g_guide_shown.data());
  if (text.empty())
    return;
  const i32 px_h = static_cast<i32>(9.0f * fp_px + 0.5f);
  const f32 row_h = 14.0f * fp_px;
  const f32 pad_em = 0.9f * static_cast<f32>(px_h);
  const f32 fade_em = 2.5f * static_cast<f32>(px_h);
  const GpuColor tc = rgb_to_gpu(kNormalRgb, guide.alpha);
  const GpuColor bc = rgb_to_gpu(kSelectedRgb, guide.alpha);

  std::string_view lines[3]{};
  f32 widths[3]{};
  int n = 0;
  usize pos = 0;
  f32 max_w = 0.0f;
  while (pos < text.size() && n < 3) {
    const usize nl = text.find('\n', pos);
    lines[n] = (nl == std::string_view::npos) ? sv_slice(text, pos) : sv_slice(text, pos, nl - pos);
    widths[n] = draw_or_measure_rich_text(0.0f, 0.0f, lines[n], FontFace::Regular, px_h, tc, bc, false);
    if (widths[n] > max_w) max_w = widths[n];
    ++n;
    if (nl == std::string_view::npos)
      break;
    pos = nl + 1;
  }
  if (n == 0)
    return;

  const f32 band_w = max_w + (pad_em + fade_em) * 2.0f;
  const f32 band_h = static_cast<f32>(n) * row_h + 6.0f * fp_px;
  const f32 bx = (static_cast<f32>(tex_w) - band_w) * 0.5f;
  const f32 by = static_cast<f32>(tex_h) - 8.0f * fp_px - 6.0f * fp_px - band_h;  // over the margin
  draw_band(bx, by, band_w, band_h, fade_em, fade_em, 0.0f, 0.0f, opacity * guide.alpha);
  for (int i = 0; i < n; ++i) {
    const f32 lx = (static_cast<f32>(tex_w) - widths[i]) * 0.5f;
    const f32 ly = by + 3.0f * fp_px + static_cast<f32>(i) * row_h + (row_h - static_cast<f32>(px_h)) * 0.5f;
    (void)draw_or_measure_rich_text(lx, ly, lines[i], FontFace::Regular, px_h, tc, bc, true);
  }
}

void emit_splash_and_logs_gpu(const SplashState& splash, const LogFrame& logs,
                              f32 bottom_right_offset, i32 tex_w, i32 tex_h, f32 fp_px) noexcept {
  const i32 px_h = static_cast<i32>(9.0f * fp_px + 0.5f);
  const f32 row_h = 11.5f * fp_px;
  const f32 margin = 8.0f * fp_px;
  f32 cur_bottom = static_cast<f32>(tex_h) - margin - bottom_right_offset;

  // Bottom-right on-screen log notices (no background, right-aligned, fading row by row).
  for (usize i = 0; i < logs.count && i < logs.entries.size(); ++i) {
    const auto& e = logs.entries[i];
    const std::string_view t(e.text.data());
    if (t.empty())
      continue;
    f32 fade = 1.0f;
    const u16 solid = e.max_frames / 2u;
    if (e.max_frames > solid && e.age_frames > solid)
      fade = std::clamp(static_cast<f32>(e.max_frames - e.age_frames) /
                        static_cast<f32>(e.max_frames - solid),
                    0.0f, 1.0f);
    cur_bottom -= row_h;
    // As gz's grid sets it: right-aligned by its cells (8 font pixels a character, a cell of the
    // panel's margin after it), the game's narrower type starting at its first cell.
    const f32 cells = static_cast<f32>(t.size() + 1) * 8.0f * fp_px;
    push_text(static_cast<f32>(tex_w) - margin - cells, cur_bottom, t, FontFace::Regular, px_h,
              rgb_to_gpu(e.rgb ? e.rgb : kLogRgb, fade));
  }

  // Startup splash: bottom-right, no background, button-glyph prompt.
  if (splash.visible && splash.alpha > 0.01f) {
    const struct { std::string_view s; u32 col; } lines[5] = {
        {splash.title.data(), kDimRgb},
        {splash.date.data(), kDimRgb},
        {splash.url.data(), kLogRgb},
        {"", kLogRgb},
        {splash.prompt.data(), kNormalRgb},
    };
    for (int i = 4; i >= 0; --i) {
      cur_bottom -= row_h;
      if (lines[i].s.empty())
        continue;
      const GpuColor tc = rgb_to_gpu(lines[i].col, splash.alpha);
      const GpuColor bc = rgb_to_gpu(kSelectedRgb, splash.alpha);
      const f32 tw = draw_or_measure_rich_text(0.0f, cur_bottom, lines[i].s, FontFace::Regular,
                                               px_h, tc, bc, false);
      (void)draw_or_measure_rich_text(static_cast<f32>(tex_w) - margin - tw, cur_bottom, lines[i].s,
                                      FontFace::Regular, px_h, tc, bc, true);
    }
  }
}

// Copies panel row `r` into `raw` (blank cells -> ' '); returns its length without trailing spaces.
usize panel_row_text(const TextPanel& panel, usize r, char (&raw)[kPanelCols + 1]) noexcept {
  usize len = 0;
  for (usize c = 0; c < panel.cols && c < kPanelCols; ++c) {
    const char ch = panel.cells[r * kPanelCols + c].ch
                        ? static_cast<char>(panel.cells[r * kPanelCols + c].ch)
                        : ' ';
    raw[c] = ch;
    if (ch != ' ')
      len = c + 1;
  }
  return len;
}

void emit_watch_panel_gpu(const TextPanel& panel) noexcept {
  if (!panel.visible || panel.cols == 0 || panel.rows == 0)
    return;

  const i32 font_px = 16 + (panel.scale - 1) * 3;
  const f32 row_h = static_cast<f32>(font_px + 7);
  const f32 pad_x = 18.0f;
  const f32 pad_y = 12.0f;

  f32 max_w = 140.0f;
  usize used_rows = 0;
  for (usize r = 0; r < panel.rows && r < kPanelRows; ++r) {
    char raw[kPanelCols + 1]{};
    const usize len = panel_row_text(panel, r, raw);
    if (len > 0) {
      used_rows = r + 1;
      const f32 w = measure_text(std::string_view(raw, len), FontFace::Regular, font_px);
      if (w > max_w)
        max_w = w;
    }
  }
  if (used_rows == 0)
    return;

  const f32 panel_w = max_w + pad_x * 2.0f;
  const f32 panel_h = static_cast<f32>(used_rows) * row_h + pad_y * 2.0f;
  const f32 px = static_cast<f32>(panel.x);
  const f32 py = static_cast<f32>(panel.y);

  draw_band(px - 10.0f, py - 8.0f, panel_w + 34.0f, panel_h + 16.0f, 14.0f, 32.0f, 10.0f, 10.0f,
            0.70f);

  for (usize r = 0; r < used_rows; ++r) {
    char raw[kPanelCols + 1]{};
    const usize len = panel_row_text(panel, r, raw);
    if (len == 0)
      continue;
    const f32 ry = py + pad_y + static_cast<f32>(r) * row_h;
    const u32 col = r == 0 ? kTitleRgb : kNormalRgb;
    (void)draw_or_measure_rich_text(px + pad_x, ry, std::string_view(raw, len), FontFace::Regular,
                                    font_px, rgb_to_gpu(col, 1.0f), rgb_to_gpu(kSelectedRgb, 1.0f),
                                    true);
  }
}


}  // namespace

bool guide_fading() noexcept { return g_guide_alpha > 0.0f; }

f32 emit_hud_widgets_gpu(const CpuUiFrame& frame, i32 tex_w, i32 tex_h, f32 fp_px,
                         f32 band_op) noexcept {
  const bool has_w = frame.watches.visible && frame.watches.count > 0;
  const bool has_i = frame.input_display.visible;
  const bool attached = has_w && has_i && frame.input_display.attach != InputDisplayAttach::Free;
  const bool both_bl = has_w && has_i && !attached &&
                       frame.watches.corner == PanelCorner::BottomLeft &&
                       frame.input_display.corner == PanelCorner::BottomLeft &&
                       frame.input_display.show_background;
  const bool stacked = attached || both_bl;
  const f32 margin = 8.0f * fp_px;  // panels keep this far from the picture's edges
  const f32 in_band_sc = stacked ? fp_px : input_display_scale(frame.input_display, fp_px);

  f32 w_w = 0.0f, w_h = 0.0f, i_w = 0.0f, i_h = 0.0f;
  if (has_w) measure_watches_gpu(frame.watches, fp_px, w_w, w_h);
  if (has_i) measure_input_display_gpu(frame.input_display, fp_px, in_band_sc, i_w, i_h);
  if (stacked) {
    const f32 wider = w_w > i_w ? w_w : i_w;
    w_w = wider;
    i_w = wider;
  }

  f32 wx = 0.0f, wy = 0.0f, ix = 0.0f, iy = 0.0f;
  if (attached) {
    f32 bx = 0.0f, by = 0.0f;
    place_corner_rect(frame.watches.corner, frame.watches.x, frame.watches.y, w_w, w_h + i_h,
                      tex_w, tex_h, margin, bx, by);
    wx = ix = bx;
    if (frame.input_display.attach == InputDisplayAttach::AboveWatches) {
      iy = by;
      wy = by + i_h;
    } else {
      wy = by;
      iy = by + w_h;
    }
  } else {
    if (has_w)
      place_corner_rect(frame.watches.corner, frame.watches.x, frame.watches.y, w_w, w_h,
                        tex_w, tex_h, margin, wx, wy);
    if (has_i) {
      if (both_bl) {
        ix = wx;
        iy = wy - i_h;
        if (iy < margin) iy = margin;
      } else {
        place_corner_rect(frame.input_display.corner, frame.input_display.x, frame.input_display.y,
                          i_w, i_h, tex_w, tex_h, margin, ix, iy);
      }
    }
  }
  if (has_w) draw_watches_at_gpu(frame.watches, wx, wy, w_w, w_h, fp_px, band_op);
  if (has_i) draw_input_display_at_gpu(frame.input_display, ix, iy, i_w, i_h, fp_px, in_band_sc, band_op);

  f32 br_offset = 0.0f;
  if (has_w && frame.watches.corner == PanelCorner::BottomRight) {
    const f32 top_y = (attached && iy < wy) ? iy : wy;
    br_offset = (static_cast<f32>(tex_h) - margin - top_y) + 8.0f * fp_px;
  } else if (has_i && !attached && frame.input_display.corner == PanelCorner::BottomRight) {
    br_offset = i_h + 8.0f * fp_px;
  }
  return br_offset;
}

void emit_hud_overlays_gpu(const CpuUiFrame& frame, f32 br_offset, i32 tex_w, i32 tex_h, f32 fp_px,
                           f32 band_op) noexcept {
  emit_watch_panel_gpu(frame.notice);
  emit_splash_and_logs_gpu(frame.splash, frame.log_notices, br_offset, tex_w, tex_h, fp_px);
  emit_guide_gpu(frame.guide, tex_w, tex_h, fp_px, band_op);
}

namespace {

// A bar with round ends filling its w x h.
void paint_pause_bar(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 hw = static_cast<f32>(w) * 0.5f;
  const f32 hh = static_cast<f32>(h) * 0.5f;
  const f32 r = static_cast<f32>(w) * 0.32f;
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) noexcept {
    const f32 qx = (px < hw ? hw - px : px - hw) - (hw - r);
    const f32 qy = (py < hh ? hh - py : py - hh) - (hh - r);
    const f32 ox = qx > 0.0f ? qx : 0.0f;
    const f32 oy = qy > 0.0f ? qy : 0.0f;
    const f32 d = fast_sqrtf(ox * ox + oy * oy) + (qx > qy ? (qx < 0.0f ? qx : 0.0f) : (qy < 0.0f ? qy : 0.0f)) - r;
    return Rg8{255, cov8(std::clamp(0.5f - d, 0.0f, 1.0f))};
  });
}

// A play triangle pointing right, filling its w x h, its corners a little round.
void paint_pause_play(u8* base, i32 ax, i32 ay, i32 w, i32 h) noexcept {
  const f32 fw = static_cast<f32>(w);
  const f32 fh = static_cast<f32>(h);
  const f32 r = fw * 0.12f;
  const f32 pts[3][2] = {{r, r}, {fw - r, fh * 0.5f}, {r, fh - r}};
  f32 edges[3][3]{};  // each edge's inward normal and offset
  for (int i = 0; i < 3; ++i) {
    const f32 x0 = pts[i][0], y0 = pts[i][1], x1 = pts[(i + 1) % 3][0], y1 = pts[(i + 1) % 3][1];
    f32 nx = y0 - y1, ny = x1 - x0;
    const f32 len = fast_sqrtf(nx * nx + ny * ny);
    nx /= len;
    ny /= len;
    edges[i][0] = nx;
    edges[i][1] = ny;
    edges[i][2] = nx * x0 + ny * y0;
  }
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) noexcept {
    f32 d = -1e9f;
    for (const auto& e : edges) {
      const f32 out = e[2] - (e[0] * px + e[1] * py);
      d = out > d ? out : d;
    }
    return Rg8{255, cov8(std::clamp(0.5f - (d - r), 0.0f, 1.0f))};
  });
}

}  // namespace

// At the top left as gz has it: two bars (paused), or a bar and a play triangle (advancing a
// frame), smooth shapes on a soft shadow, 34 pixels high at 1080 lines.
void emit_pause_icon_gpu(const PauseIconState& pause, i32 tex_w, i32 tex_h) noexcept {
  if (!pause.visible)
    return;
  const f32 px = static_cast<f32>(tex_h) / 1080.0f;
  const i32 ih = static_cast<i32>(34.0f * px + 0.5f);
  const i32 bw = static_cast<i32>(static_cast<f32>(ih) * 0.3f + 0.5f);
  const i32 gap = static_cast<i32>(static_cast<f32>(ih) * 0.18f + 0.5f);
  const i32 tw = static_cast<i32>(static_cast<f32>(ih) * 0.62f + 0.5f);
  const f32 x = static_cast<f32>(static_cast<i32>(static_cast<f32>(tex_w) * 0.035f));
  const f32 y = static_cast<f32>(static_cast<i32>(static_cast<f32>(tex_h) * 0.045f));
  const f32 d = px * 1.5f;
  const AtlasEntry* bar = get_or_paint_shape(0xF1060000u | static_cast<u32>(ih), bw, ih, &paint_pause_bar);
  const AtlasEntry* play = pause.stepping ? get_or_paint_shape(0xF1070000u | static_cast<u32>(ih), tw, ih, &paint_pause_play) : nullptr;
  if (!bar)
    return;
  for (int pass = 0; pass < 2; ++pass) {  // the shadow, then the icon
    const f32 o = pass ? 0.0f : d;
    const GpuColor c = pass ? GpuColor{0.98f, 0.96f, 0.92f, 1.0f} : GpuColor{0.0f, 0.0f, 0.0f, 0.5f};
    push_atlas_entry(bar, x + o, y + o, static_cast<f32>(bw), static_cast<f32>(ih), c);
    const f32 x2 = x + static_cast<f32>(bw + gap) + o;
    if (!pause.stepping)
      push_atlas_entry(bar, x2, y + o, static_cast<f32>(bw), static_cast<f32>(ih), c);
    else if (play)
      push_atlas_entry(play, x2, y + o, static_cast<f32>(tw), static_cast<f32>(ih), c);
  }
}

}  // namespace gz::render::gpu
