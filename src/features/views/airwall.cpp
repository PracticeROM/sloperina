#include "features/views/airwall.hpp"
#include "features/views/airwall_geom.hpp"
#include "features/views/voidmap.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "app/lang.hpp"
#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/math.hpp"
#include "game/camera.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "render/overlay3d.hpp"
#include "render/overlay_palette.hpp"

namespace gz::features {

WallFrame WallFrame::of(const airwall_t& w) noexcept {
  const f32 sx = std::sin(w.r[0]), cx = std::cos(w.r[0]);
  const f32 sy = std::sin(w.r[1]), cy = std::cos(w.r[1]);
  const f32 sz = std::sin(w.r[2]), cz = std::cos(w.r[2]);
  return WallFrame{
      .R = {cy * cz, sx * sy * cz - cx * sz, cx * sy * cz + sx * sz,  //
            cy * sz, sx * sy * sz + cx * cz, cx * sy * sz - sx * cz,  //
            -sy, sx * cy, cx * cy},
      .t = {w.t[0], w.t[1], w.t[2]},
      .s = {w.s[0], w.s[1], w.s[2]},
  };
}

Vec3 WallFrame::to_world(Vec3 local) const noexcept {
  const Vec3 p{local.x * s.x, local.y * s.y, local.z * s.z};
  return t + Vec3{R[0] * p.x + R[1] * p.y + R[2] * p.z, R[3] * p.x + R[4] * p.y + R[5] * p.z,
                  R[6] * p.x + R[7] * p.y + R[8] * p.z};
}

Vec3 WallFrame::to_local(Vec3 world) const noexcept {
  const Vec3 d = world - t;
  const auto unscale = [](f32 v, f32 k) noexcept { return k != 0.0f ? v / k : 0.0f; };
  return {unscale(R[0] * d.x + R[3] * d.y + R[6] * d.z, s.x),
          unscale(R[1] * d.x + R[4] * d.y + R[7] * d.z, s.y),
          unscale(R[2] * d.x + R[5] * d.y + R[8] * d.z, s.z)};
}

const airmap_t* find_airmap(std::span<const airmap_t> maps, std::string_view map) noexcept {
  if (map.empty())
    return nullptr;
  for (const airmap_t& m : maps) {
    if (std::string_view(m.map) == map)
      return &m;
  }
  return nullptr;
}

f32 shape_penetration(const WallFrame& f, const airshape_t& sh, Vec3 lp, f32 margin) noexcept {
  const f32 ax = std::abs(f.s.x), ay = std::abs(f.s.y), az = std::abs(f.s.z);
  if (sh.type == SHAPE_BOX) {
    const f32 px = (sh.b[0] - std::abs(lp.x - sh.a[0])) * ax + margin;
    const f32 py = (sh.b[1] - std::abs(lp.y - sh.a[1])) * ay + margin;
    const f32 pz = (sh.b[2] - std::abs(lp.z - sh.a[2])) * az + margin;
    if (px <= 0.0f || py <= 0.0f || pz <= 0.0f)
      return 0.0f;
    return std::min({px, py, pz});
  }
  // Cylinder: a and b are the centres of its end faces (local space).
  const f32 mid_y = (sh.a[1] + sh.b[1]) * 0.5f;
  const f32 half_y = std::abs(sh.b[1] - sh.a[1]) * 0.5f;
  const f32 py = (half_y - std::abs(lp.y - mid_y)) * ay + margin;
  const f32 dx = (lp.x - sh.a[0]) * ax;
  const f32 dz = (lp.z - sh.a[2]) * az;
  const f32 pr = sh.radius * ax + margin - fast_sqrtf(dx * dx + dz * dz);
  if (py <= 0.0f || pr <= 0.0f)
    return 0.0f;
  return std::min(pr, py);
}

f32 wall_penetration(const airwall_t& w, const airshape_t* shapes, Vec3 world,
                     f32 margin) noexcept {
  const WallFrame f = WallFrame::of(w);
  const Vec3 lp = f.to_local(world);
  f32 best = 0.0f;
  for (u8 k = 0; k < w.n_shapes; ++k)
    best = std::max(best, shape_penetration(f, shapes[w.first_shape + k], lp, margin));
  return best;
}

void draw_wall(render::Overlay3D& ov, const airwall_t& w, const airshape_t* shapes, u32 rgba,
               bool scene_tested, u32 fill_rgba) noexcept {
  constexpr int kCylSegments = 16;
  constexpr int kCylSideEvery = 4;
  constexpr f32 kLineW = 2.4f;
  const WallFrame f = WallFrame::of(w);
  const auto edge = [&](Vec3 a, Vec3 b) noexcept { ov.line(a, b, rgba, scene_tested, kLineW); };
  const auto face = [&](Vec3 c, Vec3 u_end, Vec3 v_end) noexcept {
    if (fill_rgba != 0)
      ov.quad(c, u_end, u_end + (v_end - c), v_end, fill_rgba, scene_tested);
  };
  for (u8 k = 0; k < w.n_shapes; ++k) {
    const airshape_t& sh = shapes[w.first_shape + k];
    if (sh.type == SHAPE_BOX) {
      // Corner i: bit `axis` of i picks the +/- side on that axis.
      std::array<Vec3, 8> v{};
      for (usize i = 0; i < v.size(); ++i) {
        const auto side = [&](usize axis) noexcept {
          return sh.a[axis] + (((i >> axis) & 1u) ? sh.b[axis] : -sh.b[axis]);
        };
        v[i] = f.to_world({side(0), side(1), side(2)});
      }
      for (usize i = 0; i < 8; ++i) {
        for (usize axis = 0; axis < 3; ++axis) {
          if (!((i >> axis) & 1u))
            edge(v[i], v[i | (1u << axis)]);
        }
      }
      for (usize axis = 0; axis < 3; ++axis) {
        for (usize s = 0; s < 2; ++s) {
          const usize from = s << axis;
          face(v[from], v[from + (1u << ((axis + 1) % 3))], v[from + (1u << ((axis + 2) % 3))]);
        }
      }
    } else {
      std::array<Vec3, 2 * kCylSegments> p{};
      for (int ring = 0; ring < 2; ++ring) {
        const f32* c = ring ? sh.b : sh.a;
        for (int j = 0; j < kCylSegments; ++j) {
          const f32 ang = kTwoPi * static_cast<f32>(j) / kCylSegments;
          p[ring * kCylSegments + j] =
              f.to_world({c[0] + sh.radius * std::cos(ang), c[1], c[2] + sh.radius * std::sin(ang)});
        }
      }
      for (int j = 0; j < kCylSegments; ++j) {
        const int n = (j + 1) % kCylSegments;
        edge(p[j], p[n]);
        edge(p[kCylSegments + j], p[kCylSegments + n]);
        if (j % kCylSideEvery == 0)
          edge(p[j], p[kCylSegments + j]);
        face(p[j], p[n], p[kCylSegments + j]);
      }
    }
  }
}

constinit AirwallFeature g_airwall{};

namespace {

constexpr f32 kLinkRadiusChild = 0.35f;
constexpr f32 kLinkRadiusAdult = 0.45f;
constexpr f32 kLinkTopChild = 1.45f;
constexpr f32 kLinkTopAdult = 2.05f;

// Gives the overlay Link's box, so the lines and faces the scenery doesn't hide are hidden
// where Link is nearer; none while the walls are shown through Link.
void set_link_box(render::Overlay3D& ov, bool through_link) noexcept {
  const Mat44* vp = ov.view_proj();
  if (through_link || !vp)
    return;
  const auto pos = game::link_drawn_pos();
  if (!pos.has_value())
    return;
  auto gd = game::active_gamedata();
  const bool child = gd.has_value() && gd->get_bool(game::field::kIsChildhood).value_or(true);
  ov.set_link_box(render::link_box_on_picture(*vp, *pos,
                                              child ? kLinkRadiusChild : kLinkRadiusAdult,
                                              child ? kLinkTopChild : kLinkTopAdult));
}

constexpr int kKindBlocks = 0;
constexpr int kKindPushes = 2;
constexpr int kKindVoids = 3;       // not a wall: an area that voids Link inside it (void out's)
constexpr f32 kRange = 60.0f;       // walls drawn within this of the camera
constexpr f32 kPhysY = 0.585f;      // Link's physics position over his drawn one
constexpr f32 kFaceUpright = 0.7f;  // a face normal with more height than this points up or down
constexpr f32 kMinScale = 1e-9f;    // a wall's scale is at least this where a point is divided by it
constexpr usize kCylSegments = 16;
constexpr usize kCylSideEvery = 4;  // a side line at every 4th segment
constexpr f32 kLineW = 2.4f;
constexpr usize kMaxWalls = 512;
constexpr usize kMaxPoints = 4096;
constexpr usize kMaxEdges = 8192;

// A wall's rotation, bounding sphere, points and edges, worked out once per map.
struct WallGeo {
  std::array<f32, 9> R{};
  Vec3 centre{};
  f32 radius = 0.0f;
  u16 first_edge = 0, n_edges = 0;
  u16 first_point = 0, n_points = 0;
};

struct Geometry {
  const airmap_t* map = nullptr;
  bool known = false;  // `map` is the current map's (nullptr: it has none)
  usize n_walls = 0;
  int n_air_walls = 0;  // of them: the rest are void areas
  std::array<WallGeo, kMaxWalls> walls{};
  std::array<Vec3, kMaxPoints> points{};
  std::array<std::array<u16, 2>, kMaxEdges> edges{};
  usize n_points = 0, n_edges = 0;
};

// Link in the map's walls, worked out at most once a frame.
struct LinkCheck {
  u32 frame = 0, checked_frame = 0;
  bool checked = false;
  int link_wall = -1;  // the ticked wall Link is deepest in, or -1
  f32 link_depth = 0.0f;
  int link_up = 0;     // its nearest face points up (+1), down (-1) or sideways (0)
  int link_area = -1;  // the void area Link is in, while they're shown, or -1
  int n_air_walls_near = 0;
};

constinit Geometry g{};
constinit LinkCheck lc{};

const airwall_t& map_wall(usize i) noexcept { return data_airwalls[g.map->first + i]; }

bool void_areas_shown() noexcept { return voidmap_feature().shown && voidmap_feature().show_areas; }

// An air wall of a ticked kind: what the link row and the watch look at, drawn or not.
bool kind_ticked(const AirwallFeature& a, const airwall_t& w) noexcept {
  switch (w.kind) {
    case kKindVoids:
      return false;
    case kKindBlocks:
      return a.show_block;
    case kKindPushes:
      return a.show_push;
    default:
      return a.show_all;
  }
}

bool wall_drawn(const AirwallFeature& a, const airwall_t& w) noexcept {
  return w.kind == kKindVoids ? void_areas_shown() : a.shown && kind_ticked(a, w);
}

u32 wall_colour(const airwall_t& w) noexcept {
  switch (w.kind) {
    case kKindVoids:
      return render::palette::kVoidArea;
    case kKindBlocks:
      return render::palette::kWallBlocks;
    case kKindPushes:
      return render::palette::kWallPushes;
    default:
      return render::palette::kWallOther;
  }
}

void add_point(Vec3 p) noexcept {
  if (g.n_points < kMaxPoints)
    g.points[g.n_points++] = p;
}

void add_edge(usize a, usize b) noexcept {
  if (g.n_edges < kMaxEdges)
    g.edges[g.n_edges++] = {static_cast<u16>(a), static_cast<u16>(b)};
}

// A box: 8 corners (bit k of the corner number picks the side on axis k) and 12 edges.
void add_box(const WallFrame& f, const airshape_t& box) noexcept {
  const usize base = g.n_points;
  if (base + 8 > kMaxPoints)
    return;
  for (usize corner = 0; corner < 8; ++corner) {
    const auto side = [&](usize axis) noexcept {
      return box.a[axis] + (((corner >> axis) & 1u) ? box.b[axis] : -box.b[axis]);
    };
    add_point(f.to_world({side(0), side(1), side(2)}));
  }
  for (usize corner = 0; corner < 8; ++corner) {
    for (usize axis = 0; axis < 3; ++axis) {
      if (!((corner >> axis) & 1u))
        add_edge(base + corner, base + (corner | (usize{1} << axis)));
    }
  }
}

// A cylinder: rings at both ends, joined by four side lines.
void add_cylinder(const WallFrame& f, const airshape_t& cyl) noexcept {
  const usize base = g.n_points;
  if (base + 2 * kCylSegments > kMaxPoints)
    return;
  for (int ring = 0; ring < 2; ++ring) {
    const f32* c = ring ? cyl.b : cyl.a;
    for (usize j = 0; j < kCylSegments; ++j) {
      const f32 ang = kTwoPi * static_cast<f32>(j) / kCylSegments;
      add_point(f.to_world({c[0] + cyl.radius * std::cos(ang), c[1], c[2] + cyl.radius * std::sin(ang)}));
    }
  }
  for (usize j = 0; j < kCylSegments; ++j) {
    add_edge(base + j, base + (j + 1) % kCylSegments);
    add_edge(base + kCylSegments + j, base + kCylSegments + (j + 1) % kCylSegments);
    if (j % kCylSideEvery == 0)
      add_edge(base + j, base + kCylSegments + j);
  }
}

// The sphere round the points from `first` on, for skipping walls quickly.
void bounding_sphere(const airwall_t& w, usize first, WallGeo& geo) noexcept {
  Vec3 sum{};
  const usize count = g.n_points - first;
  for (usize j = first; j < g.n_points; ++j)
    sum = sum + g.points[j];
  geo.centre = count ? sum * (1.0f / static_cast<f32>(count)) : Vec3{w.t[0], w.t[1], w.t[2]};
  geo.radius = 0.0f;
  for (usize j = first; j < g.n_points; ++j)
    geo.radius = std::max(geo.radius, dist(g.points[j], geo.centre));
}

void build_map_geometry(const airmap_t& m) noexcept {
  g.n_walls = 0;
  g.n_air_walls = 0;
  g.n_points = 0;
  g.n_edges = 0;
  for (usize i = 0; i < m.n && g.n_walls < kMaxWalls; ++i) {
    const airwall_t& w = data_airwalls[m.first + i];
    g.n_air_walls += w.kind != kKindVoids;
    WallGeo& geo = g.walls[g.n_walls++];
    const WallFrame f = WallFrame::of(w);
    geo.R = f.R;
    geo.first_edge = static_cast<u16>(g.n_edges);
    const usize first_point = g.n_points;
    for (u8 k = 0; k < w.n_shapes; ++k) {
      const airshape_t& sh = data_airshapes[w.first_shape + k];
      if (sh.type == SHAPE_BOX)
        add_box(f, sh);
      else
        add_cylinder(f, sh);
    }
    geo.n_edges = static_cast<u16>(g.n_edges - geo.first_edge);
    geo.first_point = static_cast<u16>(first_point);
    geo.n_points = static_cast<u16>(g.n_points - first_point);
    bounding_sphere(w, first_point, geo);
  }
  const char* name = m.map;
  platform::log_printf("air walls: %s: %d of %d walls, %d points, %d edges", name ? name : "",
                       static_cast<int>(g.n_walls), static_cast<int>(m.n),
                       static_cast<int>(g.n_points), static_cast<int>(g.n_edges));
}

// Rebuilds the geometry when the map changes.
void update_map() noexcept {
  const auto name = game::current_map();
  if (name.empty()) {
    g.map = nullptr;
    g.known = false;
    return;
  }
  const airmap_t* am = find_airmap(wall_maps(), name.view());
  if (g.known && am == g.map)
    return;
  g.known = true;
  g.map = am;
  if (am)
    build_map_geometry(*am);
  else
    g.n_walls = 0;
}

// How deep `p` is inside wall `i`'s boxes (0 if outside), and which way its nearest face points.
f32 depth_inside(usize i, Vec3 p, int& up) noexcept {
  const airwall_t& w = map_wall(i);
  const auto& R = g.walls[i].R;
  const Vec3 d{p.x - w.t[0], p.y - w.t[1], p.z - w.t[2]};
  const std::array<f32, 3> rotated = {R[0] * d.x + R[3] * d.y + R[6] * d.z,
                                      R[1] * d.x + R[4] * d.y + R[7] * d.z,
                                      R[2] * d.x + R[5] * d.y + R[8] * d.z};
  for (u8 k = 0; k < w.n_shapes; ++k) {
    const airshape_t& box = data_airshapes[w.first_shape + k];
    if (box.type != SHAPE_BOX)
      continue;
    f32 best = 1e9f;
    f32 normal_y = 0.0f;
    bool in = true;
    for (usize axis = 0; axis < 3; ++axis) {
      const f32 scale = std::max(std::abs(w.s[axis]), kMinScale);
      const f32 local = rotated[axis] / scale - box.a[axis];
      if (local <= -box.b[axis] || local >= box.b[axis]) {
        in = false;
        break;
      }
      for (int sign = -1; sign <= 1; sign += 2) {
        const f32 depth = (box.b[axis] - static_cast<f32>(sign) * local) * scale;
        if (depth < best) {
          best = depth;
          normal_y = R[3 + axis] * static_cast<f32>(sign);
        }
      }
    }
    if (in) {
      up = normal_y > kFaceUpright ? 1 : normal_y < -kFaceUpright ? -1 : 0;
      return best;
    }
  }
  return 0.0f;
}

// Whether `p` is in one of wall `i`'s cylinders: in the wall's own unscaled space, between the
// ends along the axis and within the radius of it.
bool in_cylinder(usize i, Vec3 p) noexcept {
  const airwall_t& w = map_wall(i);
  const auto& R = g.walls[i].R;
  const std::array<f32, 3> d = {p.x - w.t[0], p.y - w.t[1], p.z - w.t[2]};
  std::array<f32, 3> local{};
  for (usize a = 0; a < 3; ++a) {
    const f32 scale = std::abs(w.s[a]);
    local[a] = (R[a] * d[0] + R[3 + a] * d[1] + R[6 + a] * d[2]) / (scale < kMinScale ? kMinScale : scale);
  }
  for (u8 k = 0; k < w.n_shapes; ++k) {
    const airshape_t& cyl = data_airshapes[w.first_shape + k];
    if (cyl.type == SHAPE_BOX)
      continue;
    std::array<f32, 3> axis{}, from_a{};
    f32 along = 0.0f, length2 = 0.0f, off2 = 0.0f;
    for (usize a = 0; a < 3; ++a) {
      axis[a] = cyl.b[a] - cyl.a[a];
      from_a[a] = local[a] - cyl.a[a];
      along += from_a[a] * axis[a];
      length2 += axis[a] * axis[a];
    }
    if (length2 <= 0.0f || along <= 0.0f || along >= length2)
      continue;
    for (usize a = 0; a < 3; ++a) {
      const f32 off = from_a[a] - axis[a] * along / length2;
      off2 += off * off;
    }
    if (off2 < cyl.radius * cyl.radius)
      return true;
  }
  return false;
}

// The ticked wall Link's physics position is deepest in, and the void area it is in (the last in
// the map's order).
void check_link(const AirwallFeature& a) noexcept {
  lc.link_wall = -1;
  lc.link_area = -1;
  const auto drawn = g.map ? game::link_drawn_pos() : std::nullopt;
  if (!drawn)
    return;
  const Vec3 p{drawn->x, drawn->y + kPhysY, drawn->z};
  const bool areas = void_areas_shown();
  f32 best = 0.0f;
  for (usize i = 0; i < g.n_walls; ++i) {
    const airwall_t& w = map_wall(i);
    const bool area = w.kind == kKindVoids && areas;
    if (!area && !kind_ticked(a, w))
      continue;
    const Vec3 d = p - g.walls[i].centre;
    const f32 r = g.walls[i].radius;
    if (d.x * d.x + d.y * d.y + d.z * d.z > r * r)
      continue;
    int up = 0;
    const f32 depth = depth_inside(i, p, up);
    if (area) {
      if (depth > 0.0f || in_cylinder(i, p))
        lc.link_area = static_cast<int>(i);
      continue;
    }
    if (depth > best) {
      best = depth;
      lc.link_wall = static_cast<int>(i);
      lc.link_up = up;
    }
  }
  lc.link_depth = best;
}

// The map's walls and the one Link is in, worked out at most once a frame, on the frames that use
// them: the outlines, the air wall watch or the menu's rows.
void check_now(const AirwallFeature& a) noexcept {
  if (lc.checked && lc.checked_frame == lc.frame)
    return;
  lc.checked = true;
  lc.checked_frame = lc.frame;
  update_map();
  check_link(a);
}

// Wall `i`'s sides as faces, from its points: a box's six, a cylinder's round side in its segments
// (not its ends).
void add_wall_faces(render::Overlay3D& ov, usize i, u32 rgba, bool scene) noexcept {
  const airwall_t& w = map_wall(i);
  usize point = g.walls[i].first_point;
  const usize end = point + g.walls[i].n_points;
  const auto face = [&](usize corner, usize u_end, usize v_end) noexcept {
    const Vec3 c = g.points[corner], u = g.points[u_end], v = g.points[v_end];
    ov.quad(c, u, u + (v - c), v, rgba, scene);
  };
  for (u8 k = 0; k < w.n_shapes; ++k) {
    const bool box = data_airshapes[w.first_shape + k].type == SHAPE_BOX;
    const usize count = box ? 8 : 2 * kCylSegments;
    if (point + count > end)  // its points didn't all fit
      return;
    if (box) {
      for (usize axis = 0; axis < 3; ++axis) {
        for (usize side = 0; side < 2; ++side) {
          const usize from = point + (side << axis);
          face(from, from + (usize{1} << ((axis + 1) % 3)), from + (usize{1} << ((axis + 2) % 3)));
        }
      }
    } else {
      for (usize j = 0; j < kCylSegments; ++j)
        face(point + j, point + (j + 1) % kCylSegments, point + kCylSegments + j);
    }
    point += count;
  }
}

}  // namespace

void AirwallFeature::on_frame(bool) noexcept {
  ++lc.frame;
  if (shown || void_areas_shown())
    check_now(*this);
}

void AirwallFeature::on_overlay(render::Overlay3D& ov) noexcept {
  set_link_box(ov, xray);
  lc.n_air_walls_near = 0;
  if (!(shown || void_areas_shown()))
    return;
  check_now(*this);
  const auto pose = game::CameraSteer::read_pose();
  if (!g.map || !pose)
    return;
  const Vec3 cam{static_cast<f32>(pose->eye[0]), static_cast<f32>(pose->eye[1]),
                 static_cast<f32>(pose->eye[2])};

  // The walls and void areas within kRange of the camera, nearest first, so the budget goes to
  // what's close.
  std::array<u16, kMaxWalls> order{};
  std::array<f32, kMaxWalls> away{};
  usize n = 0;
  for (usize i = 0; i < g.n_walls; ++i) {
    if (!wall_drawn(*this, map_wall(i)))
      continue;
    const f32 dd = dist(g.walls[i].centre, cam) - g.walls[i].radius;
    if (dd > kRange)
      continue;
    usize j = n++;
    while (j > 0 && away[j - 1] > dd) {
      order[j] = order[j - 1];
      away[j] = away[j - 1];
      --j;
    }
    order[j] = static_cast<u16>(i);
    away[j] = dd;
  }
  for (usize k = 0; k < n; ++k)
    lc.n_air_walls_near += map_wall(order[k]).kind != kKindVoids;

  // After every other feature's lines and faces, in the room they leave.
  ov.set_last(true);
  const bool area_xray = voidmap_feature().xray;
  for (usize k = 0; k < n && ov.line_count() < render::kMaxOverlayLines; ++k) {
    const usize i = order[k];
    const airwall_t& w = map_wall(i);
    const bool inside = static_cast<int>(i) == lc.link_wall || static_cast<int>(i) == lc.link_area;
    const u32 col = inside ? render::palette::kInside : wall_colour(w);
    // A void area is drawn as the other void shapes are: behind the scenery, its sides see-through.
    const bool area = w.kind == kKindVoids, scene = area && !area_xray;
    const WallGeo& geo = g.walls[i];
    for (usize e = geo.first_edge; e < static_cast<usize>(geo.first_edge) + geo.n_edges; ++e)
      ov.line(g.points[g.edges[e][0]], g.points[g.edges[e][1]], col, scene, kLineW);
    if (area)
      add_wall_faces(ov, i, render::palette::with_alpha(col, render::palette::kFaceAlpha), scene);
  }
  ov.set_last(false);
}

void AirwallFeature::link_text(StringSink& out) const noexcept {
  check_now(*this);
  if (!g.map) {
    out.cat(app::tr("no walls here"));
    return;
  }
  if (lc.link_wall < 0) {
    out.cat(app::tr("outside"));
    return;
  }
  const FixedString<16> way(app::tr(lc.link_up > 0 ? "up" : lc.link_up < 0 ? "down" : "sideways"));
  app::trf(out, "inside %.2f, out %s", static_cast<double>(lc.link_depth), way.c_str());
}

void AirwallFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("scene", [this](app::MenuBuilder& v) {
    v.heading("collision")
        .submenu("environment", [this](app::MenuBuilder& env) {
          env.submenu("air walls", [this](app::MenuBuilder& m) {
               m.setting_toggle("show", shown)
                   .hint("the kinds ticked under it   red: link is inside it")
                   .log_label("air walls:")
                   .setting_toggle("that push link back", show_push)
                   .hint("amber: he can't stand on them and is pushed off (forest temple ledge)")
                   .log_label("air walls that push link back:")
                   .indent(2)
                   .setting_toggle("that stop link", show_block)
                   .hint("cyan: invisible walls he can't go through (rocks in the lost woods)")
                   .log_label("air walls that stop link:")
                   .indent(2)
                   .setting_toggle("other kinds", show_all)
                   .hint("violet: walls for enemies, NPCs, animals, Epona, the camera, climbing")
                   .log_label("other air walls:")
                   .indent(2)
                   .setting_toggle("through link", xray)
                   .hint("also where link is in front of them (the game's style)")
                   .log_label("air walls through link:")
                   .indent(2)
                   .back("return")
                   .dynamic_value("", [this](StringSink& out) noexcept {
                     check_now(*this);
                     FixedString<64> summary;
                     auto ss = summary.sink();
                     if (!g.map) {
                       ss.cat(app::tr("no air walls in this map"));
                     } else {
                       std::array<char, 48> buf{};
                       const int n = std::snprintf(buf.data(), buf.size(), "%d walls here, %d within %.0f",
                                                   static_cast<int>(g.n_air_walls),
                                                   static_cast<int>(lc.n_air_walls_near),
                                                   static_cast<double>(kRange));
                       ss.append(std::string_view(buf.data(), n > 0 ? static_cast<usize>(n) : 0));
                     }
                     app::trf(out, "count  %s", summary.c_str());
                   })
                   .dynamic_value("", [this](StringSink& out) noexcept {
                     FixedString<64> link;
                     auto ls = link.sink();
                     link_text(ls);
                     app::trf(out, "link   %s", link.c_str());
                   })
                   .footer_rows(2);
             }).hint("the map's invisible walls, drawn as outlines");
        })
        .submenu("void out", [](app::MenuBuilder&) noexcept {})
        .end_group();
  });
}

void AirwallFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("airwalls_shown", shown);
  s.visit("airwalls_push", show_push);
  s.visit("airwalls_block", show_block);
  s.visit("airwalls_all", show_all);
  s.visit("airwalls_xray", xray);
}

bool AirwallFeature::remote_airwalls(std::string_view args, StringSink& out) noexcept {
  if (args == "xray") {
    xray = !xray;
    out.cat(xray ? "xray=on" : "xray=off");
  } else {
    (void)app::remote_toggle_flag("airwalls", args, shown, out);
  }
  return true;
}

std::span<const app::FeatureVerb> AirwallFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("airwalls", &AirwallFeature::remote_airwalls)};
  return kVerbs;
}

}  // namespace gz::features
