#include "render/gpu/gpu_hud_internal.hpp"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "core/string.hpp"
#include "platform/buttons.hpp"
#include "platform/time.hpp"

namespace gz::render::gpu {

using namespace gz::render::theme;  // the UI palette (this file only)

namespace btn = platform::btn;

namespace {

// --- The input display (row, controller picture or its fallback, minimal) ----------------------

constexpr f32 kInputCellW = 8.0f;
constexpr f32 kInputCellHt = 10.0f;
constexpr f32 kInputTextTop = 5.0f;
constexpr f32 kInputTextFill = 0.90f;
constexpr f32 kCtrlPicW = 1160.0f;
constexpr f32 kCtrlPicH = 680.0f;
constexpr f32 kHeldAlpha = 0.70f;
// gz's controller grid: its readouts' row starts (4 + 1 + 9 x 10) font pixels down; the grid is 10 rows
// (10 x 10 + 8) high
constexpr i32 kPadReadoutsFp = 95;
constexpr i32 kPadGridFp = 108;
// The minimal style's grid (19 columns, the readouts in its 4th row) and its band's slimmer bottom;
// any of gz's panels is at least 16 columns wide
constexpr i32 kMiniCols = 19;
constexpr i32 kMiniRows = 4;
constexpr i32 kMiniTrimFp = 3;
constexpr i32 kMinPanelCols = 16;
// The row style is laid out as the game's rows: one buttons row (12 font pixels) with the list's
// padding (5) above and below, its text 9 font pixels tall, capitals centred
constexpr f32 kRowPadFp = 5.0f;
constexpr f32 kRowButtonsFp = 12.0f;
constexpr f32 kRowTextFp = 9.0f;

struct CtrlSpot {
  i16 x, y, r;
};
struct CtrlPoint {
  f32 x, y;
};

constexpr std::array<CtrlPoint, 28> kProLBand = {{
    {255, 106}, {270, 86},  {285, 75},  {300, 67},  {315, 61},  {330, 56},  {345, 53},
    {360, 51},  {375, 49},  {390, 47},  {405, 46},  {420, 48},  {435, 54},  {452, 62},
    {452, 64},  {435, 65},  {420, 66},  {405, 67},  {390, 68},  {375, 70},  {360, 72},
    {345, 74},  {330, 78},  {315, 82},  {300, 87},  {285, 94},  {270, 102}, {255, 111},
}};

struct CtrlPictureGeom {
  i16 crop[4];
  f32 stick_x[2], stick_y[2], stick_r, stick_line, travel;
  u8 under_stick;
  bool cross;
  f32 cross_x, cross_y, arm_half, arm_len;
  CtrlSpot dpad[4];  // Up, Down, Left, Right
  CtrlSpot abxy[4];  // A, B, X, Y
  CtrlSpot minus, plus;
  bool bands;
  i16 shoulder[2];
};

constexpr std::array<CtrlPictureGeom, 3> kCtrlPics = {{
    // 0: Controller_Pro
    {{150, 30, 1010, 660}, {348.5f, 683.5f}, {227.3f, 347.7f}, 51.5f, 2.0f, 17.0f, 59,
     true, 455.5f, 347.75f, 21.5f, 66.0f,
     {{0, 0, 0}, {0, 0, 0}, {0, 0, 0}, {0, 0, 0}},
     {{868, 228, 33}, {800, 288, 33}, {800, 168, 33}, {732, 228, 33}},
     {478, 160, 18}, {683, 160, 18}, true, {353, 807}},
    // 1: Controller_Grip
    {{195, 25, 965, 665}, {364.7f, 792.0f}, {196.8f, 351.8f}, 47.5f, 1.6f, 14.0f, 92,
     false, 0, 0, 0, 0,
     {{368, 305, 22}, {366, 392, 22}, {320, 350, 22}, {410, 352, 22}},
     {{838, 196, 22}, {792, 238, 22}, {792, 152, 22}, {745, 195, 22}},
     {425, 108, 14}, {738, 106, 14}, false, {360, 800}},
    // 2: Controller_Console
    {{25, 90, 1125, 585}, {110.5f, 1046.5f}, {226.0f, 343.0f}, 36.0f, 1.3f, 11.0f, 92,
     false, 0, 0, 0, 0,
     {{112, 308, 18}, {112, 376, 18}, {75, 343, 18}, {146, 342, 18}},
     {{1078, 225, 18}, {1045, 258, 18}, {1045, 190, 18}, {1012, 225, 18}},
     {152, 160, 10}, {1005, 157, 10}, false, {100, 1050}},
}};

constexpr Rg8 white_cov(f32 v) noexcept { return {255u, cov8(std::clamp(v, 0.0f, 1.0f))}; }

void paint_sampled_rg8(u8* base, i32 ax, i32 ay, i32 w, i32 h,
                       bool (*inside)(f32 x, f32 y, i32 w, i32 h, const void* arg) noexcept,
                       const void* arg) noexcept {
  paint_rg8(base, ax, ay, w, h, [&](f32 cx, f32 cy) {
    int hits = 0;
    for (int sy = 0; sy < 4; ++sy)
      for (int sx = 0; sx < 4; ++sx)
        hits += inside((cx - 0.5f) + (static_cast<f32>(sx) + 0.5f) * 0.25f,
                       (cy - 0.5f) + (static_cast<f32>(sy) + 0.5f) * 0.25f, w, h, arg);
    return Rg8{255u, static_cast<u8>((hits * 255 + 8) / 16)};
  });
}

bool inside_pad_arm(f32 x, f32 y, i32 w, i32 h, const void* arg) noexcept {
  const int dir = *static_cast<const int*>(arg);  // 0=Up, 1=Down, 2=Left, 3=Right
  const f32 across = (dir == 0 || dir == 1) ? static_cast<f32>(w) : static_cast<f32>(h);
  const f32 r = across * 0.2f;
  const f32 u = (dir == 0) ? y : (dir == 1 ? static_cast<f32>(h) - y : (dir == 2 ? x : static_cast<f32>(w) - x));
  const f32 v = (dir == 0 || dir == 1) ? x : y;
  if (u >= r || (v >= r && v <= across - r))
    return true;
  const f32 cv = (v < r) ? r : (across - r);
  const f32 du = u - r;
  const f32 dv = v - cv;
  return du * du + dv * dv <= r * r;
}

void paint_pad_arm(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  paint_sampled_rg8(base, ax, ay, w, h, inside_pad_arm, arg);
}

struct BandPaintArg {
  f32 x0, y0, k;
  bool mirror;
};

bool inside_pad_band(f32 x, f32 y, i32 w, i32 /*h*/, const void* arg) noexcept {
  const auto* b = static_cast<const BandPaintArg*>(arg);
  const f32 px = b->x0 + (b->mirror ? static_cast<f32>(w) - x : x) / b->k;
  const f32 py = b->y0 + y / b->k;
  bool in = false;
  const int n = static_cast<int>(kProLBand.size());
  for (int i = 0, j = n - 1; i < n; j = i++) {
    const CtrlPoint a = kProLBand[static_cast<usize>(i)];
    const CtrlPoint c = kProLBand[static_cast<usize>(j)];
    if ((a.y > py) != (c.y > py) && px < (c.x - a.x) * (py - a.y) / (c.y - a.y) + a.x)
      in = !in;
  }
  return in;
}

void paint_pad_band(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  paint_sampled_rg8(base, ax, ay, w, h, inside_pad_band, arg);
}

void paint_cap_ring(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  const f32 line = *static_cast<const f32*>(arg);
  const f32 radius = static_cast<f32>(w) * 0.5f;
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) {
    const f32 dx = px - static_cast<f32>(w) * 0.5f;
    const f32 dy = py - static_cast<f32>(h) * 0.5f;
    const f32 d = radius - fast_sqrtf(dx * dx + dy * dy);
    return white_cov((d < line * 0.5f) ? (d + 0.5f) : (line + 0.5f - d));
  });
}

