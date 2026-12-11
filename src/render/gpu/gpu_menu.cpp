#include "render/gpu/gpu_context.hpp"

#include <algorithm>
#include <string_view>

#include "core/string.hpp"
#include "platform/time.hpp"
#include "render/gpu/ui_text.hpp"

namespace gz::render::gpu {

using namespace gz::render::theme;  // the UI palette (this file only)

namespace {

struct CursorAnim {
  bool on = false;
  i32 item_id = -1;
  f32 x0 = 0.0f, y0 = 0.0f, x1 = 0.0f, y1 = 0.0f;
  u64 since = 0;
};

// The menu's motion (gz's): the box grows or shrinks to a new size from where it is, and on
// another menu the old one fades out quickly as the new one fades in with a small slide from where
// it came (from the right going deeper, from the left going back).
constexpr f32 kSizeMs = 180.0f;
constexpr f32 kInMs = 170.0f;
constexpr f32 kOutMs = 90.0f;
constexpr f32 kSlideFp = 8.0f;
constexpr f32 kGoneMs = 100.0f;  // not drawn this long: the menu was closed, and opens where it is

struct Motion {
  u64 drawn = 0;  // when the menu was last drawn
  f32 w = 0.0f, h = 0.0f;
  f32 from_w = 0.0f, from_h = 0.0f, to_w = 0.0f, to_h = 0.0f;
  u64 size_start = 0;
  i8 dir = 0;  // the change: 1 deeper, -1 back, 0 sideways
  u64 change_start = 0;
  bool changing = false;
};

constinit CursorAnim g_cursor_now{};
constinit CursorAnim g_cursor_was{};
constinit u64 g_cursor_seen = 0;
constinit Motion g_motion{};
constinit TextPanel g_last_panel{};  // the menu as last drawn
constinit TextPanel g_old_panel{};   // the one fading out

// Master PaOptionBtnL_00 cursor: crisp white outline + blue-white outer halo + breathing loop.
void draw_cursor_frame(f32 x0, f32 y0, f32 x1, f32 y1, f32 fp_px, f32 thin, f32 glow_thin,
                       f32 alpha, f32 glow) noexcept {
  if (alpha <= 0.005f || x1 <= x0 || y1 <= y0)
    return;
  const f32 line = 1.6f * fp_px * (1.0f - thin);
  const f32 half = line * 0.5f;
  const f32 ox0 = x0 - half, oy0 = y0 - half, ox1 = x1 + half, oy1 = y1 + half;

  // Soft blue-white cursor halo (OptionBtnThinCursorGlow_00 style).
  const f32 gpx = 3.5f * fp_px * (1.0f - glow_thin);
  if (glow > 0.01f && gpx > 0.5f) {
    const GpuColor gcol{0.80f, 0.87f, 1.0f, 0.16f * glow * alpha};
    const GpuColor gzero{0.80f, 0.87f, 1.0f, 0.0f};
    // Subtle inner tint + 4-sided outer halo gradients.
    push_rect(ox0, oy0, ox1 - ox0, oy1 - oy0, GpuColor{0.80f, 0.87f, 1.0f, 0.09f * glow * alpha});
    const GpuColor top_c[4] = {gzero, gzero, gcol, gcol};
    const GpuColor bot_c[4] = {gcol, gcol, gzero, gzero};
    const GpuColor left_c[4] = {gzero, gcol, gzero, gcol};
    const GpuColor right_c[4] = {gcol, gzero, gcol, gzero};
    push_rect_corners(ox0, oy0 - gpx, ox1 - ox0, gpx, top_c);
    push_rect_corners(ox0, oy1, ox1 - ox0, gpx, bot_c);
    push_rect_corners(ox0 - gpx, oy0, gpx, oy1 - oy0, left_c);
    push_rect_corners(ox1, oy0, gpx, oy1 - oy0, right_c);
  }

  // Crisp 1.6fp white outline frame (OptionBtnThinCursorLine_00 style).
  if (line >= 0.5f) {
    const GpuColor lcol{1.0f, 1.0f, 1.0f, 0.94f * alpha};
    push_rect(ox0, oy0, ox1 - ox0, line, lcol);
    push_rect(ox0, oy1 - line, ox1 - ox0, line, lcol);
    push_rect(ox0, oy0 + line, line, (oy1 - oy0) - line * 2.0f, lcol);
    push_rect(ox1 - line, oy0 + line, line, (oy1 - oy0) - line * 2.0f, lcol);
  }
}

// The game's ornament line (SystemLine_00), as its info boxes have under their title, from x0 to
// x1 with its line at y, 9 font pixels high: its picture's curl at each end facing out (the left
// part of it, mirrored for the right) and its line stretched between. Without the picture, a thin
// rule.
void draw_ornament_line(f32 x0, f32 x1, f32 cy, f32 fp_px, f32 alpha) noexcept {
  constexpr f32 kLineCap = 0.6f;  // the picture's part holding the curl and where the line tapers in
  constexpr f32 kLineAt = 0.62f;  // the line, this far down it
  const f32 h = 9.0f * fp_px;
  const f32 cap = 240.0f * kLineCap * h / 43.0f;
  const f32 top = cy - kLineAt * h;
  const GpuColor colour = rgb_to_gpu(kDimRgb, alpha);
  if (game_pic_ready(GamePic::Line) && 2.0f * cap <= x1 - x0) {
    const f32 left[4] = {0.0f, 0.0f, kLineCap, 1.0f};
    const f32 line[4] = {0.75f, 0.0f, 0.9f, 1.0f};
    const f32 right[4] = {kLineCap, 0.0f, 0.0f, 1.0f};
    push_game_pic(GamePic::Line, x0, top, cap, h, left, colour);
    push_game_pic(GamePic::Line, x0 + cap, top, x1 - x0 - 2.0f * cap, h, line, colour);
    push_game_pic(GamePic::Line, x1 - cap, top, cap, h, right, colour);
    return;
  }
  const f32 thick = fp_px * 0.5f < 1.0f ? 1.0f : static_cast<f32>(static_cast<i32>(fp_px * 0.5f + 0.5f));
  push_rect(x0, cy - thick / 2.0f, x1 - x0, thick, rgb_to_gpu(kDimRgb, 0.6f * alpha));
}

// One of the game's pictures (tw x th texels) stretched down a w x h box with its ends kept (its first
// and last `cap` texels, scaled as its width is); tinted by `colour`, or with `map` its black and
// white mapped to map[0] and map[1] (at colour's alpha), as the game's materials do.
void picture_bar_down(GamePic pic, f32 tw, f32 th, f32 x, f32 y, f32 w, f32 h, f32 cap, GpuColor colour,
                      const GpuColor* map) noexcept {
  if (tw <= 0.0f || w <= 0.0f || h <= 0.0f)
    return;
  f32 end = cap * w / tw;  // an end on screen
  if (2.0f * end > h)
    end = h / 2.0f;
  const f32 c = cap / th;  // an end in the picture
  const f32 at[4] = {0.0f, end, h - end, h}, st[4] = {0.0f, c, 1.0f - c, 1.0f};
  for (int k = 0; k < 3; ++k) {
    const f32 crop[4] = {0.0f, st[k], 1.0f, st[k + 1]};
    if (map)
      push_game_pic_mapped(pic, x, y + at[k], w, at[k + 1] - at[k], crop, map[0], map[1], colour.a);
    else
      push_game_pic(pic, x, y + at[k], w, at[k + 1] - at[k], crop, colour);
  }
}

// The game's scroll bar (ScrollBarBase_00, ScrollBar_00) over the track: the track a shade lighter
// than the box, the thumb for `visible` of `total` rows from `top` in the menu's gold, the
// picture's grain kept as darker and lighter gold. Without the pictures, plain bars.
void draw_scrollbar(f32 x, f32 y, f32 track_h, i32 top, i32 visible, i32 total, f32 fp_px,
                    f32 alpha) noexcept {
  if (track_h <= 4.0f)
    return;
  if (game_pic_ready(GamePic::ScrollBase) && game_pic_ready(GamePic::ScrollBar)) {
    constexpr f32 kScrollW = 4.5f, kThumbW = 0.55f;
    const f32 bw = kScrollW * fp_px;
    picture_bar_down(GamePic::ScrollBase, 32.0f, 312.0f, x, y, bw, track_h, 26.0f,
                     rgb_to_gpu(kFaintRgb, 0.7f * alpha), nullptr);
    const f32 tw = bw * kThumbW, inset = (bw - tw) / 2.0f;  // the thumb runs inside the track
    const f32 run = track_h - 2.0f * inset;
    const f32 share = total > visible && visible > 0 ? static_cast<f32>(visible) / static_cast<f32>(total) : 1.0f;
    const f32 th = run * share > 3.0f * tw ? run * share : 3.0f * tw;
    const i32 last = total - visible;
    const f32 ty = y + inset + (run - th) * (last > 0 ? static_cast<f32>(top) / static_cast<f32>(last) : 0.0f);
    static constexpr GpuColor kGold[2] = {{0.62f, 0.48f, 0.22f, 0.0f}, {1.0f, 0.93f, 0.70f, 1.0f}};
    picture_bar_down(GamePic::ScrollBar, 22.0f, 136.0f, x + inset, ty, tw, th, 12.0f,
                     GpuColor{1.0f, 1.0f, 1.0f, alpha}, kGold);
    return;
  }
  const f32 track_w = 4.5f * fp_px;
  const f32 thumb_w = track_w * 0.55f;
  const f32 thumb_x = x + (track_w - thumb_w) * 0.5f;
  push_rect(x, y, track_w, track_h, rgb_to_gpu(kFaintRgb, 0.70f * alpha));

  f32 frac_h = 1.0f;
  f32 frac_y = 0.0f;
  if (total > visible && visible > 0) {
    frac_h = static_cast<f32>(visible) / static_cast<f32>(total);
    frac_y = static_cast<f32>(top) / static_cast<f32>(total);
  }
  const f32 pad = fp_px;
  const f32 inner_h = track_h - pad * 2.0f;
  const f32 min_thumb = 6.0f * fp_px;
  f32 thumb_h = inner_h * frac_h;
  if (thumb_h < min_thumb) thumb_h = min_thumb;
  if (thumb_h > inner_h) thumb_h = inner_h;
  const f32 denom = (1.0f - frac_h) > 0.0001f ? (1.0f - frac_h) : 1.0f;
  const f32 thumb_y = y + pad + (inner_h - thumb_h) * std::clamp(frac_y / denom, 0.0f, 1.0f);
  // Master gold gradient: {0.62, 0.48, 0.22} -> {1.0, 0.93, 0.70}.
  const GpuColor g_top{1.0f, 0.93f, 0.70f, 0.92f * alpha};
  const GpuColor g_bot{0.62f, 0.48f, 0.22f, 0.92f * alpha};
  const GpuColor tc[4] = {g_top, g_top, g_bot, g_bot};
  push_rect_corners(thumb_x, thumb_y, thumb_w, thumb_h, tc);
}

// Wraps hint text into up to 4 lines of width <= max_w, returning line count.
int wrap_and_draw_hint(f32 x, f32 y, f32 max_w, f32 line_h, std::string_view text, i32 px_h,
                       f32 alpha, bool draw) noexcept {
  if (text.empty())
    return 0;
  const GpuColor dim_col = rgb_to_gpu(kDimRgb, alpha);
  const GpuColor btn_col = rgb_to_gpu(kNormalRgb, alpha);
  int lines = 0;
  usize pos = 0;
  while (pos < text.size() && lines < 4) {
    while (pos < text.size() && text[pos] == ' ')
      ++pos;
    if (pos >= text.size())
      break;
    usize end = pos;
    usize last_good = pos;
    while (end < text.size()) {
      usize next = end;
      while (next < text.size() && text[next] != ' ')
        ++next;
      const std::string_view cand = sv_slice(text, pos, next - pos);
      const f32 cw = draw_or_measure_rich_text(0.0f, 0.0f, cand, FontFace::Regular, px_h, dim_col,
                                               btn_col, false);
      if (cw > max_w && last_good > pos)
        break;
      last_good = next;
      end = next;
      while (end < text.size() && text[end] == ' ')
        ++end;
    }
    if (last_good == pos) {
      while (last_good < text.size() && text[last_good] != ' ')
        ++last_good;
    }
    const std::string_view ln = sv_slice(text, pos, last_good - pos);
    if (draw) {
      (void)draw_or_measure_rich_text(x, y + static_cast<f32>(lines) * line_h, ln,
                                      FontFace::Regular, px_h, dim_col, btn_col, true);
    }
    ++lines;
    pos = last_good;
  }
  return lines;
}

// A row's value and what follows its chevrons (kValueAfter: a number's "/ max").
struct ValueParts {
  std::string_view shown, after;
};
ValueParts value_parts(std::string_view v) noexcept {
  const usize k = v.find(kValueAfter);
  if (k == std::string_view::npos)
    return {v, {}};
  return {sv_slice(v, 0, k), sv_slice(v, k + 1)};
}

f32 value_width(std::string_view v, FontFace face, i32 px) noexcept {
  const ValueParts p = value_parts(v);
  f32 w = measure_text(p.shown, face, px);
  if (!p.after.empty())
    w += measure_text(" ", face, px) + measure_text(p.after, face, px);
  return w;
}

// A number as gz's columns have them: digits, with . , - + : % / x.
bool numeric_word(std::string_view w) noexcept {
  bool digit = false;
  for (const char c : w) {
    if (c >= '0' && c <= '9')
      digit = true;
    else if (c != '.' && c != ',' && c != '-' && c != '+' && c != ':' && c != '%' && c != '/' && c != 'x')
      return false;
  }
  return digit;
}

// A line laid out on gz's cells: each run of text (up to two spaces) starts at its cell, its words a
// space apart, and a number that padding puts in a column ends at its cell (gz's right-aligned
// columns: x, y and z one width each). Returns its width; with `at`, the x of its character `at`
// goes to `at_x`.
f32 draw_or_measure_cells(f32 x, f32 y, std::string_view s, FontFace face, i32 px, GpuColor col,
                          bool draw, usize at = std::string_view::npos, f32* at_x = nullptr) noexcept {
  const f32 cw = text_cell_w(px);
  const f32 sp = measure_text(" ", face, px);
  f32 end = x;
  if (at_x)
    *at_x = x + static_cast<f32>(at) * cw;  // in the padding: its cell
  usize c = 0;
  while (c < s.size()) {
    if (s[c] == ' ') {
      ++c;
      continue;
    }
    usize run = c;
    while (run < s.size() && !(s[run] == ' ' && (run + 1 >= s.size() || s[run + 1] == ' ')))
      ++run;
    const bool padded = c >= 2 && s[c - 1] == ' ' && s[c - 2] == ' ';
    f32 pen = x + static_cast<f32>(c) * cw;
    for (usize w = c; w < run;) {
      usize we = w;
      while (we < run && s[we] != ' ')
        ++we;
      const std::string_view word = sv_slice(s, w, we - w);
      const f32 ww = measure_text(word, face, px);
      f32 wx = w == c ? pen : pen + sp;
      if (w == c && padded && numeric_word(word))
        wx = x + static_cast<f32>(we) * cw - ww;
      if (at_x && at >= w && at <= we)
        *at_x = wx + measure_text(sv_slice(s, w, at - w), face, px);
      else if (at_x && w > c && at == w - 1)  // the space before a word
        *at_x = pen;
      if (draw)
        push_text(wx, y, word, face, px, col);
      pen = wx + ww;
      w = we < run ? we + 1 : we;
    }
    end = pen > end ? pen : end;
    c = run;
  }
  return end - x;
}

bool hex_word(std::string_view w) noexcept {
  for (const char q : w)
    if (!((q >= '0' && q <= '9') || (q >= 'a' && q <= 'f') || (q >= 'A' && q <= 'F') || q == 'x'))
      return false;
  return !w.empty();
}

// A grid row (gz's: the memory viewer, the watches' rows, the keyboard) on its cells: hex words a
// character a cell, a "< type >" switch with its chevrons at their cells and the type centred
// between, other words from their cell with the words after them flowing, unless a number or hex
// follows. Returns its width; with `at`, the x of its character `at` goes to `at_x`.
f32 draw_or_measure_grid(f32 x, f32 y, std::string_view s, FontFace face, i32 px, GpuColor col, bool draw,
                         usize at = std::string_view::npos, f32* at_x = nullptr) noexcept {
  const f32 cw = text_cell_w(px);
  const f32 sp = measure_text(" ", face, px);
  auto cell = [&](usize i) noexcept { return x + static_cast<f32>(i) * cw; };
  f32 end = x;
  if (at_x)
    *at_x = cell(at);
  usize c = 0;
  while (c < s.size()) {
    if (s[c] == ' ') {
      ++c;
      continue;
    }
    if (s[c] == '<') {  // "< type >": the chevrons at their cells, the type centred between
      usize close = c + 1;
      while (close < s.size() && close - c <= 8 && s[close] != '>')
        ++close;
      if (close < s.size() && s[close] == '>') {
        usize ts = c + 1, te = close;
        while (ts < te && s[ts] == ' ')
          ++ts;
        while (te > ts && s[te - 1] == ' ')
          --te;
        if (ts < te) {
          const f32 lw = measure_text("<", face, px);
          const std::string_view type = sv_slice(s, ts, te - ts);
          const f32 tw = measure_text(type, face, px);
          const f32 tx = cell(c) + lw + (cell(close) - (cell(c) + lw) - tw) * 0.5f;
          if (draw) {
            push_text(cell(c), y, "<", face, px, col);
            push_text(tx, y, type, face, px, col);
            push_text(cell(close), y, ">", face, px, col);
          }
          if (at_x && at > ts && at < te)
            *at_x = tx + measure_text(sv_slice(s, ts, at - ts), face, px);
          else if (at_x && at == ts)
            *at_x = tx;
          const f32 e = cell(close) + measure_text(">", face, px);
          end = e > end ? e : end;
          c = close + 1;
          continue;
        }
      }
    }
    usize we = c;
    while (we < s.size() && s[we] != ' ')
      ++we;
    const std::string_view word = sv_slice(s, c, we - c);
    if (is_text_icon(static_cast<u8>(word[0]))) {  // gz's icon: at its cell
      if (draw)
        push_text(cell(c), y, word, face, px, col);
      const f32 e = cell(c) + measure_text(word, face, px);
      end = e > end ? e : end;
      c = we;
      continue;
    }
    if (hex_word(word)) {  // a character a cell, centred in it
      for (usize i = c; i < we; ++i) {
        const std::string_view ch = sv_slice(s, i, 1);
        const f32 adv = measure_text(ch, face, px);
        if (draw)
          push_text(cell(i) + (cw - adv) * 0.5f, y, ch, face, px, col);
      }
      end = cell(we) > end ? cell(we) : end;
      c = we;
      continue;
    }
    // a phrase: from its cell, its words a space apart while they're words
    f32 pen = cell(c);
    usize w = c;
    for (;;) {
      const std::string_view wd = sv_slice(s, w, we - w);
      if (at_x && at >= w && at <= we)
        *at_x = pen + measure_text(sv_slice(s, w, at - w), face, px);
      if (draw)
        push_text(pen, y, wd, face, px, col);
      pen += measure_text(wd, face, px);
      if (we + 1 >= s.size() || s[we] != ' ' || s[we + 1] == ' ' || s[we + 1] == '<' || s[we + 1] == '>')
        break;
      usize nwe = we + 1;
      while (nwe < s.size() && s[nwe] != ' ')
        ++nwe;
      const std::string_view next = sv_slice(s, we + 1, nwe - we - 1);
      if (hex_word(next) || numeric_word(next) || (we - w == 1 && next.size() == 1) ||
          is_text_icon(static_cast<u8>(next[0])))
        break;
      pen += sp;
      w = we + 1;
      we = nwe;
    }
    end = pen > end ? pen : end;
    c = we;
  }
  return end - x;
}

bool has_cells(std::string_view s) noexcept { return s.find("  ") != std::string_view::npos; }

// Scaled pixel sizes, row heights and paddings for one panel (all derived from fp_px).
struct MenuMetrics {
  f32 fp_px;
  i32 title_px, item_px, heading_px, line_px;
  f32 title_row_h, title_gap_h, item_row_h, heading_row_h, line_row_h, gap_row_h, hint_row_h,
      guide_row_h;
  f32 box_pad_x, box_pad_y, scroll_gutter, indent_step, check_size, check_shift, select_over;
  f32 icon_col_w;

