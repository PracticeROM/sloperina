#include <array>

#include "render/gpu/gpu_state.hpp"
#include "render/ui_curves.hpp"

namespace gz::render {

using namespace gz::render::gpu;
using namespace gz::render::gpu::detail;
using namespace gz::render::theme;  // the UI palette

namespace gpu {

namespace detail {

f32 clip_z(f32 d) noexcept {
  const bool gl = !g.depth_mode || g.depth_mode(g_dev) == kDepthModeNearIsMinusW;
  return gl ? 2.0f * d - 1.0f : d;
}

}  // namespace detail

namespace {

// Puts `q` in its colour's layer, in white with the colour's alpha; false when all the frame's
// layer colours are taken by other colours.
bool into_layer(Quad& q, GpuColor col, bool scene) noexcept {
  usize k = 0;
  while (k < g_n_layer_colours &&
         (g_layer_colours[k].r != col.r || g_layer_colours[k].g != col.g ||
          g_layer_colours[k].b != col.b || g_layer_scene[k] != scene))
    ++k;
  if (k == kLayerColours)
    return false;
  if (k == g_n_layer_colours) {
    g_layer_scene[k] = scene;
    g_layer_colours[g_n_layer_colours++] = col;
  }
  q.layer = static_cast<u8>(k);
  q.scene = scene;
  for (auto& c : q.c)
    c = GpuColor{1.0f, 1.0f, 1.0f, col.a};
  return true;
}

}  // namespace

usize quad_count() noexcept { return g_n_quads; }

void push_quad(const Quad& q) noexcept {
  if (g_n_quads < kFrameQuads)
    g_quads[g_n_quads++] = q;
}

bool icon_is_uploaded(i32 slot) noexcept {
  return slot >= 0 && slot < kIconAtlasSlots && g_icon_uploaded[static_cast<usize>(slot)];
}

bool ctrl_tex_ready(int dev) noexcept {
  return dev >= 0 && dev < 3 && g_ctrl_ok[dev];
}

namespace {
constinit f32 g_quad_scale = 1.0f, g_scale_x = 0.0f, g_scale_y = 0.0f;
}  // namespace

void set_quad_scale(f32 s, f32 ox, f32 oy) noexcept {
  g_quad_scale = s;
  g_scale_x = ox;
  g_scale_y = oy;
}

Quad make_quad(f32 x, f32 y, f32 w, f32 h, GpuColor c) noexcept {
  if (g_quad_scale != 1.0f) {
    x = g_scale_x + (x - g_scale_x) * g_quad_scale;
    y = g_scale_y + (y - g_scale_y) * g_quad_scale;
    w *= g_quad_scale;
    h *= g_quad_scale;
  }
  Quad q{};
  q.x = x;
  q.y = y;
  q.w = w;
  q.h = h;
  for (auto& qc : q.c)
    qc = c;
  return q;
}

void push_rect_corners(f32 x, f32 y, f32 w, f32 h, const GpuColor c[4]) noexcept {
  if (w <= 0.0f || h <= 0.0f || g_n_quads >= kFrameQuads)
    return;
  Quad& q = g_quads[g_n_quads++];
  q = make_quad(x, y, w, h, c[0]);
  for (int i = 1; i < 4; ++i)
    q.c[i] = c[i];
}

// Border of thickness `t` inside (x, y, w, h): top, bottom, then full-height left/right (corners
// overlap, which matters for translucent colours).
void push_rect_outline(f32 x, f32 y, f32 w, f32 h, f32 t, GpuColor c) noexcept {
  push_rect(x, y, w, t, c);
  push_rect(x, y + h - t, w, t, c);
  push_rect(x, y, t, h, c);
  push_rect(x + w - t, y, t, h, c);
}

void push_rect_alphas(f32 x, f32 y, f32 w, f32 h, u32 rgb, const std::array<f32, 4>& alpha) noexcept {
  const GpuColor c[4] = {rgb_to_gpu(rgb, alpha[0]), rgb_to_gpu(rgb, alpha[1]), rgb_to_gpu(rgb, alpha[2]),
                         rgb_to_gpu(rgb, alpha[3])};
  push_rect_corners(x, y, w, h, c);
}

void push_rect(f32 x, f32 y, f32 w, f32 h, GpuColor c) noexcept {
  const GpuColor corners[4] = {c, c, c, c};
  push_rect_corners(x, y, w, h, corners);
}

// Soft-edged dark band with smoothstep alpha fade on all four sides.
void draw_band(f32 x, f32 y, f32 w, f32 h, f32 fl, f32 fr, f32 ft, f32 fb, f32 alpha) noexcept {
  constexpr int kN = kFadeRampStops;
  f32 xs[kN]{}, ax[kN]{}, ys[kN]{}, ay[kN]{};
  fade_ramp(xs, ax, x, x + w, fl, fr);
  fade_ramp(ys, ay, y, y + h, ft, fb);
  for (int j = 0; j + 1 < kN; ++j) {
    for (int i = 0; i + 1 < kN; ++i) {
      if (xs[i + 1] <= xs[i] || ys[j + 1] <= ys[j])
        continue;
      const std::array<f32, 4> a = {alpha * ax[i] * ay[j], alpha * ax[i + 1] * ay[j],
                                    alpha * ax[i] * ay[j + 1], alpha * ax[i + 1] * ay[j + 1]};
      if (a[0] + a[1] + a[2] + a[3] > 0.001f)
        push_rect_alphas(xs[i], ys[j], xs[i + 1] - xs[i], ys[j + 1] - ys[j], kBandDarkRgb, a);
    }
  }
}

// Horizontal strip that fades smoothly to 0 at its left (`fl_frac`) and right (`fr_frac`) ends.
void draw_faded_strip(f32 x0, f32 x1, f32 y, f32 h, f32 fl_frac, f32 fr_frac, u32 rgb,
                      f32 alpha) noexcept {
  const f32 w = x1 - x0;
  if (w <= 0.0f || h <= 0.0f)
    return;
  const f32 fl = w * fl_frac;
  const f32 fr = w * fr_frac;
  constexpr int kN = kFadeRampStops;
  f32 xs[kN]{}, ax[kN]{};
  fade_ramp(xs, ax, x0, x1, fl, fr);
  for (int i = 0; i + 1 < kN; ++i) {
    if (xs[i + 1] <= xs[i])
      continue;
    const f32 a0 = alpha * ax[i], a1 = alpha * ax[i + 1];
    push_rect_alphas(xs[i], y, xs[i + 1] - xs[i], h, rgb, {a0, a1, a0, a1});
  }
}

bool scene_depth_active() noexcept { return g_frame_depth != nullptr; }

bool link_depth_active() noexcept { return g_frame_depth != nullptr && g_frame_link.has_value(); }

void set_world_view(const Mat44& vp) noexcept {
  const f32 k = clip_z(1.0f) - clip_z(0.0f);
  const f32 c0 = clip_z(0.0f);
  f32 m[4][4]{};
  for (int col = 0; col < 4; ++col) {
    m[0][col] = vp.m[0][col];
    m[1][col] = vp.m[1][col];
    m[3][col] = vp.m[3][col];
    m[2][col] = k * vp.m[2][col] + c0 * vp.m[3][col];
  }
  const f32 z_ahead = m[2][0] * m[3][0] + m[2][1] * m[3][1] + m[2][2] * m[3][2];
  m[2][3] -= z_ahead * kFaceNearer;
  for (int col = 0; col < 4; ++col)
    for (int row = 0; row < 4; ++row)
      g_world[col * 4 + row] = m[row][col];
}

void push_line_tested(f32 x0, f32 y0, f32 d0, f32 x1, f32 y1, f32 d1, f32 width, GpuColor col,
                      bool scene) noexcept {
  const usize before = g_n_quads;
  push_line(x0, y0, x1, y1, width, col);
  if (g_n_quads == before || !g_frame_depth)
    return;
  Quad& q = g_quads[g_n_quads - 1];
  if (!into_layer(q, col, scene))
    return;
  const f32 z0 = clip_z(d0);
  const f32 z1 = clip_z(d1);
  q.m20 = (z1 - z0) / q.w;
  q.z = z0;
  q.depth_tested = true;
}

void push_world_face(Vec3 corner, Vec3 u, Vec3 v, bool triangle, GpuColor col,
                     bool scene) noexcept {
  const f32 w = fast_sqrtf(u.x * u.x + u.y * u.y + u.z * u.z);
  const f32 h = fast_sqrtf(v.x * v.x + v.y * v.y + v.z * v.z);
  if (!g_frame_depth || g_n_quads >= kFrameQuads || w < 1e-4f || h < 1e-4f || col.a <= 0.001f)
    return;
  Quad q{};
  if (!into_layer(q, col, scene))
    return;
  q.custom_xform = true;
  q.x = corner.x;
  q.y = corner.y;
  q.z = corner.z;
  q.m00 = u.x / w;
  q.m01 = v.x / h;
  q.m10 = u.y / w;
  q.m11 = v.y / h;
  q.m20 = u.z / w;
  q.m21 = v.z / h;
  q.w = w;
  q.h = h;
  q.depth_tested = true;
  q.world = true;
  q.triangle = triangle;
  g_quads[g_n_quads++] = q;
}

}  // namespace gpu

}  // namespace gz::render