struct MiniPaintArg {
  int kind;     // 0=rounded box/circle, 1=cross
  bool filled;
  f32 line;
};

f32 mini_box_sdf(f32 px, f32 py, f32 w, f32 h) noexcept {
  const f32 r = (w < h ? w : h) * 0.5f;
  const f32 ax = px - w * 0.5f;
  const f32 ay = py - h * 0.5f;
  const f32 qx = (ax < 0.0f ? -ax : ax) - (w * 0.5f - r);
  const f32 qy = (ay < 0.0f ? -ay : ay) - (h * 0.5f - r);
  const f32 ox = qx > 0.0f ? qx : 0.0f;
  const f32 oy = qy > 0.0f ? qy : 0.0f;
  const f32 in = qx > qy ? qx : qy;
  return fast_sqrtf(ox * ox + oy * oy) + (in < 0.0f ? in : 0.0f) - r;
}

void paint_mini_shape(u8* base, i32 ax, i32 ay, i32 w, i32 h, const void* arg) noexcept {
  const auto* m = static_cast<const MiniPaintArg*>(arg);
  const f32 fw = static_cast<f32>(w);
  const f32 fh = static_cast<f32>(h);
  // Master: arm_w = w * (2 * 3 + 1) / (2 * 9 + 1) = w * 7 / 19
  const f32 arm_w = fw * (7.0f / 19.0f);
  paint_rg8(base, ax, ay, w, h, [&](f32 px, f32 py) {
    f32 d = 0.0f;
    if (m->kind == 1) {
      const f32 dx = px - fw * 0.5f;
      const f32 dy = py - fh * 0.5f;
      const f32 adx = dx < 0.0f ? -dx : dx;
      const f32 ady = dy < 0.0f ? -dy : dy;
      const f32 across = adx - arm_w * 0.5f;
      const f32 down = ady - arm_w * 0.5f;
      const f32 along_x = adx - fw * 0.5f;
      const f32 along_y = ady - fh * 0.5f;
      const f32 bar_v = across > along_y ? across : along_y;
      const f32 bar_h = down > along_x ? down : along_x;
      d = bar_v < bar_h ? bar_v : bar_h;
    } else {
      d = mini_box_sdf(px, py, fw, fh);
    }
    if (m->filled)
      return white_cov(0.5f - d);
    const f32 edge = d + m->line * 0.5f;
    return white_cov(m->line * 0.5f + 0.5f - (edge < 0.0f ? -edge : edge));
  });
}


i32 stick_percent(i32 raw) noexcept {
  i32 p = raw * 100 / 32767;
  if (p < -100) p = -100;
  if (p > 100) p = 100;
  return p;
}

constinit f32 g_stick_press_amt[2]{};
constinit u64 g_stick_press_last[2]{};

f32 stick_pressed_ease(int s, bool clicked) noexcept {
  const u64 now = platform::monotonic_ms();
  f32 ms = 1000.0f;
  if (g_stick_press_last[s] != 0 && now >= g_stick_press_last[s]) {
    ms = static_cast<f32>(now - g_stick_press_last[s]);
  }
  g_stick_press_last[s] = now;
  const f32 step = ms / (clicked ? 70.0f : 140.0f);
  g_stick_press_amt[s] = std::clamp(g_stick_press_amt[s] + (clicked ? step : -step), 0.0f, 1.0f);
  return smooth(g_stick_press_amt[s]);
}

void draw_mini_shape(int kind, bool filled, f32 ox, f32 oy, f32 x0, f32 y0, f32 x1, f32 y1,
                     f32 sc, GpuColor col, bool shadow) noexcept {
  i32 line = static_cast<i32>(1.1f * sc + 0.5f);
  if (line < 1) line = 1;
  if (line > 15) line = 15;
  const i32 w = static_cast<i32>((x1 - x0 + 1.0f) * sc + 0.5f);
  const i32 h = static_cast<i32>((y1 - y0 + 1.0f) * sc + 0.5f);
  if (w < 2 || h < 2)
    return;
  const u32 key = 0xA0000000u ^ (static_cast<u32>(kind) << 26) ^ (static_cast<u32>(filled) << 25) ^
                  (static_cast<u32>(line) << 20) ^ (static_cast<u32>(w) << 10) ^ static_cast<u32>(h);
  const MiniPaintArg arg{kind, filled, static_cast<f32>(line)};
  const AtlasEntry* ae = get_or_paint_shape_arg(key, w, h, paint_mini_shape, &arg);
  if (!ae)
    return;
  const f32 sx = ox + x0 * sc;
  const f32 sy = oy + y0 * sc;
  if (shadow) {
    const f32 off = sc > 1.0f ? sc * 0.6f : 1.0f;
    push_atlas_entry(ae, sx + off, sy + off, static_cast<f32>(w), static_cast<f32>(h),
                     GpuColor{0.0f, 0.0f, 0.0f, 0.5f * col.a});
  }
  push_atlas_entry(ae, sx, sy, static_cast<f32>(w), static_cast<f32>(h), col);
}