  f32 row_height_for(RowKind kind) const noexcept {
    if (kind == RowKind::Gap) return gap_row_h;
    if (kind == RowKind::Heading) return heading_row_h;
    if (kind == RowKind::Line || kind == RowKind::Normal) return line_row_h;
    return item_row_h;
  }
};

// Result of measuring the panel contents.
struct MenuLayout {
  f32 inner_w;
  f32 value_right;  // the values' column: their right end, from the content's left (0: none)
  f32 list_h;
  usize list_rows;
  int hint_lines;
  f32 target_w, target_h;
};

// Shared per-frame state for drawing list rows.
struct RowCtx {
  const MenuMetrics& m;
  f32 content_alpha;
  f32 list_x, val_right, content_right;
  f32 value_right;  // the values' column's right end
  u64 now;
  bool drew_cursor;
};

MenuMetrics make_menu_metrics(const TextPanel& panel, f32 fp_px) noexcept {
  MenuMetrics m{};
  m.fp_px = fp_px;
  m.title_px = static_cast<i32>(11.0f * fp_px + 0.5f);
  m.item_px = static_cast<i32>(9.0f * fp_px + 0.5f);
  m.heading_px = static_cast<i32>(8.0f * fp_px + 0.5f);
  m.line_px = static_cast<i32>(8.5f * fp_px + 0.5f);

  m.title_row_h = 15.0f * fp_px;
  m.title_gap_h = 11.0f * fp_px;
  m.item_row_h = 13.0f * fp_px;
  m.heading_row_h = 13.0f * fp_px;
  m.line_row_h = 11.0f * fp_px;
  m.gap_row_h = 7.0f * fp_px;
  m.hint_row_h = 11.0f * fp_px;
  m.guide_row_h = 12.0f * fp_px;

  m.box_pad_x = 14.0f * fp_px;
  m.box_pad_y = 12.0f * fp_px;
  m.scroll_gutter = 16.0f * fp_px;  // gz's column of the scroll marks and a blank one: items, the hint
                                     // and the controls start at its third cell
  m.indent_step = 10.0f * fp_px;
  m.check_size = 8.2f * fp_px;
  bool any_check = panel.has_any_check;
  for (usize r = 2; r < panel.rows && r < kPanelRows && !any_check; ++r)
    any_check = panel.row_meta[r].kind == RowKind::ToggleOn || panel.row_meta[r].kind == RowKind::ToggleOff;
  m.check_shift = any_check ? (m.check_size + 5.0f * fp_px) : 0.0f;
  m.select_over = 4.5f * fp_px;

  bool any_icon = false;
  for (usize r = 2; r < panel.rows && r < kPanelRows; ++r) {
    if (panel.row_meta[r].icon != GamePic::None || panel.row_meta[r].gfx_icon != 0) {
      any_icon = true;
      break;
    }
  }
  m.icon_col_w = any_icon ? (12.5f * fp_px) : 0.0f;
  return m;
}

// Measures content width/height and the target box size.
MenuLayout measure_menu(const TextPanel& panel, const MenuMetrics& m, i32 tex_w) noexcept {
  const f32 fp_px = m.fp_px;
  // Compute stable content width from widest_label, widest_value, crumb, and controls.
  // As wide as its widest label and value (master's: no wider than what's in it).
  f32 label_col_w = 0.0f;
  const std::string_view wlbl(panel.widest_label.data());
  if (!wlbl.empty()) {
    const f32 w = measure_text(wlbl, FontFace::Bold, m.item_px) + m.check_shift + m.icon_col_w;
    if (w > label_col_w) label_col_w = w;
  }
  f32 val_col_w = 0.0f;
  f32 value_label_w = 0.0f;  // the labels of the rows with a value
  const std::string_view wval(panel.widest_value.data());
  if (!wval.empty()) {
    val_col_w = value_width(wval, FontFace::Bold, m.item_px) + 22.0f * fp_px;
  }
  for (usize r = 2; r < panel.rows && r < kPanelRows; ++r) {
    const auto& rm = panel.row_meta[r];
    if (rm.label[0] == '\0')
      continue;
    const std::string_view lbl(rm.label.data());
    const f32 lw = (rm.grid       ? draw_or_measure_grid(0.0f, 0.0f, lbl, FontFace::Bold, m.item_px, {}, false)
                    : has_cells(lbl) ? draw_or_measure_cells(0.0f, 0.0f, lbl, FontFace::Bold, m.item_px, {}, false)
                                     : measure_text(lbl, FontFace::Bold, m.item_px)) +
                   m.check_shift + m.icon_col_w + static_cast<f32>(rm.indent) * m.indent_step;
    if (lw > label_col_w) label_col_w = lw;
    if (rm.value[0] != '\0' && rm.kind != RowKind::Submenu) {
      const f32 vw = value_width(rm.value.data(), FontFace::Bold, m.item_px) + 22.0f * fp_px;
      if (vw > val_col_w) val_col_w = vw;
      if (lw > value_label_w) value_label_w = lw;
    }
  }

  f32 inner_w = m.scroll_gutter + label_col_w + (val_col_w > 0.0f ? (14.0f * fp_px + val_col_w) : 14.0f * fp_px);
  // master's value column: after the longest label of a row with a value and a gap, whatever else
  // widens the box
  f32 value_right = val_col_w > 0.0f ? m.scroll_gutter + value_label_w + 14.0f * fp_px + val_col_w : 0.0f;
  // at least 0.7 of gz's width, which holds its longest hint in the rows the menu keeps for it (the
  // game's type is narrower than gz's cells)
  if (panel.is_menu && panel.cols > 2) {
    const f32 least = (0.7f * static_cast<f32>(panel.cols - 2) + 2.0f) * 8.0f * fp_px;
    if (least > inner_w)
      inner_w = least;
  }
  const std::string_view crumb(panel.crumb.data());
  for (usize pos = 0; pos < crumb.size();) {
    const usize nl = crumb.find('\n', pos);
    const std::string_view line = sv_slice(crumb, pos, nl == std::string_view::npos ? crumb.size() - pos : nl - pos);
    const f32 cw = measure_text(line, FontFace::Bold, m.title_px) + 12.0f * fp_px;
    if (cw > inner_w && cw <= static_cast<f32>(tex_w) * 0.55f)
      inner_w = cw;
    if (nl == std::string_view::npos)
      break;
    pos = nl + 1;
  }
  if (panel.show_controls) {
    const f32 ctrl_w =
        m.scroll_gutter + draw_or_measure_controls(0.0f, 0.0f, m.line_px, panel, false) + 8.0f * fp_px;
    if (ctrl_w > inner_w)
      inner_w = ctrl_w;
  }
  const f32 max_inner_w = static_cast<f32>(tex_w) * 0.72f;
  if (inner_w > max_inner_w)
    inner_w = max_inner_w;

  // Measure list height from per-kind row heights.
  f32 list_h = 0.0f;
  usize list_rows = 0;
  if (!panel.edit_alone) {
    for (usize r = 2; r < panel.rows && r < kPanelRows; ++r) {
      list_h += m.row_height_for(panel.row_meta[r].kind);
      ++list_rows;
    }
  }

  const std::string_view hint(panel.hint.data());
  const std::string_view whint(panel.widest_hint.data());
  int hint_lines = 0;
  if (panel.has_any_hint) {
    // The rows the menu keeps for its longest hint (so the panel keeps one size), or as many as
    // the one shown needs here.
    const int wl = panel.hint_rows > 0 ? static_cast<int>(panel.hint_rows)
                                       : wrap_and_draw_hint(0.0f, 0.0f, inner_w - m.scroll_gutter, m.hint_row_h,
                                                            !whint.empty() ? whint : hint,
                                                            m.line_px, 1.0f, false);
    const int cl =
        wrap_and_draw_hint(0.0f, 0.0f, inner_w - m.scroll_gutter, m.hint_row_h, hint, m.line_px, 1.0f, false);
    hint_lines = wl > cl ? wl : cl;
    if (hint_lines < 1) hint_lines = 1;
    if (hint_lines > 4) hint_lines = 4;
  }
  const f32 hint_h = hint_lines > 0 ? (m.gap_row_h + static_cast<f32>(hint_lines) * m.hint_row_h) : 0.0f;
  const f32 ctrl_h = panel.show_controls ? (m.gap_row_h + m.guide_row_h) : 0.0f;

  MenuLayout lo{};
  lo.inner_w = inner_w;
  lo.value_right = value_right < inner_w ? value_right : inner_w;
  lo.list_h = list_h;
  lo.list_rows = list_rows;
  lo.hint_lines = hint_lines;
  lo.target_w = inner_w + m.box_pad_x * 2.0f + m.select_over;
  const f32 title_h = m.title_row_h * static_cast<f32>(panel.title_rows > 1 ? panel.title_rows : 1);
  lo.target_h = m.box_pad_y * 2.0f + title_h + m.title_gap_h + list_h + hint_h + ctrl_h;
  return lo;
}

// The strong ease-out, cubic-bezier(0.23, 1, 0.32, 1), at t (0..1).
f32 ease_out(f32 t) noexcept {
  if (t <= 0.0f)
    return 0.0f;
  if (t >= 1.0f)
    return 1.0f;
  constexpr f32 x1 = 0.23f, y1 = 1.0f, x2 = 0.32f, y2 = 1.0f;
  f32 u = t;  // the curve's parameter whose x is t: Newton's method, from t
  for (int i = 0; i < 6; ++i) {
    const f32 v = 1.0f - u;
    const f32 x = 3.0f * v * v * u * x1 + 3.0f * v * u * u * x2 + u * u * u - t;
    const f32 dx = 3.0f * v * v * x1 + 6.0f * v * u * (x2 - x1) + 3.0f * u * u * (1.0f - x2);
    if (dx > -1e-5f && dx < 1e-5f)
      break;
    u = std::clamp(u - x / dx, 0.0f, 1.0f);
  }
  const f32 v = 1.0f - u;
  return 3.0f * v * v * u * y1 + 3.0f * v * u * u * y2 + u * u * u;
}

// How deep the menu is: its breadcrumb's " >".
int depth_of(const TextPanel& panel) noexcept {
  const std::string_view crumb(panel.crumb.data());
  int n = 0;
  for (usize c = 1; c < crumb.size(); ++c)
    n += crumb[c] == '>' && crumb[c - 1] == ' ';
  return n;
}

bool same_menu(const TextPanel& a, const TextPanel& b) noexcept {
  return a.page_id == b.page_id && std::string_view(a.crumb.data()) == std::string_view(b.crumb.data());
}

// The box's size this frame for a menu whose box is w x h: what it was, moving towards that; and
// another menu than the last: the last one starts fading out.
void menu_box_size(const TextPanel& panel, f32 w, f32 h, u64 now, f32& bw, f32& bh) noexcept {
  const bool fresh = !g_motion.drawn || ticks_to_ms(now - g_motion.drawn) > kGoneMs;
  if (fresh) {
    g_motion.w = g_motion.from_w = g_motion.to_w = w;
    g_motion.h = g_motion.from_h = g_motion.to_h = h;
    g_motion.changing = false;
  } else {
    if (w != g_motion.to_w || h != g_motion.to_h) {  // a new size: from where the box is now
      g_motion.from_w = g_motion.w;
      g_motion.from_h = g_motion.h;
      g_motion.to_w = w;
      g_motion.to_h = h;
      g_motion.size_start = now;
    }
    const f32 e = ease_out(ticks_to_ms(now - g_motion.size_start) / kSizeMs);
    g_motion.w = g_motion.from_w + (g_motion.to_w - g_motion.from_w) * e;
    g_motion.h = g_motion.from_h + (g_motion.to_h - g_motion.from_h) * e;
    if (!same_menu(panel, g_last_panel)) {  // another menu: the last one fades out
      g_cursor_was.on = false;
      const int a = depth_of(panel), b = depth_of(g_last_panel);
      g_motion.dir = static_cast<i8>(a > b ? 1 : a < b ? -1 : 0);
      g_old_panel = g_last_panel;
      g_motion.change_start = now;
      g_motion.changing = true;
    }
  }
  bw = g_motion.w;
  bh = g_motion.h;
}

// Breadcrumb title with SDF > chevrons: one row per line of the crumb (a line broken after " >"
// ends in a chevron), the menu's own name last, in bold.
void draw_breadcrumb(const TextPanel& panel, const MenuMetrics& m, f32 cx0, f32 cur_y,
                     f32 content_alpha) noexcept {
  const f32 fp_px = m.fp_px;
  const i32 title_px = m.title_px;
  const std::string_view crumb(panel.crumb.data());
  const std::string_view all = !crumb.empty() ? crumb : std::string_view(panel.row_meta[0].label.data());
  usize line_at = 0;
  f32 ty = cur_y + (m.title_row_h - static_cast<f32>(title_px)) * 0.5f;
  while (line_at <= all.size()) {
    const usize nl = all.find('\n', line_at);
    const bool last_line = nl == std::string_view::npos;
    std::string_view title_str = sv_slice(all, line_at, last_line ? all.size() - line_at : nl - line_at);
    f32 tx = cx0;
    while (!title_str.empty() && title_str.front() == ' ') {  // a continuation's indent
      tx += measure_text(" ", FontFace::Regular, title_px);
      title_str = sv_slice(title_str, 1);
    }
    bool ends_open = false;
    if (title_str.size() >= 2 && sv_slice(title_str, title_str.size() - 2) == " >") {
      ends_open = true;
      title_str = sv_slice(title_str, 0, title_str.size() - 2);
    }
    usize pos = 0;
    while (pos <= title_str.size()) {
      const usize sep = title_str.find(" > ", pos);
      const bool is_last = (sep == std::string_view::npos);
      const std::string_view seg = is_last ? sv_slice(title_str, pos) : sv_slice(title_str, pos, sep - pos);
      const bool own_name = is_last && last_line && !ends_open;
      const FontFace ff = own_name ? FontFace::Bold : FontFace::Regular;
      const u32 col = own_name ? kTitleRgb : kCrumbRgb;
      push_text(tx, ty, seg, ff, title_px, rgb_to_gpu(col, content_alpha));
      tx += measure_text(seg, ff, title_px);
      if (is_last && !ends_open)
        break;
      tx += 4.0f * fp_px;
      draw_chevron(tx, ty + static_cast<f32>(title_px) * 0.14f, static_cast<f32>(title_px) * 0.72f,
                   true, rgb_to_gpu(kCrumbRgb, 0.85f * content_alpha));
      tx += static_cast<f32>(title_px) * 0.48f + 4.0f * fp_px;
      if (is_last)
        break;
      pos = sep + 3;
    }
    if (last_line)
      break;
    line_at = nl + 1;
    ty += m.title_row_h;
  }
}

void draw_row_heading(const RowCtx& c, const RowMeta& rm, f32 ry) noexcept {
  const MenuMetrics& m = c.m;
  const std::string_view hlbl(rm.label.data());
  const f32 hy = ry + (m.heading_row_h - static_cast<f32>(m.heading_px)) * 0.65f;
  // gz's heading style: dim, regular, a rule after it
  push_text(c.list_x, hy, hlbl, FontFace::Regular, m.heading_px, rgb_to_gpu(kDimRgb, c.content_alpha));
  const f32 hw = measure_text(hlbl, FontFace::Regular, m.heading_px);
  draw_faded_strip(c.list_x + hw + 6.0f * m.fp_px, c.content_right,
                   hy + static_cast<f32>(m.heading_px) * 0.55f, 1.0f * m.fp_px, 0.05f, 0.45f,
                   kDimRgb, 0.40f * c.content_alpha);
}

void draw_row_line(const RowCtx& c, const RowMeta& rm, f32 ry) noexcept {
  const MenuMetrics& m = c.m;
  const f32 ly = ry + (m.line_row_h - static_cast<f32>(m.line_px)) * 0.5f;
  const u32 lcol = rm.plain ? kNormalRgb : kDimRgb;
  const f32 lx = c.list_x + static_cast<f32>(rm.indent) * m.indent_step;
  const std::string_view lbl(rm.label.data());
  if (has_cells(lbl))
    (void)draw_or_measure_cells(lx, ly, lbl, FontFace::Regular, m.line_px, rgb_to_gpu(lcol, c.content_alpha), true);
  else if (!lbl.empty())
    push_text(lx, ly, lbl, FontFace::Regular, m.line_px, rgb_to_gpu(lcol, c.content_alpha));
  if (rm.value[0] != '\0') {
    const f32 vw = measure_text(rm.value.data(), FontFace::Regular, m.line_px);
    push_text(c.val_right - vw, ly, rm.value.data(), FontFace::Regular, m.line_px,
              rgb_to_gpu(lcol, c.content_alpha));
  }
}

// PaOptionBtnL_00 cursor box and Hermite animation for the selected row; returns text scale.
f32 draw_row_cursor(RowCtx& c, const RowMeta& rm, f32 ry, f32 ind_x, f32 lbl_x) noexcept {
  const MenuMetrics& m = c.m;
  const f32 fp_px = m.fp_px;
  const u64 now = c.now;
  f32 text_scale = 1.0f;
  f32 cx_l = ind_x - 3.0f * fp_px;
  f32 cx_r = c.content_right + 2.0f * fp_px;
  if (rm.grid && rm.cursor_start >= 0 && rm.cursor_len > 0) {
    const std::string_view full(rm.label.data());
    const usize s = static_cast<usize>(rm.cursor_start) < full.size()
                        ? static_cast<usize>(rm.cursor_start)
                        : full.size();
    const usize e = (s + static_cast<usize>(rm.cursor_len) <= full.size())
                        ? (s + static_cast<usize>(rm.cursor_len))
                        : full.size();
    // where those characters are in the row as gz's cells lay it out
    f32 x0 = lbl_x, x1 = lbl_x;
    (void)draw_or_measure_grid(lbl_x, 0.0f, full, FontFace::Bold, m.item_px, {}, false, s, &x0);
    (void)draw_or_measure_grid(lbl_x, 0.0f, full, FontFace::Bold, m.item_px, {}, false, e, &x1);
    cx_l = x0 - 2.5f * fp_px;
    cx_r = x1 + 2.5f * fp_px;
  }
  const f32 cy_t = ry + 0.5f * fp_px;
  const f32 cy_b = ry + m.item_row_h - 0.5f * fp_px;

  const bool seen = g_cursor_seen != 0 && ticks_to_ms(now - g_cursor_seen) < 400.0f;
  const bool moved = !g_cursor_now.on || g_cursor_now.item_id != rm.item_id;
  if (moved) {
    if (seen && g_cursor_now.on && !g_motion.changing) {
      g_cursor_was = g_cursor_now;
      g_cursor_was.since = now;
    } else {
      g_cursor_was.on = false;
    }
    g_cursor_now = CursorAnim{true, rm.item_id, cx_l, cy_t, cx_r, cy_b, now};
  } else {
    g_cursor_now.x0 = cx_l;
    g_cursor_now.y0 = cy_t;
    g_cursor_now.x1 = cx_r;
    g_cursor_now.y1 = cy_b;
  }
  g_cursor_seen = now;
  c.drew_cursor = true;

  const f32 f = ticks_to_ms(now - g_cursor_now.since) / (1000.0f / 60.0f);
  const f32 c_alpha = hermite(f, 4.0f, 0.0f, 0.0f, 1.0f, 0.0f) * c.content_alpha;
  const f32 c_thin = f < 8.0f ? hermite(f, 8.0f, 0.40f, 0.0f, 0.0f, 0.0f) : 0.0f;
  f32 c_gthin = f < 8.0f ? hermite(f, 8.0f, 0.60f, 0.0f, 0.0f, 0.0f) : 0.0f;
  f32 c_glow = f < 8.0f ? hermite(f, 8.0f, 0.74f, 0.0f, 1.0f, 0.0f) : 1.0f;
  if (f >= 8.0f) {
    // 40-frame breathing CursorLoop.
    f32 lf = f - 8.0f;
    while (lf >= 40.0f) lf -= 40.0f;
    const f32 wave = lf < 20.0f ? hermite(lf, 20.0f, 0.0f, 0.0f, 1.0f, 0.0f)
                                : hermite(lf - 20.0f, 20.0f, 1.0f, 0.0f, 0.0f, 0.0f);
    c_glow = 1.0f - 0.12f * wave;
    c_gthin = -0.125f * wave;
  }
  if (!rm.grid)
    text_scale = 0.96f + 0.04f * hermite(f, 8.0f, 0.0f, 0.0f, 1.0f, 0.0f);
  draw_cursor_frame(cx_l, cy_t, cx_r, cy_b, fp_px, c_thin, c_gthin, c_alpha, c_glow);
  return text_scale;
}

// UnSelect fading cursor on the previous item (once per frame).
void draw_row_unselect_cursor(const RowCtx& c, const RowMeta& rm) noexcept {
  if (g_cursor_was.on && g_cursor_was.item_id == rm.item_id) {
    const f32 uf = ticks_to_ms(c.now - g_cursor_was.since) / (1000.0f / 60.0f);
    if (uf >= 14.0f) {
      g_cursor_was.on = false;
    } else {
      const f32 ua = hermite(uf, 8.0f, 1.0f, 0.0f, 0.0f, 0.0f) * c.content_alpha;
      const f32 ut = hermite(uf, 14.0f, 0.0f, 0.0f, 0.40f, 0.0f);
      const f32 ugt = hermite(uf, 14.0f, 0.0f, 0.0f, 0.60f, 0.0f);
      draw_cursor_frame(g_cursor_was.x0, g_cursor_was.y0, g_cursor_was.x1, g_cursor_was.y1,
                        c.m.fp_px, ut, ugt, ua, 1.0f);
    }
  }
}

// Game item icon (fitted to its alpha bounding box inside the row).
void draw_row_game_icon(const RowCtx& c, const RowMeta& rm, f32 ry, f32 icon_x) noexcept {
  const MenuMetrics& m = c.m;
  const f32 fp_px = m.fp_px;
  const i32 slot = game_image_icon_slot(rm.icon);
  if (slot >= 0 && slot < kIconAtlasSlots && icon_is_uploaded(slot) &&
      quad_count() < kFrameQuads) {
    const auto box = game_image_icon_box(rm.icon);
    const f32 bw = (box[2] - box[0]) > 0.05f ? (box[2] - box[0]) : 1.0f;
    const f32 bh = (box[3] - box[1]) > 0.05f ? (box[3] - box[1]) : 1.0f;
    const f32 fit = m.item_row_h - 2.0f * fp_px;
    const f32 max_dim = bw > bh ? bw : bh;
    const f32 dw = fit * (bw / max_dim);
    const f32 dh = fit * (bh / max_dim);
    const i32 sc = slot % kIconAtlasCols;
    const i32 sr = slot / kIconAtlasCols;
    const f32 su0 = (static_cast<f32>(sc) + box[0]) / static_cast<f32>(kIconAtlasCols);
    const f32 sv0 = (static_cast<f32>(sr) + box[1]) / static_cast<f32>(kIconAtlasRows);
    const f32 su1 = (static_cast<f32>(sc) + box[2]) / static_cast<f32>(kIconAtlasCols);
    const f32 sv1 = (static_cast<f32>(sr) + box[3]) / static_cast<f32>(kIconAtlasRows);
    Quad q = make_quad(icon_x + (m.icon_col_w - 2.5f * fp_px - dw) * 0.5f,
                       ry + (m.item_row_h - dh) * 0.5f, dw, dh,
                       GpuColor{1.0f, 1.0f, 1.0f, c.content_alpha});
    q.u0 = su0;
    q.v0 = sv0;
    q.u1 = su1;
    q.v1 = sv1;
    q.textured = true;
    q.tex_slot = 1;
    push_quad(q);
  }
}

// The item's icon (render::gfx_icon) in the icon column, as gz's icon characters are drawn.
void draw_row_gfx_icon(const RowCtx& c, const RowMeta& rm, f32 ry, f32 icon_x,
                       u32 text_rgb) noexcept {
  const MenuMetrics& m = c.m;
  const u8 k = rm.gfx_icon;
  const bool wide = k == gfx_icon::kFolder || (k >= gfx_icon::kFolderAdd && k <= gfx_icon::kSaveAdd);
  const int cells = wide ? 2 : 1;
  const f32 col_w = m.icon_col_w - 2.5f * m.fp_px;
  const f32 w = static_cast<f32>(cells) * text_cell_w(m.item_px);
  (void)draw_text_icon(k, cells, icon_x + (col_w - w) * 0.5f, ry + m.item_row_h * 0.5f, m.item_px,
                       rgb_to_gpu(text_rgb, c.content_alpha), true);
}

// Right-hand value / submenu chevron / < value > choice chevrons.
void draw_row_value(const RowCtx& c, const RowMeta& rm, f32 ry, f32 text_y, FontFace face,
                    u32 text_rgb, bool is_toggle) noexcept {
  const MenuMetrics& m = c.m;
  const f32 fp_px = m.fp_px;
  const i32 item_px = m.item_px;
  const f32 content_alpha = c.content_alpha;
  const f32 val_right = c.val_right;
  if (rm.kind == RowKind::Submenu) {
    const f32 ch_h = static_cast<f32>(item_px) * 0.78f;
    draw_chevron(val_right - ch_h * 0.65f, ry + (m.item_row_h - ch_h) * 0.5f, ch_h, true,
                 rgb_to_gpu(rm.selected ? kSelectedRgb : kNormalRgb,
                            (rm.selected ? 1.0f : 0.55f) * content_alpha));
  } else if (rm.value[0] != '\0') {
    const f32 val_right = c.value_right;
    const ValueParts parts = value_parts(rm.value.data());
    const std::string_view val = parts.shown;
    const GpuColor tcol = rgb_to_gpu(text_rgb, content_alpha);
    const f32 vw = draw_or_measure_rich_text(0.0f, text_y, val, face, item_px, tcol, tcol, false);
    if (rm.is_choice && !is_toggle) {
      f32 right = val_right;
      if (!parts.after.empty()) {  // "< v > / max"
        const f32 aw = measure_text(parts.after, face, item_px);
        push_text(right - aw, text_y, parts.after, face, item_px, tcol);
        right -= aw + measure_text(" ", face, item_px);
      }
      const f32 ch_h = static_cast<f32>(item_px) * 0.72f;
      const f32 ch_w = ch_h * 0.65f;
      const f32 ch_gap = 3.5f * fp_px;
      const f32 ch_y = ry + (m.item_row_h - ch_h) * 0.5f;
      const GpuColor ch_col = rgb_to_gpu(rm.selected ? kSelectedRgb : kNormalRgb,
                                         (rm.selected ? 0.95f : 0.50f) * content_alpha);
      draw_chevron(right - ch_w, ch_y, ch_h, true, ch_col);
      draw_or_measure_rich_text(right - ch_w - ch_gap - vw, text_y, val, face, item_px, tcol, tcol, true);
      draw_chevron(right - ch_w - ch_gap - vw - ch_gap - ch_w, ch_y, ch_h, false, ch_col);
    } else {
      draw_or_measure_rich_text(val_right - vw, text_y, val, face, item_px, tcol, tcol, true);
    }
  }
}

// Selectable item row: cursor, checkbox, icon, label, value.
void draw_row_item(RowCtx& c, const RowMeta& rm, f32 ry) noexcept {
  const MenuMetrics& m = c.m;
  const f32 fp_px = m.fp_px;
  const f32 text_y = ry + (m.item_row_h - static_cast<f32>(m.item_px)) * 0.5f;
  const bool is_toggle = (rm.kind == RowKind::ToggleOn || rm.kind == RowKind::ToggleOff);
  const f32 ind_x = c.list_x + static_cast<f32>(rm.indent) * m.indent_step;
  const f32 icon_x = ind_x + m.check_shift;
  const bool row_has_icon = (rm.icon != GamePic::None) || (rm.gfx_icon != 0);
  const f32 lbl_x = icon_x + (row_has_icon ? m.icon_col_w : 0.0f);

  f32 text_scale = 1.0f;
  if (rm.selected)
    text_scale = draw_row_cursor(c, rm, ry, ind_x, lbl_x);
  draw_row_unselect_cursor(c, rm);

  const FontFace face = rm.selected ? FontFace::Bold : FontFace::Regular;
  const u32 text_rgb = rm.selected ? kSelectedRgb : kNormalRgb;

  // Left-aligned SDF checkbox for toggles.
  if (is_toggle) {
    const f32 cby = ry + (m.item_row_h - m.check_size) * 0.5f;
    draw_checkbox(ind_x + 1.0f * fp_px, cby, m.check_size, rm.kind == RowKind::ToggleOn,
                  text_rgb, c.content_alpha);
  }

  if (rm.icon != GamePic::None)
    draw_row_game_icon(c, rm, ry, icon_x);
  else if (rm.gfx_icon != 0)
    draw_row_gfx_icon(c, rm, ry, icon_x, text_rgb);

  if (rm.grid)  // on gz's cells, so its columns line up from row to row
    (void)draw_or_measure_grid(lbl_x, text_y, rm.label.data(), face, m.item_px,
                               rgb_to_gpu(text_rgb, c.content_alpha), true);
  else
    push_text_scaled(lbl_x, text_y, rm.label.data(), face, m.item_px,
                     rgb_to_gpu(text_rgb, c.content_alpha), text_scale);

  draw_row_value(c, rm, ry, text_y, face, text_rgb, is_toggle);
}

}  // namespace

// The menu's rows (gz's grid: the title, a gap, items, a gap and the hint, each counted as the
// tallest row) that fit between its top, under the HUD's D-pad, and the margin at this scale.
i32 menu_rows_for(i32 area_h, f32 fp_px) noexcept {
  constexpr f32 kRowUnit = 13.0f, kGap = 7.0f, kTitle = 15.0f, kTitleGap = 11.0f;
  constexpr f32 kMenuPad = 9.0f, kEdgeY = 12.0f - kMenuPad, kGuide = 12.0f;
  const i32 menu_y = area_h * 345 / 1000;
  const f32 space = static_cast<f32>(area_h - menu_y) - 8.0f * fp_px;  // less the margin
  f32 fp = space / fp_px - 2.0f * kMenuPad - 2.0f * kEdgeY - kGap - kGuide;
  fp -= kTitleGap - kGap;
  fp += 2.0f * (kRowUnit - kGap) - (kTitle - kRowUnit);
  const i32 fit = fp > 0.0f ? static_cast<i32>(fp / kRowUnit) : 0;
  return fit < 6 ? 6 : fit > 26 ? 26 : fit;
}

namespace {

// The menu's content (its breadcrumb, rows, hint and controls) in the box at (px, py), at `alpha`,
// moved `slide_x` across; `still`: a menu going out, its cursor as it was.
void draw_menu_content(const TextPanel& panel, const MenuMetrics& m, const MenuLayout& lo, f32 px, f32 py,
                       f32 content_alpha, f32 slide_x, u64 now, bool still) noexcept {
  const f32 fp_px = m.fp_px;
  const f32 inner_w = lo.inner_w;
  const std::string_view hint(panel.hint.data());

  // Breadcrumb title + full-width ornament line below.
  const f32 cx0 = px + m.box_pad_x + slide_x;
  const f32 content_right = px + m.box_pad_x + inner_w + slide_x;
  f32 cur_y = py + m.box_pad_y;
  draw_breadcrumb(panel, m, cx0, cur_y, content_alpha);
  cur_y += m.title_row_h * static_cast<f32>(panel.title_rows > 1 ? panel.title_rows : 1);
  draw_ornament_line(px + m.box_pad_x + slide_x, content_right, cur_y + m.title_gap_h * 0.42f, fp_px,
                     content_alpha);
  cur_y += m.title_gap_h;

  // Left scrollbar (drawn in every menu with list rows).
  const f32 list_top_y = cur_y;
  if (panel.is_menu && !panel.edit_alone && lo.list_rows > 0) {  // the menu's, not a tool's panel
    draw_scrollbar(cx0 + 1.75f * fp_px, list_top_y + 1.0f * fp_px, lo.list_h - 2.0f * fp_px,
                   panel.scroll_top, panel.scroll_visible, panel.scroll_total, fp_px, content_alpha);
  }

  // Item rows with PaOptionBtnL_00 cursor animations, left checkboxes, and SDF chevrons.
  RowCtx rc{m, content_alpha, cx0 + m.scroll_gutter, content_right - 4.0f * fp_px, content_right,
            lo.value_right > 0.0f ? cx0 + lo.value_right - 4.0f * fp_px : content_right - 4.0f * fp_px, now,
            false};
  if (!panel.edit_alone) {
    for (usize r = 2; r < panel.rows && r < kPanelRows; ++r) {
      const auto& rm = panel.row_meta[r];
      const f32 ry = cur_y;
      cur_y += m.row_height_for(rm.kind);
      if (rm.kind == RowKind::Gap)
        continue;
      if (rm.kind == RowKind::Heading) {
        draw_row_heading(rc, rm, ry);
      } else if (rm.kind == RowKind::Line || rm.kind == RowKind::Normal) {
        draw_row_line(rc, rm, ry);
      } else if (still && rm.selected) {  // going out: its cursor as it was, no motion
        RowMeta plain = rm;
        plain.selected = false;
        const f32 ind_x = rc.list_x + static_cast<f32>(rm.indent) * m.indent_step;
        draw_cursor_frame(ind_x - 3.0f * fp_px, ry + 0.5f * fp_px, content_right + 2.0f * fp_px,
                          ry + m.item_row_h - 0.5f * fp_px, fp_px, 0.0f, 0.0f, content_alpha, 1.0f);
        draw_row_item(rc, plain, ry);
      } else {
        draw_row_item(rc, rm, ry);
      }
    }
  }
  if (!still && !rc.drew_cursor)
    g_cursor_now.on = false;
  // The list inside (the watches): its own bar beside its rows on screen.
  if (!panel.edit_alone && panel.inner_visible > 0 && panel.inner_first >= 2) {
    f32 iy = list_top_y;
    for (usize r = 2; r < static_cast<usize>(panel.inner_first) && r < kPanelRows; ++r)
      iy += m.row_height_for(panel.row_meta[r].kind);
    f32 ih = 0.0f;
    for (usize r = static_cast<usize>(panel.inner_first);
         r < static_cast<usize>(panel.inner_first + panel.inner_visible) && r < kPanelRows; ++r)
      ih += m.row_height_for(panel.row_meta[r].kind);
    const f32 ix = rc.list_x + static_cast<f32>(panel.row_meta[static_cast<usize>(panel.inner_first)].indent) *
                                    m.indent_step - 6.0f * fp_px;
    draw_scrollbar(ix, iy + 1.0f * fp_px, ih - 2.0f * fp_px, panel.inner_top, panel.inner_visible,
                   panel.inner_total, fp_px, content_alpha);
  }

  // Wrapped hint area (reserved height from widest_hint so panel never jumps).
  if (lo.hint_lines > 0) {
    cur_y += m.gap_row_h;
    (void)wrap_and_draw_hint(cx0 + m.scroll_gutter, cur_y, inner_w - m.scroll_gutter, m.hint_row_h, hint,
                             m.line_px, content_alpha, true);
    cur_y += static_cast<f32>(lo.hint_lines) * m.hint_row_h;
  }

  // Controls bar at foot ("select [L]   return [R]+[d-left]   close [R]+[rs-down]").
  if (panel.show_controls) {
    cur_y += m.gap_row_h;
    (void)draw_or_measure_controls(cx0 + m.scroll_gutter, cur_y + (m.guide_row_h - static_cast<f32>(m.line_px)) * 0.5f,
                                   m.line_px, panel, true);
  }
}

}  // namespace

void emit_menu_panel_gpu(const TextPanel& panel, i32 tex_w, i32 tex_h) noexcept {
  if (!panel.visible || panel.cols == 0 || panel.rows == 0)
    return;

  const f32 fp_px = compute_fp_px(panel.scale_units, panel.scale, tex_h);
  const MenuMetrics m = make_menu_metrics(panel, fp_px);
  const MenuLayout lo = measure_menu(panel, m, tex_w);

  const u64 now = platform::monotonic_ticks();
  f32 draw_w = lo.target_w, draw_h = lo.target_h;
  menu_box_size(panel, lo.target_w, lo.target_h, now, draw_w, draw_h);

  // Master position: (tex_w * 35 / 1000, tex_h * 345 / 1000), clamped to visible screen.
  f32 px = static_cast<f32>(tex_w * 35 / 1000);
  f32 py = static_cast<f32>(tex_h * 345 / 1000);
  if (py + draw_h > static_cast<f32>(tex_h) - 12.0f)
    py = static_cast<f32>(tex_h) - draw_h - 12.0f;
  if (py < 12.0f) py = 12.0f;
  if (px + draw_w > static_cast<f32>(tex_w) - 12.0f)
    px = static_cast<f32>(tex_w) - draw_w - 12.0f;
  if (px < 12.0f) px = 12.0f;

  // Solid hard-edged near-black info box with nonlinear opacity curve 1 - (1 - o)^2.
  const f32 op = std::clamp(static_cast<f32>(panel.menu_opacity) / 100.0f, 0.0f, 1.0f);
  const f32 box_alpha = 1.0f - (1.0f - op) * (1.0f - op);
  push_rect(px, py, draw_w, draw_h, rgb_to_gpu(kBandDarkRgb, box_alpha));

  // The content: the new menu fading and sliding in, the old one fading out.
  f32 alpha = 1.0f, dx = 0.0f;
  if (g_motion.changing) {
    const f32 t = ticks_to_ms(now - g_motion.change_start);
    if (t < kOutMs) {  // the old menu, going
      const f32 out = 1.0f - ease_out(t / kOutMs);
      const MenuMetrics om = make_menu_metrics(g_old_panel, fp_px);
      const MenuLayout olo = measure_menu(g_old_panel, om, tex_w);
      draw_menu_content(g_old_panel, om, olo, px, py, out,
                        -static_cast<f32>(g_motion.dir) * kSlideFp * fp_px * (1.0f - out), now, true);
    }
    const f32 in = ease_out(t / kInMs);
    alpha = in;
    dx = static_cast<f32>(g_motion.dir) * kSlideFp * fp_px * (1.0f - in);
    if (t >= kInMs)
      g_motion.changing = false;
  }
  draw_menu_content(panel, m, lo, px, py, alpha, dx, now, false);
  g_last_panel = panel;
  g_motion.drawn = now ? now : 1;
}

}  // namespace gz::render::gpu
