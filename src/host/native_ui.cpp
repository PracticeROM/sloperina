#include "host/native_ui.hpp"

#include "core/string.hpp"
#include "render/font_bitmap.hpp"
#include "render/ui_theme.hpp"

namespace gz::render {

namespace {

u32 apply_alpha(u32 rgba, f32 mult) noexcept {
  const u32 a = (rgba >> 24) & 0xFFu;
  const f32 scaled = static_cast<f32>(a) * mult;
  const u32 na = scaled <= 0.0f ? 0u : (scaled >= 255.0f ? 255u : static_cast<u32>(scaled));
  return (rgba & 0x00FFFFFFu) | (na << 24);
}

}  // namespace

void render_native_menu(IUiCanvas& canvas, const TextPanel& panel, i32 /*screen_w*/,
                        i32 /*screen_h*/, f32 opacity) noexcept {
  if (!panel.visible || panel.rows == 0 || panel.cols == 0)
    return;

  const i32 sc = panel.scale > 0 ? panel.scale : 2;
  const i32 row_h = kGlyphPx * sc + 6;
  const i32 pad = theme::kMenuPadPx;
  const i32 panel_w = static_cast<i32>(panel.cols) * kGlyphPx * sc + pad * 2;
  const i32 panel_h = static_cast<i32>(panel.rows) * row_h + pad * 2;

  const u32 bg = apply_alpha(theme::kPreviewBgRgba, opacity);
  const u32 border = apply_alpha(theme::kPreviewBorderRgba, opacity);
  const u32 sel_bg = apply_alpha(theme::kPreviewSelBgRgba, opacity);
  const u32 sel_line = apply_alpha(theme::kPreviewSelLineRgba, opacity);

  canvas.draw_band(panel.x, panel.y, panel_w, panel_h, bg, 16);
  canvas.fill_rect(panel.x, panel.y, panel_w, 2, border);
  canvas.fill_rect(panel.x, panel.y + panel_h - 2, panel_w, 2, border);

  for (usize r = 0; r < panel.rows && r < kPanelRows; ++r) {
    const auto& meta = panel.row_meta[r];
    const i32 ry = panel.y + pad + static_cast<i32>(r) * row_h;
    if (meta.selected) {
      canvas.draw_band(panel.x + 4, ry - 2, panel_w - 8, row_h, sel_bg, 8);
      canvas.fill_rect(panel.x + 8, ry - 2, panel_w - 16, 1, sel_line);
      canvas.fill_rect(panel.x + 8, ry + row_h - 3, panel_w - 16, 1, sel_line);
    }

    const std::string_view lbl = cstr_view(meta.label.data(), meta.label.size());
    const std::string_view val = cstr_view(meta.value.data(), meta.value.size());
    if (!lbl.empty() || !val.empty()) {
      const i32 indent_px = static_cast<i32>(meta.indent) * theme::kMenuIndentPx;
      u32 text_col = meta.selected ? 0xFFFFF7DCu : 0xFFE8E2D0u;
      if (meta.kind == RowKind::Title)
        text_col = theme::kPreviewTitleRgba;
      else if (meta.kind == RowKind::Heading)
        text_col = theme::kPreviewHeadingRgba;
      else if (meta.kind == RowKind::Hint)
        text_col = theme::kPreviewHintRgba;

      if (!lbl.empty())
        canvas.draw_text(panel.x + pad + indent_px, ry + 2, lbl, text_col, sc);
      if (!val.empty()) {
        const i32 val_w = static_cast<i32>(val.size()) * kGlyphPx * sc;
        u32 val_col = text_col;
        if (meta.kind == RowKind::ToggleOn)
          val_col = theme::kPreviewToggleOnRgba;
        else if (meta.kind == RowKind::ToggleOff)
          val_col = theme::kPreviewToggleOffRgba;
        canvas.draw_text(panel.x + panel_w - pad - val_w, ry + 2, val, val_col, sc);
      }
      continue;
    }

    // Fallback: draw raw TextPanel cell row.
    FixedString<kPanelCols + 1> line;
    usize last_nonspace = 0;
    u32 first_rgb = 0xFFFFFFu;
    bool got_rgb = false;
    for (usize c = 0; c < panel.cols && c < kPanelCols; ++c) {
      const auto& cell = panel.cells[r * kPanelCols + c];
      const char ch = cell.ch ? static_cast<char>(cell.ch) : ' ';
      line.push_back(ch);
      if (ch != ' ') {
        last_nonspace = c + 1;
        if (!got_rgb) {
          first_rgb = cell.rgb;
          got_rgb = true;
        }
      }
    }
    if (last_nonspace > 0) {
      canvas.draw_text(panel.x + pad, ry + 2, sv_slice(line.view(), 0, last_nonspace),
                       0xFF000000u | first_rgb, sc);
    }
  }
}

void render_native_watches(IUiCanvas& canvas, const WatchFrame& watches, i32 screen_w, i32 screen_h,
                           f32 opacity) noexcept {
  if (!watches.visible || watches.count == 0)
    return;

  const i32 sc = 2;
  const i32 row_h = kGlyphPx * sc + 4;
  const i32 pad = theme::kWatchPadPx;
  const i32 panel_w = theme::kWatchPanelW;
  const i32 panel_h = static_cast<i32>(watches.count) * row_h + pad * 2;

  i32 x = screen_w * watches.x / 1000;  // thousandths
  i32 y = screen_h * watches.y / 1000;
  if (watches.corner != PanelCorner::Custom) {
    const bool right = watches.corner == PanelCorner::TopRight || watches.corner == PanelCorner::BottomRight;
    const bool bottom = watches.corner == PanelCorner::BottomLeft || watches.corner == PanelCorner::BottomRight ||
                        watches.corner == PanelCorner::BottomCentre;
    const bool centre = watches.corner == PanelCorner::TopCentre || watches.corner == PanelCorner::BottomCentre;
    x = centre ? (screen_w - panel_w) / 2 : right ? screen_w - panel_w - theme::kCornerMarginPx : theme::kCornerMarginPx;
    y = bottom ? screen_h - panel_h - theme::kCornerMarginPx : theme::kCornerMarginPx;
  }

  canvas.draw_band(x, y, panel_w, panel_h, apply_alpha(0xC8111319u, opacity), 12);
  for (usize i = 0; i < watches.count && i < watches.rows.size(); ++i) {
    const auto& r = watches.rows[i];
    const i32 ry = y + pad + static_cast<i32>(i) * row_h;
    const std::string_view lbl = cstr_view(r.label.data(), r.label.size());
    const std::string_view val = cstr_view(r.value.data(), r.value.size());
    const u32 col = 0xFF000000u | (r.locked ? 0xFFE070u : r.rgb);
    if (!lbl.empty())
      canvas.draw_text(x + pad, ry, lbl, 0xFFB8C7D9u, sc);
    if (!val.empty()) {
      const i32 vw = static_cast<i32>(val.size()) * kGlyphPx * sc;
      canvas.draw_text(x + panel_w - pad - vw, ry, val, col, sc);
    }
  }
}

void render_native_input_display(IUiCanvas& canvas, const InputDisplayFrame& pad, i32 /*screen_w*/,
                                 i32 screen_h, f32 opacity) noexcept {
  if (!pad.visible)
    return;
  const i32 scale = (pad.size == InputDisplaySize::Small) ? 1 : (pad.size == InputDisplaySize::Large ? 3 : 2);
  const i32 w = 180 * scale;
  const i32 h = 28 * scale;
  const i32 x = (pad.attach == InputDisplayAttach::Free) ? pad.x : 24;
  const i32 y = (pad.attach == InputDisplayAttach::Free) ? pad.y : (screen_h - h - 24);

  canvas.draw_band(x, y, w, h, apply_alpha(0xB8111319u, opacity), 8);
  FixedString<48> summary;
  constexpr struct { u32 bit; char tag; } kBtns[] = {
      {1u << 0, 'A'}, {1u << 1, 'B'}, {1u << 2, 'X'}, {1u << 3, 'Y'},
      {1u << 6, 'L'}, {1u << 7, 'R'}, {1u << 8, 'Z'}, {1u << 9, 'z'},
  };
  for (const auto& b : kBtns) {
    if (pad.buttons & b.bit)
      summary.push_back(b.tag);
  }
  if (!summary.empty())
    canvas.draw_text(x + 8, y + 6, summary.view(), 0xFFFFF7DCu, scale);
}

void render_native_guide(IUiCanvas& canvas, const GuideFrame& guide, i32 screen_w, i32 screen_h,
                         f32 opacity) noexcept {
  if (!guide.visible)
    return;
  const std::string_view text = cstr_view(guide.text.data(), guide.text.size());
  if (text.empty())
    return;
  const i32 sc = 2;
  const i32 bar_h = kGlyphPx * sc + 16;
  const i32 bar_y = screen_h - bar_h - 12;
  canvas.draw_band(40, bar_y, screen_w - 80, bar_h, apply_alpha(0xCC111319u, opacity), 24);
  const i32 tw = static_cast<i32>(text.size()) * kGlyphPx * sc;
  canvas.draw_text((screen_w - tw) / 2, bar_y + 8, text, 0xFFF5EFE0u, sc);
}

void render_native_log_notices(IUiCanvas& canvas, const LogFrame& logs, i32 screen_w, i32 screen_h,
                               f32 opacity) noexcept {
  if (logs.count == 0)
    return;
  const i32 sc = 2;
  const i32 row_h = kGlyphPx * sc + 6;
  const i32 base_y = screen_h - 48;
  for (usize i = 0; i < logs.count && i < logs.entries.size(); ++i) {
    const auto& e = logs.entries[i];
    const std::string_view text = cstr_view(e.text.data(), e.text.size());
    if (text.empty())
      continue;
    f32 fade = 1.0f;
    if (e.max_frames > 30 && e.age_frames + 30 > e.max_frames)
      fade = static_cast<f32>(e.max_frames - e.age_frames) / 30.0f;
    const i32 y = base_y - static_cast<i32>(i) * row_h;
    const i32 tw = static_cast<i32>(text.size()) * kGlyphPx * sc;
    const i32 x = (screen_w - tw) / 2;
    canvas.draw_band(x - 16, y - 3, tw + 32, row_h, apply_alpha(0xB0111319u, opacity * fade), 12);
    canvas.draw_text(x, y, text, apply_alpha(0xFF000000u | e.rgb, fade), sc);
  }
}

void render_native_frame(IUiCanvas& canvas, const CpuUiFrame& frame, i32 screen_w,
                         i32 screen_h) noexcept {
  render_native_watches(canvas, frame.watches, screen_w, screen_h, frame.opacity);
  render_native_input_display(canvas, frame.input_display, screen_w, screen_h, frame.opacity);
  render_native_menu(canvas, frame.menu, screen_w, screen_h, frame.opacity);
  if (frame.notice.visible)
    render_native_menu(canvas, frame.notice, screen_w, screen_h, frame.opacity);
  render_native_log_notices(canvas, frame.log_notices, screen_w, screen_h, frame.opacity);
  render_native_guide(canvas, frame.guide, screen_w, screen_h, frame.opacity);
}

}  // namespace gz::render