struct InputRowSlot {
  u32 bit;
  i32 name_len;
  u32 glyph_cp;
};

constexpr std::array<InputRowSlot, 16> kRowButtonSlots = {{
    {btn::A, 1, glyph::kBtnA},         {btn::B, 1, glyph::kBtnB},
    {btn::X, 1, glyph::kBtnX},         {btn::Y, 1, glyph::kBtnY},
    {btn::L, 1, glyph::kBtnL},         {btn::R, 1, glyph::kBtnR},
    {btn::ZL, 2, glyph::kBtnZL},       {btn::ZR, 2, glyph::kBtnZR},
    {btn::Plus, 1, glyph::kPlus},      {btn::Minus, 1, glyph::kMinus},
    {btn::L3, 2, glyph::kLStickPress}, {btn::R3, 2, glyph::kRStickPress},
    {btn::DUp, 1, glyph::kDpadUp},     {btn::DDown, 1, glyph::kDpadDown},
    {btn::DLeft, 1, glyph::kDpadLeft}, {btn::DRight, 1, glyph::kDpadRight},
}};

struct MiniBtnBox {
  u32 bit;
  i16 x0, y0, x1, y1;
};

constexpr std::array<MiniBtnBox, 10> kMiniButtons = {{
    {btn::ZL, 4, 0, 18, 4},       {btn::L, 22, 0, 36, 4},
    {btn::R, 116, 0, 130, 4},     {btn::ZR, 134, 0, 148, 4},
    {btn::Minus, 62, 0, 68, 6},   {btn::Plus, 84, 0, 90, 6},
    {btn::A, 140, 16, 146, 22},   {btn::B, 133, 23, 139, 29},
    {btn::X, 133, 9, 139, 15},    {btn::Y, 126, 16, 132, 22},
}};
}  // namespace

f32 input_display_scale(const InputDisplayFrame& pad, f32 fp_px) noexcept {
  const f32 sz_mult = (pad.size == InputDisplaySize::Small)
                          ? 0.50f
                          : (pad.size == InputDisplaySize::Medium ? 0.75f : 1.00f);
  const f32 sc = fp_px * sz_mult;
  return sc > 1.0f ? sc : 1.0f;  // never below one screen pixel a font pixel
}

void measure_input_display_gpu(const InputDisplayFrame& pad, f32 fp_px, f32& out_w, f32& out_h) noexcept {
  const f32 sc = input_display_scale(pad, fp_px);
  const int dev = pad.controller <= 2 ? static_cast<int>(pad.controller) : 0;
  const bool have_pic = (pad.style == InputDisplayStyle::Pro) && ctrl_tex_ready(dev);
  const i32 su = static_cast<i32>(sc * static_cast<f32>(kScaleOne) + 0.5f);
  if (pad.style == InputDisplayStyle::Row || pad.style == InputDisplayStyle::Minimal) {
    // gz's grid of it (its columns and a cell each side; the row style's slots, the minimal one's 19
    // columns over 4 rows) and its band: 14 + 18 font pixels at the sides and one above and below in its
    // own scale, the minimal one's bottom margin 3 font pixels slimmer
    i32 cols = kMiniCols;
    i32 rows = kMiniRows;
    if (pad.style == InputDisplayStyle::Row) {
      cols = 0;
      if (pad.show_lstick) cols += 10;
      if (pad.show_rstick) cols += 10;
      if (pad.show_buttons) {
        for (const auto& slot : kRowButtonSlots)
          cols += slot.name_len + 1;
      }
      rows = 1;
    }
    cols = cols > kMinPanelCols ? cols : kMinPanelCols;
    out_w = static_cast<f32>(((cols + 2) * static_cast<i32>(kInputCellW) * su + kScaleOne - 1) / kScaleOne);
    if (pad.show_background)
      out_w += static_cast<f32>(static_cast<i32>(32.0f * sc + 0.999f));
    if (pad.style == InputDisplayStyle::Row) {  // one row of the game's buttons rows, and its list padding
      const f32 band = pad.show_background ? 2.0f : 0.0f;
      out_h = static_cast<f32>(static_cast<i32>((2.0f * kRowPadFp + kRowButtonsFp + band) * sc + 0.999f));
      return;
    }
    out_h = static_cast<f32>(((rows * static_cast<i32>(kInputCellHt) + static_cast<i32>(kInputCellW)) * su +
                              kScaleOne - 1) / kScaleOne);
    if (pad.show_background) {
      out_h += static_cast<f32>(static_cast<i32>(2.0f * sc + 0.999f));
      out_h -= static_cast<f32>(kMiniTrimFp * su / kScaleOne);
    }
    return;
  } else {
    // gz's grid of it (20 x 10 cells, the readouts in the last row) and its band: the picture as wide as
    // it is at the height left above the readouts, a cell each side; the band a font pixel above and
    // below it, its fades and padding at the sides in the watches' scale when joined
    const i32 grid_h = (kPadGridFp * su + kScaleOne - 1) / kScaleOne;
    f32 picture = 0.0f;
    if (have_pic) {
      const f32 area_h = static_cast<f32>(kPadReadoutsFp * su / kScaleOne) - (kInputCellHt + 3.0f) * sc;
      const auto& geom = kCtrlPics[static_cast<usize>(dev)];
      const f32 cw = static_cast<f32>(geom.crop[2] - geom.crop[0]);
      const f32 ch = static_cast<f32>(geom.crop[3] - geom.crop[1]);
      picture = area_h > 0.0f && ch > 0.0f ? cw * area_h / ch + 2.0f * kInputCellW * sc : 0.0f;
    }
    const f32 grid_w = picture > 0.0f ? static_cast<f32>(static_cast<i32>(picture + 0.999f))
                                      : static_cast<f32>((22 * static_cast<i32>(kInputCellW) * su + kScaleOne - 1) / kScaleOne);
    const f32 ext_x = pad.show_background ? static_cast<f32>(static_cast<i32>(32.0f * sc + 0.999f)) : 0.0f;
    const f32 ext_y = pad.show_background ? static_cast<f32>(static_cast<i32>(2.0f * sc + 0.999f)) : 0.0f;
    out_w = grid_w + ext_x;
    out_h = static_cast<f32>(grid_h) + ext_y;
  }
}

