#include <algorithm>

#include "render/overlay3d.hpp"

#include "platform/libc_imports.hpp"

namespace gz::render {

namespace {
constinit TripleBuffer<Overlay3DList> g_overlay3d_channel{};
constexpr f32 kNearClipW = 0.05f;
}  // namespace

TripleBuffer<Overlay3DList>& overlay3d_channel() noexcept { return g_overlay3d_channel; }

namespace {

constexpr u8 line_rank(OverlaySource s) noexcept { return static_cast<u8>(s); }

// The faces' order: void out, guard vision, interaction ranges, hitboxes, the trail (and any other),
// then the void areas.
constexpr u8 face_rank(OverlaySource s) noexcept {
  switch (s) {
    case OverlaySource::VoidMap:
      return 0;
    case OverlaySource::Guards:
      return 1;
    case OverlaySource::Interact:
      return 2;
    case OverlaySource::Hitboxes:
      return 3;
    case OverlaySource::Walls:
      return 5;
    default:
      return 4;
  }
}

// Puts what was added since the list was last in order in its place: after the earlier and equal
// sources' items, in the order added, and before the later sources'.
template <typename T, usize N>
void put_in_order(FixedVec<T, N>& v, usize later, usize evict, usize from) noexcept {
  T* const at = v.begin();
  T* const end = v.end();
  std::reverse(at + evict, at + from);
  std::rotate(at + evict, at + from, end);
  std::rotate(at + later, at + evict, end);
}

template <typename T, usize N>
usize later_than(const FixedVec<T, N>& v, u8 rank) noexcept {
  usize later = v.size();
  while (later > 0 && v[later - 1].rank > rank)
    --later;
  return later;
}

// The part of the line from a to b (clip space) where f(c) >= 0, f linear; false if there is none.
template <typename F>
bool clip_by(Vec4& a, Vec4& b, F f) noexcept {
  const f32 fa = f(a), fb = f(b);
  if (fa < 0.0f && fb < 0.0f)
    return false;
  if (fa < 0.0f || fb < 0.0f) {
    const f32 t = fa / (fa - fb);
    const Vec4 cut{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t,
                   a.w + (b.w - a.w) * t};
    (fa < 0.0f ? a : b) = cut;
  }
  return true;
}

}  // namespace

bool line_on_picture(const Mat44& vp, Vec3 a, Vec3 b) noexcept {
  Vec4 ca = vp.mul({a.x, a.y, a.z, 1.0f});
  Vec4 cb = vp.mul({b.x, b.y, b.z, 1.0f});
  // The near plane (depth 0) and 0.05 ahead of the camera, whichever is farther.
  if (!clip_by(ca, cb, [](const Vec4& c) noexcept { return c.w - kNearClipW; }) ||
      !clip_by(ca, cb, [](const Vec4& c) noexcept { return c.z; }))
    return false;
  // Liang-Barsky against the picture, -1..1 each way.
  const f32 x0 = ca.x / ca.w, y0 = ca.y / ca.w, x1 = cb.x / cb.w, y1 = cb.y / cb.w;
  const f32 dx = x1 - x0, dy = y1 - y0;
  const f32 p[4] = {-dx, dx, -dy, dy};
  const f32 q[4] = {x0 + 1.0f, 1.0f - x0, y0 + 1.0f, 1.0f - y0};
  f32 t0 = 0.0f, t1 = 1.0f;
  for (int i = 0; i < 4; ++i) {
    if (p[i] == 0.0f) {
      if (q[i] < 0.0f)
        return false;
      continue;
    }
    const f32 r = q[i] / p[i];
    if (p[i] < 0.0f) {
      if (r > t1)
        return false;
      if (r > t0)
        t0 = r;
    } else {
      if (r < t0)
        return false;
      if (r < t1)
        t1 = r;
    }
  }
  return true;
}

template <typename T, usize N>
bool Overlay3D::add(FixedVec<T, N>& v, Pending& p, const T& item) noexcept {
  if (v.push_back(item))
    return true;
  if (p.evict <= p.later)
    return false;
  v[--p.evict] = item;
  return true;
}

void Overlay3D::set_source(OverlaySource source) noexcept {
  auto& lines = list_.lines;
  auto& tris = list_.tris;
  put_in_order(lines, lines_at_.later, lines_at_.evict, lines_at_.from);
  put_in_order(tris, tris_at_.later, tris_at_.evict, tris_at_.from);
  if (lines.full()) {
    // The void areas whose outline began after the list was full.
    const u8 walls = line_rank(OverlaySource::Walls);
    usize others = lines.size();
    while (others > 0 && lines[others - 1].rank == walls)
      --others;
    const usize room = kMaxOverlayLines - others;
    usize i = tris.size();
    while (i > 0 && tris[i - 1].rank == face_rank(OverlaySource::Walls))
      --i;
    for (; i < tris.size(); ++i) {
      if (tris[i].mark >= room) {
        tris.truncate(i);
        break;
      }
    }
  }
  source_ = source;
  lines_at_ = {later_than(lines, line_rank(source)), lines.size(), lines.size()};
  tris_at_ = {later_than(tris, face_rank(source)), tris.size(), tris.size()};
}

void Overlay3D::line(Vec3 a, Vec3 b, u32 rgba, bool depth_test, f32 width, bool xray) noexcept {
  if (!list_.has_camera || !line_on_picture(list_.view_proj, a, b))
    return;
  const OverlayLine l{a, b, rgba, width, depth_test, xray, hit_, line_rank(source_)};
  if (add(list_.lines, lines_at_, l) && source_ == OverlaySource::Walls)
    ++walls_lines_;
}

void Overlay3D::tri(Vec3 a, Vec3 b, Vec3 c, u32 rgba, bool depth_test, bool xray) noexcept {
  add(list_.tris, tris_at_,
      OverlayTri{a, b, c, rgba, depth_test, xray, false, hit_, face_rank(source_), group_mark_});
}

void Overlay3D::quad(Vec3 a, Vec3 b, Vec3 /*c*/, Vec3 d, u32 rgba, bool depth_test,
                     bool xray) noexcept {
  add(list_.tris, tris_at_,
      OverlayTri{a, b, d, rgba, depth_test, xray, true, hit_, face_rank(source_), group_mark_});
}

void Overlay3D::box(Vec3 lo, Vec3 hi, u32 rgba, bool depth_test, f32 width, bool xray) noexcept {
  const Vec3 c[8] = {
      {lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z},
      {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z},
  };
  constexpr int edges[12][2] = {
      {0, 1}, {1, 2}, {2, 3}, {3, 0},
      {4, 5}, {5, 6}, {6, 7}, {7, 4},
      {0, 4}, {1, 5}, {2, 6}, {3, 7},
  };
  for (const auto& e : edges)
    line(c[e[0]], c[e[1]], rgba, depth_test, width, xray);
}

void Overlay3D::ring(Vec3 center, f32 radius, u32 segments, u32 rgba, bool depth_test, f32 width,
                     bool xray) noexcept {
  if (segments < 3)
    segments = 3;
  if (segments > 64)
    segments = 64;
  for (u32 i = 0; i < segments; ++i) {
    const f32 a0 = (2.0f * kPi * static_cast<f32>(i)) / static_cast<f32>(segments);
    const f32 a1 = (2.0f * kPi * static_cast<f32>(i + 1)) / static_cast<f32>(segments);
    const Vec3 p0{center.x + cosf(a0) * radius, center.y, center.z + sinf(a0) * radius};
    const Vec3 p1{center.x + cosf(a1) * radius, center.y, center.z + sinf(a1) * radius};
    line(p0, p1, rgba, depth_test, width, xray);
  }
}

void Overlay3D::beam(Vec3 base, f32 radius, f32 height, u32 rgba, bool depth_test, f32 width,
                     bool xray) noexcept {
  ring(base, radius, 16, rgba, depth_test, width, xray);
  line(base, {base.x, base.y + height, base.z}, rgba, depth_test, width, xray);
}

void Overlay3D::bar(const OverlayBar& b) noexcept { (void)list_.bars.push_back(b); }

void Overlay3D::label(Vec3 pos, std::string_view text, u32 rgba) noexcept {
  OverlayLabel l{};
  l.pos = pos;
  l.rgba = rgba;
  l.text.assign(text);
  (void)list_.labels.push_back(l);
}

std::optional<Vec2> project_world_point(const Mat44& vp, Vec3 world, i32 screen_w,
                                        i32 screen_h) noexcept {
  const Vec4 clip = vp.mul({world.x, world.y, world.z, 1.0f});
  if (clip.w <= 0.001f)
    return std::nullopt;
  const f32 inv_w = 1.0f / clip.w;
  const f32 ndc_x = clip.x * inv_w;
  const f32 ndc_y = clip.y * inv_w;
  const f32 px = (ndc_x * 0.5f + 0.5f) * static_cast<f32>(screen_w);
  const f32 py = (0.5f - ndc_y * 0.5f) * static_cast<f32>(screen_h);
  return Vec2{px, py};
}

std::optional<ProjectedLine> clip_and_project_line(const Mat44& vp, Vec3 a, Vec3 b, i32 screen_w,
                                                   i32 screen_h) noexcept {
  Vec4 ca = vp.mul({a.x, a.y, a.z, 1.0f});
  Vec4 cb = vp.mul({b.x, b.y, b.z, 1.0f});
  if (ca.w < kNearClipW && cb.w < kNearClipW)
    return std::nullopt;
  if (ca.w < kNearClipW) {
    const f32 t = (kNearClipW - ca.w) / (cb.w - ca.w);
    ca = {ca.x + (cb.x - ca.x) * t, ca.y + (cb.y - ca.y) * t, ca.z + (cb.z - ca.z) * t, kNearClipW};
  } else if (cb.w < kNearClipW) {
    const f32 t = (kNearClipW - cb.w) / (ca.w - cb.w);
    cb = {cb.x + (ca.x - cb.x) * t, cb.y + (ca.y - cb.y) * t, cb.z + (ca.z - cb.z) * t, kNearClipW};
  }
  const f32 inv_a = 1.0f / ca.w;
  const f32 inv_b = 1.0f / cb.w;
  const f32 sw = static_cast<f32>(screen_w);
  const f32 sh = static_cast<f32>(screen_h);
  return ProjectedLine{
      .a = {(ca.x * inv_a * 0.5f + 0.5f) * sw, (0.5f - ca.y * inv_a * 0.5f) * sh},
      .b = {(cb.x * inv_b * 0.5f + 0.5f) * sw, (0.5f - cb.y * inv_b * 0.5f) * sh},
      .za = ca.z * inv_a,
      .zb = cb.z * inv_b,
      .wa = ca.w,
      .wb = cb.w,
      .near = ca.w < cb.w ? ca.w : cb.w,
  };
}

namespace {

// Picture x, y (0..1, y down) and depth of a world point; nullopt when it is behind `kNearW`.
std::optional<std::array<f32, 3>> on_picture(const Mat44& vp, Vec3 p) noexcept {
  constexpr f32 kNearW = 0.05f;
  const Vec4 c = vp.mul({p.x, p.y, p.z, 1.0f});
  if (c.w < kNearW)
    return std::nullopt;
  const f32 inv = 1.0f / c.w;
  return std::array<f32, 3>{c.x * inv * 0.5f + 0.5f, 0.5f - c.y * inv * 0.5f, c.z * inv};
}

// The plane through three picture points (x, y, depth) as depth = g[0] x + g[1] y + g[2].
std::optional<std::array<f32, 3>> plane_through(const std::array<f32, 3> (&p)[3]) noexcept {
  const f32 ax = p[1][0] - p[0][0], ay = p[1][1] - p[0][1], ad = p[1][2] - p[0][2];
  const f32 bx = p[2][0] - p[0][0], by = p[2][1] - p[0][1], bd = p[2][2] - p[0][2];
  const f32 det = ax * by - ay * bx;
  if (det > -1e-9f && det < 1e-9f)
    return std::nullopt;
  std::array<f32, 3> g{};
  g[0] = (ad * by - ay * bd) / det;
  g[1] = (ax * bd - ad * bx) / det;
  g[2] = p[0][2] - g[0] * p[0][0] - g[1] * p[0][1];
  return g;
}

// The plane through o, o + u and o + v as a depth plane on the picture.
std::optional<std::array<f32, 3>> depth_plane(const Mat44& vp, Vec3 o, Vec3 u, Vec3 v) noexcept {
  const auto a = on_picture(vp, o);
  const auto b = on_picture(vp, o + u);
  const auto c = on_picture(vp, o + v);
  if (!a || !b || !c)
    return std::nullopt;
  const std::array<f32, 3> pts[3] = {*a, *b, *c};
  return plane_through(pts);
}

}  // namespace

std::optional<OverlayLinkBox> link_box_on_picture(const Mat44& vp, Vec3 feet, f32 radius,
                                                  f32 top) noexcept {
  constexpr f32 kFeet = 0.04f;  // the ground under him is this much below his drawn position
  auto level = [](f32 x, f32 z) noexcept -> std::optional<Vec3> {
    const f32 len = fast_sqrtf(x * x + z * z);
    if (len < 1e-4f)
      return std::nullopt;
    return Vec3{x / len, 0.0f, z / len};
  };
  const auto right = level(vp.m[0][0], vp.m[0][2]);
  const auto ahead = level(vp.m[3][0], vp.m[3][2]);
  if (!right || !ahead)
    return std::nullopt;
  const Vec3 up{0.0f, 1.0f, 0.0f};
  OverlayLinkBox box{1.0f, 1.0f, 0.0f, 0.0f};
  for (int c = 0; c < 8; ++c) {
    const f32 sr = (c & 1) ? radius : -radius;
    const f32 sa = (c & 2) ? radius : -radius;
    const f32 h = (c & 4) ? top : kFeet;
    const auto p = on_picture(vp, {feet.x + sr * right->x + sa * ahead->x, feet.y + h,
                                   feet.z + sr * right->z + sa * ahead->z});
    if (!p)
      return std::nullopt;
    box.x0 = (*p)[0] < box.x0 ? (*p)[0] : box.x0;
    box.x1 = (*p)[0] > box.x1 ? (*p)[0] : box.x1;
    box.y0 = (*p)[1] < box.y0 ? (*p)[1] : box.y0;
    box.y1 = (*p)[1] > box.y1 ? (*p)[1] : box.y1;
  }
  box.x0 = std::clamp(box.x0, 0.0f, 1.0f);
  box.y0 = std::clamp(box.y0, 0.0f, 1.0f);
  box.x1 = std::clamp(box.x1, 0.0f, 1.0f);
  box.y1 = std::clamp(box.y1, 0.0f, 1.0f);
  if (box.x1 <= box.x0 || box.y1 <= box.y0)
    return std::nullopt;
  const Vec3 front = feet - *ahead * radius;
  const Vec3 back = feet + *ahead * radius;
  const Vec3 floor{feet.x, feet.y + kFeet, feet.z};
  const auto pf = depth_plane(vp, front, *right, up);
  const auto pb = depth_plane(vp, back, *right, up);
  const auto pg = depth_plane(vp, floor, *right, *ahead);
  if (!pf || !pb || !pg)
    return std::nullopt;
  box.front = *pf;
  box.back = *pb;
  box.ground = *pg;
  return box;
}

}  // namespace gz::render
