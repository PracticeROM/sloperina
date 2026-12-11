#include "render/cpu_ui.hpp"

#include <atomic>
#include <cstdarg>
#include <cstdio>

#include <algorithm>
#include <utility>

#include "core/string.hpp"
#include "platform/buttons.hpp"
#include "platform/log.hpp"
#include "render/font_bitmap.hpp"
#include "render/nvn_types.hpp"

namespace gz::render {

namespace {

constinit TripleBuffer<CpuUiFrame> g_cpu_ui{};

u16 f32_to_f16(f32 v) noexcept {
  // Simple normalized [0..1] -> IEEE 754 binary16 conversion.
  if (v <= 0.0f)
    return 0;
  if (v >= 1.0f)
    return 0x3C00u;
  const u32 bits = __builtin_bit_cast(u32, v);
  const i32 exp = static_cast<i32>((bits >> 23) & 0xFFu) - 127 + 15;
  if (exp <= 0)
    return 0;
  const u32 mant = (bits >> 13) & 0x3FFu;
  return static_cast<u16>((static_cast<u32>(exp) << 10) | mant);
}

void write_pixel(u8* p, int fmt, u32 rgb) noexcept {
  const u8 r = static_cast<u8>(rgb >> 16);
  const u8 g = static_cast<u8>(rgb >> 8);
  const u8 b = static_cast<u8>(rgb);
  switch (fmt) {
    case kNvnFmtRgba8:
    case kNvnFmtRgba8Srgb:
    case kNvnFmtRgbx8Srgb:
      p[0] = r;
      p[1] = g;
      p[2] = b;
      p[3] = 0xFFu;
      break;
    case kNvnFmtRgb10A2: {
      const u32 r10 = (static_cast<u32>(r) * 1023u) / 255u;
      const u32 g10 = (static_cast<u32>(g) * 1023u) / 255u;
      const u32 b10 = (static_cast<u32>(b) * 1023u) / 255u;
      const u32 packed = r10 | (g10 << 10) | (b10 << 20) | (3u << 30);
      p[0] = static_cast<u8>(packed);
      p[1] = static_cast<u8>(packed >> 8);
      p[2] = static_cast<u8>(packed >> 16);
      p[3] = static_cast<u8>(packed >> 24);
      break;
    }
    case kNvnFmtRgba16F: {
      auto* h = reinterpret_cast<u16*>(p);
      h[0] = f32_to_f16(static_cast<f32>(r) / 255.0f);
      h[1] = f32_to_f16(static_cast<f32>(g) / 255.0f);
      h[2] = f32_to_f16(static_cast<f32>(b) / 255.0f);
      h[3] = 0x3C00u;
      break;
    }
    default:
      break;
  }
}

}  // namespace

TripleBuffer<CpuUiFrame>& cpu_ui_channel() noexcept { return g_cpu_ui; }

void TextPanel::clear(u32 bg) noexcept {
  visible = is_menu = show_controls = edit_alone = has_any_hint = has_any_check = false;
  title_rows = hint_rows = 0;
  page_id = 0;
  nav_dir = 0;
  selected_item_id = -1;
  x = y = 24;
  scale = 2;
  menu_opacity = 60;
  bg_rgb = bg;
  bind_select = bind_return = bind_menu = 0xFFFFFFFFu;
  cols = rows = 0;
  scroll_first = scroll_visible = scroll_total = scroll_top = 0;
  inner_first = inner_visible = inner_total = inner_top = 0;
  crumb[0] = hint[0] = widest_label[0] = widest_value[0] = widest_hint[0] = inner_widest[0] = '\0';
  inner_indent = 0;
  yoff = 0;
  for (auto& rm : row_meta) {
    rm = RowMeta{};
    rm.cursor_start = -1;
    rm.item_id = -1;
  }
  for (auto& c : cells) {
    c.ch = 0;
    c.rgb = 0xFFFFFFu;
  }
}

void TextPanel::set_row_meta(usize row, RowKind kind, u8 indent, bool selected,
                             std::string_view label, std::string_view value) noexcept {
  if (row >= kPanelRows)
    return;
  auto& rm = row_meta[row];
  rm.kind = kind;
  rm.indent = indent;
  rm.selected = selected;
  copy_to_array(rm.label, label);
  copy_to_array(rm.value, value);
}

void TextPanel::set_crumb(std::string_view text) noexcept { copy_to_array(crumb, text); }

void TextPanel::set_hint(std::string_view text) noexcept { copy_to_array(hint, text); }

void TextPanel::set_widest(std::string_view label, std::string_view value,
                           std::string_view hint_text) noexcept {
  copy_to_array(widest_label, label);
  copy_to_array(widest_value, value);
  copy_to_array(widest_hint, hint_text);
}

void TextPanel::put_text(usize col, usize row, std::string_view text, u32 rgb) noexcept {
  if (row >= kPanelRows)
    return;
  if (row + 1 > rows)
    rows = row + 1;
  for (usize i = 0; i < text.size() && col + i < kPanelCols; ++i) {
    auto& cell = cells[row * kPanelCols + col + i];
    cell.ch = static_cast<u8>(text[i]);
    cell.rgb = rgb;
    if (col + i + 1 > cols)
      cols = col + i + 1;
  }
}

RasterSize rasterize_panel(const TextPanel& panel, int nvn_format, u8* dst, usize dst_bytes) noexcept {
  const usize bpp = nvn_format_bpp(nvn_format);
  if (!panel.visible || panel.cols == 0 || panel.rows == 0 || bpp == 0)
    return {};

  // The panel's scale (in sixteenths: 32, 40, 48 as the menu's sizes, else whole), as large as
  // the buffer holds, never below 1x.
  i32 s = panel.scale >= kScaleOne ? panel.scale / kScaleOne : panel.scale;
  s = s < 1 ? 1 : (s > 4 ? 4 : s);
  // gz's panel (nvn.c's PANEL_W / PANEL_H, panel_pixel): its cells 8 font pixels wide and its rows 10
  // high (the glyph and 2 of spacing), a cell of margin left and right, half a cell above and below (and
  // the HUD's panels' yoff more above their text), scaled; no border
  const i32 yoff = panel.yoff;
  auto size_at = [&](i32 sc, i32& w, i32& h) noexcept {
    const i32 cols = panel.cols > 16 ? static_cast<i32>(panel.cols) : 16;  // gz's narrowest panel
    w = (cols + 2) * kGlyphPx * sc;
    h = (static_cast<i32>(panel.rows) * kGzCellH + kGlyphPx) * sc;
    return static_cast<usize>(w) * static_cast<usize>(h) * bpp;
  };
  i32 w = 0;
  i32 h = 0;
  while (size_at(s, w, h) > dst_bytes && s > 1)
    --s;
  if (size_at(s, w, h) > dst_bytes)
    return {};

  // Fill background.
  for (i32 y = 0; y < h; ++y) {
    u8* row_ptr = dst + static_cast<usize>(y) * static_cast<usize>(w) * bpp;
    for (i32 x = 0; x < w; ++x)
      write_pixel(row_ptr + static_cast<usize>(x) * bpp, nvn_format, panel.bg_rgb);
  }

  // Rasterize glyphs.
  for (usize r = 0; r < panel.rows; ++r) {
    for (usize c = 0; c < panel.cols; ++c) {
      const auto& cell = panel.cells[r * kPanelCols + c];
      if (cell.ch < kFontFirst || cell.ch > kFontLast)
        continue;
      const auto& glyph = kFont8x8[cell.ch - kFontFirst];
      const i32 gx = (kGlyphPx + static_cast<i32>(c) * kGlyphPx) * s;
      const i32 gy = (kGlyphPx / 2 + yoff + static_cast<i32>(r) * kGzCellH) * s;
      for (i32 row_bit = 0; row_bit < 8; ++row_bit) {
        const u8 bits = glyph[static_cast<usize>(row_bit)];
        if (!bits)
          continue;
        for (i32 col_bit = 0; col_bit < 8; ++col_bit) {
          if ((bits & (0x80u >> col_bit)) == 0)
            continue;
          for (i32 dy = 0; dy < s; ++dy) {
            const i32 py = gy + row_bit * s + dy;
            u8* py_ptr = dst + static_cast<usize>(py) * static_cast<usize>(w) * bpp;
            for (i32 dx = 0; dx < s; ++dx) {
              const i32 px = gx + col_bit * s + dx;
              write_pixel(py_ptr + static_cast<usize>(px) * bpp, nvn_format, cell.rgb);
            }
          }
        }
      }
    }
  }

  return {w, h};
}

void gz_watches_panel(const WatchFrame& watches, i32 scale, TextPanel& out) noexcept {
  out.clear(kGzBgRgb);
  out.scale = scale;
  out.yoff = 1;  // the text in the middle of the panel
  if (!watches.visible || watches.count == 0)
    return;
  usize row = 0;
  if (watches.show_header)
    out.put_text(0, row++, "watches", kGzTitleRgb);
  for (usize i = 0; i < watches.count && i < watches.rows.size() && row < kPanelRows; ++i) {
    const WatchRow& w = watches.rows[i];
    std::string_view label(w.label.data());
    std::array<char, kGzWatchLabelW + 1> shown{};
    usize n = 0;
    if (w.locked) {  // the padlock a space after the label, or right after one of 11, cut to fit
      const usize keep = label.size() < kGzWatchLabelW - 1 ? label.size() : kGzWatchLabelW - 1;
      for (; n < keep; ++n)
        shown[n] = label[n];
      if (keep < kGzWatchLabelW - 1)
        shown[n++] = ' ';
      shown[n++] = static_cast<char>(128);
    } else {
      for (; n < label.size() && n < kGzWatchLabelW; ++n)
        shown[n] = label[n];
    }
    out.put_text(0, row, std::string_view(shown.data(), n), kGzNormalRgb);
    out.put_text(kGzWatchLabelW + 1, row, std::string_view(w.value.data()), kGzNormalRgb);
    ++row;
  }
  out.visible = true;
}

void gz_log_panel(const LogFrame& log, i32 scale, TextPanel& out) noexcept {
  out.clear(kGzBgRgb);
  out.scale = scale;
  out.yoff = 1;
  usize cols = 0;
  for (usize i = 0; i < log.count; ++i)
    cols = std::max(cols, std::string_view(log.entries[i].text.data()).size());
  if (!log.count || !cols)
    return;
  const usize rows = std::min(log.count, kPanelRows);
  for (usize i = 0; i < rows; ++i) {  // entries[0] the newest: the bottom row
    const std::string_view text(log.entries[i].text.data());
    out.put_text(cols - text.size(), rows - 1 - i, text, kGzLogRgb);
  }
  out.visible = true;
}

void gz_splash_panel(const SplashState& splash, i32 scale, TextPanel& out) noexcept {
  out.clear(kGzBgRgb);
  out.scale = scale;
  out.yoff = 1;
  if (!splash.visible)
    return;
  constexpr u32 kGzDimRgb = 0x909090u;  // gz's dim
  const std::array<std::pair<std::string_view, u32>, 5> lines{{
      {splash.title.data(), kGzDimRgb},
      {splash.date.data(), kGzDimRgb},
      {splash.url.data(), kGzLogRgb},
      {{}, kGzLogRgb},
      {splash.prompt.data(), kGzNormalRgb},
  }};
  for (usize i = 0; i < lines.size(); ++i)
    out.put_text(0, i, lines[i].first, lines[i].second);
  out.visible = true;
}

void gz_input_panel(const InputDisplayFrame& input, i32 scale, TextPanel& out) noexcept {
  out.clear(kGzBgRgb);
  out.scale = scale;
  out.yoff = 1;
  if (!input.visible)
    return;
  constexpr usize kStickSlotW = 10;  // each stick's "xxxx yyyy" and a space
  constexpr i32 kStickMax = 32767;
  usize col = 0;
  char stick[16];
  auto put_stick = [&](i32 x, i32 y) noexcept {
    const int n = std::snprintf(stick, sizeof(stick), "%4d %4d", static_cast<int>(x * 100 / kStickMax),
                                static_cast<int>(y * 100 / kStickMax));
    out.put_text(col, 0, std::string_view(stick, n > 0 ? static_cast<usize>(n) : 0), kGzLogRgb);
    col += kStickSlotW;
  };
  if (input.show_lstick)
    put_stick(input.lx, input.ly);
  if (input.show_rstick)
    put_stick(input.rx, input.ry);
  if (input.show_buttons) {
    static constexpr std::array<std::pair<u8, std::string_view>, 16> kSlots = {{
        {platform::btn_idx::A, "A"},       {platform::btn_idx::B, "B"},         {platform::btn_idx::X, "X"},
        {platform::btn_idx::Y, "Y"},       {platform::btn_idx::L, "L"},         {platform::btn_idx::R, "R"},
        {platform::btn_idx::ZL, "ZL"},     {platform::btn_idx::ZR, "ZR"},       {platform::btn_idx::Plus, "+"},
        {platform::btn_idx::Minus, "-"},   {platform::btn_idx::L3, "L3"},       {platform::btn_idx::R3, "R3"},
        {platform::btn_idx::DUp, "\x07"},  {platform::btn_idx::DDown, "\x08"},  {platform::btn_idx::DLeft, "\x0C"},
        {platform::btn_idx::DRight, "\x0B"},
    }};
    for (const auto& [bit, name] : kSlots) {
      if (input.buttons >> bit & 1u)
        out.put_text(col, 0, name, kGzNormalRgb);
      col += name.size() + 1;
    }
  }
  if (!col)
    return;
  out.put_text(col - 1, 0, "\x7F", kGzNormalRgb);  // a filler at the end: the panel keeps one width
  out.visible = true;
}

void fill_pixels(u8* dst, i32 count, int nvn_format, u32 rgb) noexcept {
  const usize bpp = nvn_format_bpp(nvn_format);
  for (i32 i = 0; i < count; ++i)
    write_pixel(dst + static_cast<usize>(i) * bpp, nvn_format, rgb);
}

i32 gz_auto_scale(i32 height) noexcept {
  const i32 s = height / 360;
  return s < 1 ? 1 : s > 3 ? 3 : s;
}

PanelPos gz_place(PanelCorner corner, i32 x_permille, i32 y_permille, i32 w, i32 h, i32 area_w, i32 area_h,
                  i32 margin) noexcept {
  PanelPos p{margin, margin};
  switch (corner) {
    case PanelCorner::TopRight:
      p.x = area_w - w - margin;
      break;
    case PanelCorner::BottomLeft:
      p.y = area_h - h - margin;
      break;
    case PanelCorner::BottomRight:
      p.x = area_w - w - margin;
      p.y = area_h - h - margin;
      break;
    case PanelCorner::TopCentre:
      p.x = (area_w - w) / 2;
      break;
    case PanelCorner::BottomCentre:
      p.x = (area_w - w) / 2;
      p.y = area_h - h - margin;
      break;
    case PanelCorner::Custom:
      p.x = std::max(margin, std::min(area_w * x_permille / 1000, area_w - w - margin));
      p.y = std::max(margin, std::min(area_h * y_permille / 1000, area_h - h - margin));
      break;
    default:
      break;
  }
  return p;
}

namespace {

constexpr usize kMaxLogNotices = 4;
constexpr u16 kNoticeTotalFrames = 120;  // 60 solid + 60 fade
constexpr usize kNoticeCols = 48;        // gz's log line

constinit std::array<LogNoticeEntry, kMaxLogNotices> g_notices{};
constinit bool g_any_notice_posted = false;
constinit NoticeTranslator g_notice_tr{};
constinit u32 g_notice_count = 0;
constinit std::atomic<i32> g_menu_rows_fit{0};
// panel_drawn_at's x and y, each plus one (0: not drawn there).
constinit std::array<std::atomic<i32>, 4> g_panel_drawn_at{};
constinit std::atomic<bool> g_drawn_on_screen{false};

}  // namespace

void set_notice_translator(NoticeTranslator t) noexcept { g_notice_tr = t; }

void post_notice(std::string_view msg, u32 rgb) noexcept {
  if (msg.empty())
    return;
  const std::string_view english = msg;
  if (g_notice_tr.text)
    msg = g_notice_tr.text(msg);
  for (usize i = kMaxLogNotices - 1; i > 0; --i)
    g_notices[i] = g_notices[i - 1];
  g_notices[0] = LogNoticeEntry{.rgb = rgb, .max_frames = kNoticeTotalFrames};
  copy_to_array(g_notices[0].text, sv_slice(msg, 0, kNoticeCols));
  g_any_notice_posted = true;
  ++g_notice_count;
  platform::log_printf("notice: %.*s", static_cast<int>(english.size()), english.data());
}

void post_noticef(const char* fmt, ...) noexcept {
  if (!fmt)
    return;
  const char* shown = g_notice_tr.fmt ? g_notice_tr.fmt(fmt).data() : fmt;
  char buf[96]{};
  va_list va;
  va_start(va, fmt);
  const int n = std::vsnprintf(buf, sizeof(buf), shown, va);
  va_end(va);
  if (n > 0) {
    const usize len = static_cast<usize>(n) < sizeof(buf) - 1 ? static_cast<usize>(n) : sizeof(buf) - 1;
    post_notice({buf, len});
  }
}

void tick_notices(LogFrame& out) noexcept {
  out.count = 0;
  for (usize i = 0; i < kMaxLogNotices; ++i) {
    auto& e = g_notices[i];
    if (e.text[0] == '\0')
      continue;
    if (++e.age_frames > e.max_frames) {
      e.text[0] = '\0';
      continue;
    }
    if (out.count < out.entries.size())
      out.entries[out.count++] = e;
  }
}

bool has_active_notices() noexcept { return g_any_notice_posted; }

u32 notice_count() noexcept { return g_notice_count; }

i32 menu_rows_fit() noexcept { return g_menu_rows_fit.load(std::memory_order_relaxed); }

bool drawn_on_screen() noexcept { return g_drawn_on_screen.load(std::memory_order_relaxed); }

void set_drawn_on_screen() noexcept { g_drawn_on_screen.store(true, std::memory_order_relaxed); }

void set_menu_rows_fit(i32 rows) noexcept { g_menu_rows_fit.store(rows, std::memory_order_relaxed); }

PanelPlace panel_drawn_at(MovedPanel panel) noexcept {
  const usize i = static_cast<usize>(panel) * 2;
  return {g_panel_drawn_at[i].load(std::memory_order_relaxed) - 1,
          g_panel_drawn_at[i + 1].load(std::memory_order_relaxed) - 1};
}

void set_panel_drawn_at(MovedPanel panel, i32 x, i32 y) noexcept {
  const usize i = static_cast<usize>(panel) * 2;
  g_panel_drawn_at[i].store(x + 1, std::memory_order_relaxed);
  g_panel_drawn_at[i + 1].store(y + 1, std::memory_order_relaxed);
}

void reset_panel_drawn_at(MovedPanel panel) noexcept { set_panel_drawn_at(panel, -1, -1); }

}  // namespace gz::render