// --- Draw helpers ------------------------------------------------------------------------------

namespace {

// Per-frame layout shared by every Input Display style.
struct InputCtx {
  const InputDisplayFrame& pad;
  f32 sc;
  int dev;
  bool have_pic;
  f32 ix, iy, iw;      // gz's grid: its left, top and width
  i32 sticks[4];       // lx, ly, rx, ry in -100..100 (0 when the stick is hidden)
  i32 em, gem;         // text / glyph pixel sizes
  bool shadow;
};

// Controller picture placement (letterboxed into the content area).
struct PicView {
  const CtrlPictureGeom& geom;
  f32 k, px, py;
  f32 area_x, area_w;
  f32 shoulder_row;

  f32 on_x(f32 ux) const noexcept { return px + (ux - static_cast<f32>(geom.crop[0])) * k; }
  f32 on_y(f32 uy) const noexcept { return py + (uy - static_cast<f32>(geom.crop[1])) * k; }
};

struct BandBox {
  f32 x0, y0, x1, y1;
};

// AABB of the Pro L band polygon (the R band is its mirror image).
constexpr BandBox compute_band_box() noexcept {
  BandBox b{1e9f, 1e9f, -1e9f, -1e9f};
  for (const auto& q : kProLBand) {
    if (q.x < b.x0) b.x0 = q.x;
    if (q.x > b.x1) b.x1 = q.x;
    if (q.y < b.y0) b.y0 = q.y;
    if (q.y > b.y1) b.y1 = q.y;
  }
  return b;
}
constexpr BandBox kProBandBox = compute_band_box();

// --- 1. Row style ------------------------------------------------------------------------------

void draw_input_row(const InputCtx& c) noexcept {
  const InputDisplayFrame& pad = c.pad;
  const f32 sc = c.sc;
  const f32 ox = c.ix + kInputCellW * sc;
  const f32 row_top = c.iy + static_cast<f32>(static_cast<i32>(kRowPadFp * sc + 0.5f));
  const f32 row_h = kRowButtonsFp * sc;
  const f32 mid_y = row_top + row_h * 0.5f;
  const i32 em = game_font_em_for_height(FontFace::Regular, static_cast<i32>(kRowTextFp * sc + 0.5f));
  const auto* h = game_font_glyph(FontFace::Regular, 'H', em);
  const f32 cap = h && h->h > 0 ? static_cast<f32>(-h->yoff) : static_cast<f32>(em) * 0.66f;
  const f32 base = row_top + static_cast<f32>(static_cast<i32>((row_h - cap) * 0.5f + cap + 0.5f));
  i32 col = 0;
  auto draw_stick_pair = [&](i32 sx, i32 sy) {
    FixedString<8> bx, by;
    bx.cat(sx);
    by.cat(sy);
    const f32 wx = measure_text(bx, FontFace::Regular, em);
    const f32 wy = measure_text(by, FontFace::Regular, em);
    const f32 rx1 = ox + static_cast<f32>(col + 4) * kInputCellW * sc;
    const f32 rx2 = ox + static_cast<f32>(col + 9) * kInputCellW * sc;
    push_run(rx1 - wx, base, bx, FontFace::Regular, em, rgb_to_gpu(kLogRgb, 1.0f));
    push_run(rx2 - wy, base, by, FontFace::Regular, em, rgb_to_gpu(kLogRgb, 1.0f));
    col += 10;
  };
  if (pad.show_lstick) draw_stick_pair(c.sticks[0], c.sticks[1]);
  if (pad.show_rstick) draw_stick_pair(c.sticks[2], c.sticks[3]);
  if (pad.show_buttons) {
    for (const auto& s : kRowButtonSlots) {
      if ((pad.buttons & s.bit) != 0) {
        const f32 cx = ox + (static_cast<f32>(col) + static_cast<f32>(s.name_len) * 0.5f) *
                                kInputCellW * sc;
        draw_centred_glyph(s.glyph_cp, c.gem, cx, mid_y, rgb_to_gpu(kNormalRgb, 1.0f), c.shadow);
      }
      col += s.name_len + 1;
    }
  }
}

// --- 2. Minimal style --------------------------------------------------------------------------

void draw_minimal_buttons(const InputCtx& c, f32 ox, f32 oy, GpuColor line_col,
                          GpuColor lit_col) noexcept {
  const InputDisplayFrame& pad = c.pad;
  const f32 sc = c.sc;
  for (const auto& b : kMiniButtons) {
    const bool held = (pad.buttons & b.bit) != 0;
    draw_mini_shape(0, held, ox, oy, static_cast<f32>(b.x0), static_cast<f32>(b.y0),
                    static_cast<f32>(b.x1), static_cast<f32>(b.y1), sc, held ? lit_col : line_col,
                    c.shadow);
  }
  // D-pad cross outline + filled held arms.
  constexpr f32 kDx = 16.0f, kDy = 19.0f, kArm = 9.0f, kHalf = 3.0f;
  draw_mini_shape(1, false, ox, oy, kDx - kArm, kDy - kArm, kDx + kArm, kDy + kArm, sc, line_col,
                  c.shadow);
  constexpr struct { u32 bit; f32 x0, y0, x1, y1; } kMiniArms[4] = {
      {btn::DUp, -kHalf, -kArm, kHalf, -1.0f},
      {btn::DDown, -kHalf, 1.0f, kHalf, kArm},
      {btn::DLeft, -kArm, -kHalf, -1.0f, kHalf},
      {btn::DRight, 1.0f, -kHalf, kArm, kHalf},
  };
  for (const auto& a : kMiniArms) {
    if ((pad.buttons & a.bit) != 0)
      draw_mini_shape(0, true, ox, oy, kDx + a.x0, kDy + a.y0, kDx + a.x1, kDy + a.y1, sc,
                      lit_col, false);
  }
}

// Left & right sticks: ring + faint click fill + moving dot.
void draw_minimal_sticks(const InputCtx& c, f32 ox, f32 oy, GpuColor line_col,
                         GpuColor lit_col) noexcept {
  const f32 sc = c.sc;
  constexpr f32 kStickX[2] = {62.0f, 90.0f};
  constexpr f32 kStickY = 19.0f, kStickR = 10.0f, kDot = 3.0f;
  constexpr u32 kClickBit[2] = {btn::L3, btn::R3};
  for (int k = 0; k < 2; ++k) {
    const f32 cx = kStickX[k];
    if ((c.pad.buttons & kClickBit[k]) != 0) {
      draw_mini_shape(0, true, ox, oy, cx - kStickR, kStickY - kStickR, cx + kStickR,
                      kStickY + kStickR, sc, rgb_to_gpu(kNormalRgb, 0.30f), false);
    }
    draw_mini_shape(0, false, ox, oy, cx - kStickR, kStickY - kStickR, cx + kStickR,
                    kStickY + kStickR, sc, line_col, c.shadow);
    const f32 sx = cx + static_cast<f32>(c.sticks[2 * k]) * kStickR / 100.0f;
    const f32 sy = kStickY - static_cast<f32>(c.sticks[2 * k + 1]) * kStickR / 100.0f;
    draw_mini_shape(0, true, ox, oy, sx - kDot, sy - kDot, sx + kDot, sy + kDot, sc, lit_col,
                    c.shadow);
  }
}

// Readouts on row 3 under the schematic.
void draw_minimal_readouts(const InputCtx& c, f32 ox, f32 oy, f32 grid_w) noexcept {
  const i32 em = c.em;
  const f32 row_top = oy + 3.0f * kInputCellHt * c.sc;
  const f32 base = static_cast<f32>(static_cast<i32>(row_top + kInputCellHt * c.sc * 0.5f) +
                                    game_font_ascent(FontFace::Regular, em) / 2);
  const f32 slot_w = measure_text("-100", FontFace::Regular, em);
  const f32 gap = static_cast<f32>(em) * 0.45f;
  const f32 lw = measure_text("L", FontFace::Regular, em);
  const f32 rw = measure_text("R", FontFace::Regular, em);
  const f32 label_w = lw > rw ? lw : rw;
  const f32 total_w = label_w + 2.0f * (gap + slot_w);
  const f32 grid_right = ox + grid_w;
  const bool show_s[2] = {c.pad.show_lstick, c.pad.show_rstick};
  for (int s = 0; s < 2; ++s) {
    if (!show_s[s]) continue;
    const f32 left = s ? (grid_right - total_w) : ox;
    push_run(left, base, s ? "R" : "L", FontFace::Regular, em, rgb_to_gpu(kLogRgb, 1.0f));
    for (int v = 0; v < 2; ++v) {
      FixedString<8> txt;
      txt.cat(c.sticks[2 * s + v]);
      const f32 right = left + label_w + static_cast<f32>(v + 1) * (gap + slot_w);
      const f32 tw = measure_text(txt, FontFace::Regular, em);
      push_run(right - tw, base, txt, FontFace::Regular, em, rgb_to_gpu(kLogRgb, 1.0f));
    }
  }
}

void draw_input_minimal(const InputCtx& c) noexcept {
  const f32 sc = c.sc;
  const f32 grid_w = 19.0f * kInputCellW * sc;
  f32 ox = c.ix + (c.iw - grid_w) * 0.5f;
  if (ox < c.ix + kInputCellW * sc) ox = c.ix + kInputCellW * sc;
  const f32 oy = c.iy + kInputTextTop * sc;
  const GpuColor line_col = rgb_to_gpu(kNormalRgb, 0.90f);
  const GpuColor lit_col = rgb_to_gpu(kNormalRgb, 1.00f);

  if (c.pad.show_buttons) draw_minimal_buttons(c, ox, oy, line_col, lit_col);
  draw_minimal_sticks(c, ox, oy, line_col, lit_col);
  draw_minimal_readouts(c, ox, oy, grid_w);
}

// --- 3a. Controller picture (Pro / Grip / Console) ---------------------------------------------

// Moving & clicking stick caps cut from the picture.
void draw_pic_sticks(const InputCtx& c, const PicView& v) noexcept {
  const CtrlPictureGeom& geom = v.geom;
  const f32 k = v.k;
  const int dev = c.dev;
  constexpr u32 kClickBit[2] = {btn::L3, btn::R3};
  for (int s = 0; s < 2; ++s) {
    const f32 press = stick_pressed_ease(s, (c.pad.buttons & kClickBit[s]) != 0);
    const i32 tx = c.sticks[2 * s];
    const i32 ty_s = c.sticks[2 * s + 1];
    if (tx == 0 && ty_s == 0 && press <= 0.0f)
      continue;
    const f32 cx = geom.stick_x[s];
    const f32 cy = geom.stick_y[s];
    const f32 r = geom.stick_r;
    const f32 under = static_cast<f32>(geom.under_stick) / 255.0f;
    draw_disc(v.on_x(cx), v.on_y(cy), (r + 1.0f) * k, GpuColor{under, under, under, 1.0f});
    const f32 scale = 1.0f - 0.08f * press;
    const f32 shade = 1.0f - 0.22f * press;
    const f32 mx = v.on_x(cx + static_cast<f32>(tx) * geom.travel / 100.0f);
    const f32 my = v.on_y(cy - static_cast<f32>(ty_s) * geom.travel / 100.0f);
    const f32 R = r * k * scale;
    const int rows = static_cast<int>(2.0f * R + 1.0f);
    for (int j = 0; j < rows; ++j) {
      const f32 top = my - R + static_cast<f32>(j);
      const f32 dy = top + 0.5f - my;
      if (dy * dy >= R * R) continue;
      const f32 half = fast_sqrtf(R * R - dy * dy);
      const f32 h = (top + 1.0f > my + R) ? (my + R - top) : 1.0f;
      const f32 sx0 = cx - half / (k * scale);
      const f32 sx1 = cx + half / (k * scale);
      const f32 sy0 = cy + (top - my) / (k * scale);
      const f32 sy1 = cy + (top + h - my) / (k * scale);
      const f32 st[4] = {sx0 / kCtrlPicW, sy0 / kCtrlPicH, sx1 / kCtrlPicW, sy1 / kCtrlPicH};
      push_ctrl_image(dev, mx - half, top, 2.0f * half, h, st,
                      GpuColor{shade, shade, shade, 1.0f});
    }
    const i32 ring = static_cast<i32>(2.0f * R + 0.5f);
    f32 line = geom.stick_line * k * scale;
    if (line < 1.0f) line = 1.0f;
    const u32 rkey = 0x91000000u ^ (static_cast<u32>(dev) << 20) ^
                     (static_cast<u32>(ring) << 8) ^ static_cast<u32>(line * 16.0f);
    if (const AtlasEntry* ae = get_or_paint_shape_arg(rkey, ring, ring, paint_cap_ring, &line)) {
      push_atlas_entry(ae, mx - static_cast<f32>(ring) * 0.5f, my - static_cast<f32>(ring) * 0.5f,
                       static_cast<f32>(ring), static_cast<f32>(ring),
                       GpuColor{0.0f, 0.0f, 0.0f, 0.90f});
    }
  }
}

void light_pic_spot(const PicView& v, CtrlSpot sp) noexcept {
  const f32 r = static_cast<f32>(sp.r) * v.k;
  draw_disc(v.on_x(static_cast<f32>(sp.x)), v.on_y(static_cast<f32>(sp.y)), r < 1.5f ? 1.5f : r,
            rgb_to_gpu(kNormalRgb, kHeldAlpha));
}

void draw_pic_dpad(const InputCtx& c, const PicView& v) noexcept {
  const CtrlPictureGeom& geom = v.geom;
  const f32 k = v.k;
  constexpr u32 kDpadBits[4] = {btn::DUp, btn::DDown, btn::DLeft, btn::DRight};
  for (int dir = 0; dir < 4; ++dir) {
    if ((c.pad.buttons & kDpadBits[dir]) == 0) continue;
    if (geom.cross) {
      const f32 hw = geom.arm_half, len = geom.arm_len, inner = hw + 2.0f;
      f32 x0 = 0, y0 = 0, x1 = 0, y1 = 0;
      if (dir == 0) { x0 = geom.cross_x - hw; x1 = geom.cross_x + hw; y0 = geom.cross_y - len; y1 = geom.cross_y - inner; }
      else if (dir == 1) { x0 = geom.cross_x - hw; x1 = geom.cross_x + hw; y0 = geom.cross_y + inner; y1 = geom.cross_y + len; }
      else if (dir == 2) { x0 = geom.cross_x - len; x1 = geom.cross_x - inner; y0 = geom.cross_y - hw; y1 = geom.cross_y + hw; }
      else { x0 = geom.cross_x + inner; x1 = geom.cross_x + len; y0 = geom.cross_y - hw; y1 = geom.cross_y + hw; }
      const i32 aw = static_cast<i32>((x1 - x0) * k + 0.5f);
      const i32 ah = static_cast<i32>((y1 - y0) * k + 0.5f);
      if (aw >= 2 && ah >= 2) {
        const u32 akey = 0x92000000u ^ (static_cast<u32>(dir) << 20) ^
                         (static_cast<u32>(aw) << 10) ^ static_cast<u32>(ah);
        if (const AtlasEntry* ae = get_or_paint_shape_arg(akey, aw, ah, paint_pad_arm, &dir)) {
          push_atlas_entry(ae, v.on_x(x0), v.on_y(y0), static_cast<f32>(aw), static_cast<f32>(ah),
                           rgb_to_gpu(kNormalRgb, kHeldAlpha));
        }
      }
    } else {
      light_pic_spot(v, geom.dpad[dir]);
    }
  }
}

void draw_pic_bands(const InputCtx& c, const PicView& v) noexcept {
  const f32 k = v.k;
  const f32 bx0 = kProBandBox.x0, by0 = kProBandBox.y0, bx1 = kProBandBox.x1, by1 = kProBandBox.y1;
  for (int side = 0; side < 2; ++side) {
    const u32 bit = side == 0 ? btn::L : btn::R;
    if ((c.pad.buttons & bit) == 0) continue;
    const i32 bw = static_cast<i32>((bx1 - bx0) * k + 1.5f);
    const i32 bh = static_cast<i32>((by1 - by0) * k + 1.5f);
    if (bw >= 2 && bh >= 2) {
      const BandPaintArg barg{bx0, by0, k, side == 1};
      const f32 left = side ? (kCtrlPicW - bx1) : bx0;
      const u32 bkey = 0x93000000u ^ (static_cast<u32>(side) << 20) ^
                       (static_cast<u32>(bw) << 10) ^ static_cast<u32>(bh);
      if (const AtlasEntry* ae = get_or_paint_shape_arg(bkey, bw, bh, paint_pad_band, &barg)) {
        push_atlas_entry(ae, v.on_x(left), v.on_y(by0), static_cast<f32>(bw),
                         static_cast<f32>(bh), rgb_to_gpu(kNormalRgb, kHeldAlpha));
      }
    }
  }
}

// Shoulder glyphs above the picture: ZL/ZR always, and L/R when not drawn as bands.
void draw_pic_shoulders(const InputCtx& c, const PicView& v) noexcept {
  const CtrlPictureGeom& geom = v.geom;
  const i32 gem = c.gem;
  const RasterGlyph* zl_g = game_font_glyph(FontFace::Glyphs, glyph::kBtnZL, gem);
  const f32 step = zl_g ? static_cast<f32>(zl_g->w) * 1.15f : static_cast<f32>(gem) * 0.8f;
  const f32 gy = c.iy + v.shoulder_row * 0.5f + c.sc;
  for (int side = 0; side < 2; ++side) {
    const u32 in_bit = side ? btn::R : btn::L;
    const u32 out_bit = side ? btn::ZR : btn::ZL;
    const u32 in_cp = side ? glyph::kBtnR : glyph::kBtnL;
    const u32 out_cp = side ? glyph::kBtnZR : glyph::kBtnZL;
    const f32 sx = v.on_x(static_cast<f32>(geom.shoulder[side]));
    f32 ox = geom.bands ? sx : (sx + (side ? step : -step));
    if (ox - step * 0.5f < v.area_x) ox = v.area_x + step * 0.5f;
    if (ox + step * 0.5f > v.area_x + v.area_w) ox = v.area_x + v.area_w - step * 0.5f;
    if (!geom.bands) {
      draw_gz_centred_glyph(in_cp, gem, sx, gy,
                            rgb_to_gpu(kNormalRgb, c.pad.show_buttons && (c.pad.buttons & in_bit) ? 1.0f : 0.38f));
    }
    draw_gz_centred_glyph(out_cp, gem, ox, gy,
                          rgb_to_gpu(kNormalRgb, c.pad.show_buttons && (c.pad.buttons & out_bit) ? 1.0f : 0.38f));
  }
}

// Lit held buttons on the controller picture.
void draw_pic_buttons(const InputCtx& c, const PicView& v) noexcept {
  const CtrlPictureGeom& geom = v.geom;
  const u32 buttons = c.pad.buttons;
  constexpr u32 kAbxyBits[4] = {btn::A, btn::B, btn::X, btn::Y};
  for (int i = 0; i < 4; ++i) {
    if ((buttons & kAbxyBits[i]) != 0)
      light_pic_spot(v, geom.abxy[i]);
  }
  if ((buttons & btn::Minus) != 0) light_pic_spot(v, geom.minus);
  if ((buttons & btn::Plus) != 0) light_pic_spot(v, geom.plus);

  draw_pic_dpad(c, v);
  if (geom.bands) draw_pic_bands(c, v);
}

// Stick readouts "%d, %d" centered under each shown stick (or side-by-side if close).
void draw_pic_readouts(const InputCtx& c, const PicView& v, f32 readouts_top) noexcept {
  const CtrlPictureGeom& geom = v.geom;
  const i32 em = c.em;
  const f32 base = static_cast<f32>(static_cast<i32>(readouts_top + kInputCellHt * c.sc * 0.5f) +
                                    game_font_ascent(FontFace::Regular, em) / 2);
  const f32 widest = measure_text("-100, -100", FontFace::Regular, em);
  const f32 gap = static_cast<f32>(em) * 1.2f;
  f32 at[2] = {v.on_x(geom.stick_x[0]), v.on_x(geom.stick_x[1])};
  if (c.pad.show_lstick && c.pad.show_rstick && at[1] - at[0] < widest + gap) {
    const f32 mid = v.on_x(static_cast<f32>(geom.crop[0] + geom.crop[2]) * 0.5f);
    at[0] = mid - (widest + gap) * 0.5f;
    at[1] = mid + (widest + gap) * 0.5f;
  }
  const bool show_s[2] = {c.pad.show_lstick, c.pad.show_rstick};
  for (int s = 0; s < 2; ++s) {
    if (!show_s[s]) continue;
    FixedString<16> txt;
    txt.cat(c.sticks[2 * s], ", ", c.sticks[2 * s + 1]);
    const f32 tw = measure_text(txt, FontFace::Regular, em);
    f32 left = at[s] - tw * 0.5f;
    if (at[s] - widest * 0.5f < v.area_x)
      left = v.area_x;
    else if (at[s] + widest * 0.5f > v.area_x + v.area_w)
      left = v.area_x + v.area_w - tw;
    push_run(left, base, txt, FontFace::Regular, em, rgb_to_gpu(kLogRgb, 1.0f));
  }
}

void draw_input_picture(const InputCtx& c, f32 readouts_top) noexcept {
  const f32 sc = c.sc;
  const CtrlPictureGeom& geom = kCtrlPics[static_cast<usize>(c.dev)];
  const f32 shoulder_row = kInputCellHt * sc;
  const f32 area_x = c.ix + kInputCellW * sc;
  const f32 area_w = c.iw - 2.0f * kInputCellW * sc;
  const f32 area_y = c.iy + shoulder_row + 2.0f * sc;
  const f32 area_h = readouts_top - area_y - sc;
  const f32 cw = static_cast<f32>(geom.crop[2] - geom.crop[0]);
  const f32 ch = static_cast<f32>(geom.crop[3] - geom.crop[1]);
  const f32 k = (area_w / cw < area_h / ch) ? (area_w / cw) : (area_h / ch);
  const f32 px = area_x + (area_w - cw * k) * 0.5f;
  const f32 py = area_y + (area_h - ch * k) * 0.5f;
  const PicView v{geom, k, px, py, area_x, area_w, shoulder_row};

  // Base controller picture.
  const f32 pic_st[4] = {
      static_cast<f32>(geom.crop[0]) / kCtrlPicW,
      static_cast<f32>(geom.crop[1]) / kCtrlPicH,
      static_cast<f32>(geom.crop[2]) / kCtrlPicW,
      static_cast<f32>(geom.crop[3]) / kCtrlPicH,
  };
  push_ctrl_image(c.dev, px, py, cw * k, ch * k, pic_st, GpuColor{1.0f, 1.0f, 1.0f, 1.0f});

  draw_pic_sticks(c, v);
  if (c.pad.show_buttons) draw_pic_buttons(c, v);
  draw_pic_shoulders(c, v);  // unlit while the buttons aren't shown
  draw_pic_readouts(c, v, readouts_top);
}

// --- 3b. Fallback controller view (when controller pictures aren't cached) ---------------------

// Glyph-based fallback button layout.
void draw_fallback_buttons(const InputCtx& c, f32 ox, f32 oy) noexcept {
  const InputDisplayFrame& pad = c.pad;
  const f32 sc = c.sc;
  const i32 gem = c.gem;
  constexpr struct { u32 bit; f32 col; f32 row; u32 cp; } kPadGlyphs[] = {
      {btn::ZL, 2.0f, 0.5f, glyph::kBtnZL},    {btn::L, 4.5f, 0.5f, glyph::kBtnL},
      {btn::R, 16.5f, 0.5f, glyph::kBtnR},     {btn::ZR, 19.0f, 0.5f, glyph::kBtnZR},
      {btn::Minus, 8.5f, 2.5f, glyph::kMinus}, {btn::Plus, 12.5f, 2.5f, glyph::kPlus},
      {btn::X, 16.5f, 2.5f, glyph::kBtnX},     {btn::Y, 14.5f, 3.5f, glyph::kBtnY},
      {btn::A, 18.5f, 3.5f, glyph::kBtnA},     {btn::B, 16.5f, 4.5f, glyph::kBtnB},
  };
  for (const auto& b : kPadGlyphs) {
    draw_centred_glyph(b.cp, gem, ox + b.col * kInputCellW * sc, oy + b.row * kInputCellHt * sc,
                       rgb_to_gpu(kNormalRgb, (pad.buttons & b.bit) ? 1.0f : 0.38f), c.shadow);
  }
  // D-pad glyph + lit held arms.
  const f32 dx = ox + 64.0f * sc;
  const f32 dy = oy + 56.0f * sc;
  const u32 dmask = btn::DUp | btn::DDown | btn::DLeft | btn::DRight;
  if ((pad.buttons & dmask) == 0) {
    draw_centred_glyph(glyph::kDpad, gem * 2, dx, dy, rgb_to_gpu(kNormalRgb, 0.38f), c.shadow);
  } else {
    constexpr std::pair<u32, u32> kArms[4] = {{btn::DUp, glyph::kDpadUp},
                                              {btn::DDown, glyph::kDpadDown},
                                              {btn::DLeft, glyph::kDpadLeft},
                                              {btn::DRight, glyph::kDpadRight}};
    for (const auto& [bit, cp] : kArms)
      if (pad.buttons & bit)
        draw_centred_glyph(cp, gem * 2, dx, dy, rgb_to_gpu(kNormalRgb, 1.0f), c.shadow);
  }
}

void draw_fallback_sticks(const InputCtx& c, f32 ox, f32 oy) noexcept {
  const f32 sc = c.sc;
  constexpr f32 kFallbackSticks[2][2] = {{36.0f, 36.0f}, {96.0f, 56.0f}};
  constexpr u32 kClickBit[2] = {btn::L3, btn::R3};
  for (int k = 0; k < 2; ++k) {
    const f32 cx = kFallbackSticks[k][0], cy = kFallbackSticks[k][1];
    if ((c.pad.buttons & kClickBit[k]) != 0)
      draw_disc(ox + cx * sc, oy + cy * sc, 10.0f * sc, rgb_to_gpu(kNormalRgb, 0.30f));
    draw_mini_shape(0, false, ox, oy, cx - 10.0f, cy - 10.0f, cx + 10.0f, cy + 10.0f, sc,
                    rgb_to_gpu(kNormalRgb, 0.55f), c.shadow);
    const f32 sx = ox + (cx + static_cast<f32>(c.sticks[2 * k]) * 7.0f / 100.0f) * sc;
    const f32 sy = oy + (cy - static_cast<f32>(c.sticks[2 * k + 1]) * 7.0f / 100.0f) * sc;
    draw_disc(sx, sy, 2.3f * sc, rgb_to_gpu(kNormalRgb, 1.0f));
  }
}

void draw_fallback_readouts(const InputCtx& c, f32 ox, f32 readouts_top) noexcept {
  const f32 sc = c.sc;
  const f32 ty = readouts_top + (kInputCellHt * sc - static_cast<f32>(c.em)) * 0.5f;
  if (c.pad.show_lstick) {
    FixedString<20> buf("L");
    buf.cat(Pad{c.sticks[0], 4}, Pad{c.sticks[1], 4});
    push_text(ox + 1.0f * kInputCellW * sc, ty, buf, FontFace::Regular, c.em,
              rgb_to_gpu(kLogRgb, 1.0f));
  }
  if (c.pad.show_rstick) {
    FixedString<20> buf("R");
    buf.cat(Pad{c.sticks[2], 4}, Pad{c.sticks[3], 4});
    push_text(ox + 11.0f * kInputCellW * sc, ty, buf, FontFace::Regular, c.em,
              rgb_to_gpu(kLogRgb, 1.0f));
  }
}

void draw_input_fallback(const InputCtx& c, f32 readouts_top) noexcept {
  const f32 ox = c.ix + kInputCellW * c.sc;
  const f32 oy = c.iy + (kInputTextTop + 1.0f) * c.sc;
  if (c.pad.show_buttons) draw_fallback_buttons(c, ox, oy);
  draw_fallback_sticks(c, ox, oy);
  draw_fallback_readouts(c, ox, readouts_top);
}

}  // namespace

void draw_input_display_at_gpu(const InputDisplayFrame& pad, f32 x, f32 y, f32 band_w, f32 band_h,
                               f32 fp_px, f32 band_sc, f32 opacity) noexcept {
  const f32 sc = input_display_scale(pad, fp_px);
  const int dev = pad.controller <= 2 ? static_cast<int>(pad.controller) : 0;
  const bool have_pic = (pad.style == InputDisplayStyle::Pro) && ctrl_tex_ready(dev);
  if (pad.show_background)
    draw_band(x, y, band_w, band_h, 12.0f * band_sc, 16.0f * band_sc, 0.0f, 0.0f, opacity);
  // gz's grid inside the band: 14 and 18 font pixels at the sides in the band's scale, one above in
  // its own
  const f32 in_l = pad.show_background ? static_cast<f32>(static_cast<i32>(14.0f * band_sc + 0.5f)) : 0.0f;
  const f32 in_t = pad.show_background ? static_cast<f32>(static_cast<i32>(sc + 0.5f)) : 0.0f;
  const f32 in_w = pad.show_background ? static_cast<f32>(static_cast<i32>(32.0f * band_sc + 0.5f)) : 0.0f;

  const i32 em_raw = static_cast<i32>(kInputCellHt * kInputTextFill * sc + 0.5f);
  const i32 em = em_raw > 7 ? em_raw : 7;
  const InputCtx c{
      pad,
      sc,
      dev,
      have_pic,
      x + in_l,
      y + in_t,
      band_w - in_w,
      {
          pad.show_lstick ? stick_percent(pad.lx) : 0,
          pad.show_lstick ? stick_percent(pad.ly) : 0,
          pad.show_rstick ? stick_percent(pad.rx) : 0,
          pad.show_rstick ? stick_percent(pad.ry) : 0,
      },
      em,
      static_cast<i32>(static_cast<f32>(em) * 1.5f),
      !pad.show_background,
  };

  if (pad.style == InputDisplayStyle::Row) {
    draw_input_row(c);
  } else if (pad.style == InputDisplayStyle::Minimal) {
    draw_input_minimal(c);
  } else {
    const i32 su = static_cast<i32>(sc * static_cast<f32>(kScaleOne) + 0.5f);
    const f32 readouts_top = c.iy + static_cast<f32>(kPadReadoutsFp * su / kScaleOne);
    if (have_pic)
      draw_input_picture(c, readouts_top);
    else
      draw_input_fallback(c, readouts_top);
  }
}

}  // namespace gz::render::gpu
