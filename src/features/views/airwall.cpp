#include "features/views/airwall.hpp"
#include "features/views/airwall_geom.hpp"

#include <algorithm>
#include <array>
#include <cmath>

#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/math.hpp"
#include "game/camera.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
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

std::optional<AirwallQuery> AirwallFeature::query_at(std::string_view map_name,
                                                     Vec3 pos) const noexcept {
  const auto* am = find_airmap(wall_maps(), map_name);
  if (!am)
    return std::nullopt;
  AirwallQuery q{};
  for (int i = 0; i < am->n; ++i) {
    const auto& w = data_airwalls[am->first + i];
    const f32 pen = wall_penetration(w, data_airshapes, pos);
    if (pen > q.penetration) {
      q.penetration = pen;
      q.inside = true;
    }
  }
  return q;
}

std::optional<AirwallQuery> AirwallFeature::query_link() const noexcept {
  const auto pos = game::link_drawn_pos();
  if (!pos.has_value())
    return std::nullopt;
  return query_at(game::current_map().view(), *pos);
}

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

}  // namespace

namespace {

constexpr int kKindBlocks = 0;
constexpr int kKindPushes = 2;
constexpr int kKindVoids = 3;
constexpr f32 kRange = 60.0f;        // walls drawn within this of the camera
constexpr f32 kPhysY = 0.585f;       // Link's physics position over his drawn one
constexpr f32 kFaceUpright = 0.7f;   // a face normal with more height than this points up or down
constexpr usize kMaxWalls = 1024;

// A wall's bounding sphere, worked out once per map.
struct WallSphere {
  Vec3 centre{};
  f32 radius = 0.0f;
};

struct LinkWall {
  int index = -1;  // the wall Link is deepest in, or -1
  f32 depth = 0.0f;
  int up = 0;      // its nearest face points up (+1), down (-1) or sideways (0)
};

struct MapCache {
  const airmap_t* map = nullptr;
  usize n = 0;
  int n_air_walls = 0;
  std::array<WallSphere, kMaxWalls> spheres{};
};

constinit MapCache g_cache{};
constinit int g_near = 0;  // air walls within kRange this frame

const airwall_t& map_wall(const airmap_t& m, usize i) noexcept { return data_airwalls[m.first + i]; }

WallSphere bounding_sphere(const airwall_t& w) noexcept {
  const WallFrame f = WallFrame::of(w);
  std::array<Vec3, 64> pts{};
  usize n = 0;
  for (u8 k = 0; k < w.n_shapes; ++k) {
    const airshape_t& sh = data_airshapes[w.first_shape + k];
    if (sh.type == SHAPE_BOX) {
      for (usize i = 0; i < 8 && n < pts.size(); ++i) {
        const auto side = [&](usize axis) noexcept {
          return sh.a[axis] + (((i >> axis) & 1u) ? sh.b[axis] : -sh.b[axis]);
        };
        pts[n++] = f.to_world({side(0), side(1), side(2)});
      }
    } else {
      for (int end = 0; end < 2; ++end) {
        const f32* c = end ? sh.b : sh.a;
        for (int j = 0; j < 4 && n < pts.size(); ++j) {
          const f32 ang = 1.5707963f * static_cast<f32>(j);
          pts[n++] = f.to_world({c[0] + sh.radius * std::cos(ang), c[1], c[2] + sh.radius * std::sin(ang)});
        }
      }
    }
  }
  WallSphere s{};
  if (n == 0)
    return s;
  for (usize i = 0; i < n; ++i)
    s.centre = s.centre + pts[i];
  s.centre = s.centre * (1.0f / static_cast<f32>(n));
  for (usize i = 0; i < n; ++i) {
    s.radius = std::max(s.radius, dist(pts[i], s.centre));
  }
  return s;
}

const airmap_t* current_airmap() noexcept {
  const auto* am = find_airmap(wall_maps(), game::current_map().view());
  if (am != g_cache.map) {
    g_cache.map = am;
    g_cache.n = 0;
    g_cache.n_air_walls = 0;
    if (am) {
      g_cache.n = std::min(static_cast<usize>(am->n), kMaxWalls);
      for (usize i = 0; i < g_cache.n; ++i) {
        g_cache.spheres[i] = bounding_sphere(map_wall(*am, i));
        g_cache.n_air_walls += map_wall(*am, i).kind != kKindVoids;
      }
    }
  }
  return am;
}

// How deep `p` is inside wall `w`'s boxes (0 if outside), and which way its nearest face points.
f32 box_depth_inside(const airwall_t& w, Vec3 p, int& up) noexcept {
  const WallFrame f = WallFrame::of(w);
  const Vec3 d = p - f.t;
  const auto& R = f.R;
  const std::array<f32, 3> rotated = {R[0] * d.x + R[3] * d.y + R[6] * d.z,
                                      R[1] * d.x + R[4] * d.y + R[7] * d.z,
                                      R[2] * d.x + R[5] * d.y + R[8] * d.z};
  const std::array<f32, 3> scale = {w.s[0], w.s[1], w.s[2]};
  for (u8 k = 0; k < w.n_shapes; ++k) {
    const airshape_t& box = data_airshapes[w.first_shape + k];
    if (box.type != SHAPE_BOX)
      continue;
    f32 best = 1e9f;
    f32 normal_y = 0.0f;
    bool in = true;
    for (usize axis = 0; axis < 3 && in; ++axis) {
      const f32 sc = std::max(std::abs(scale[axis]), 1e-9f);
      const f32 local = rotated[axis] / sc - box.a[axis];
      if (local <= -box.b[axis] || local >= box.b[axis]) {
        in = false;
        break;
      }
      for (int sign = -1; sign <= 1; sign += 2) {
        const f32 depth = (box.b[axis] - static_cast<f32>(sign) * local) * sc;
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

u32 wall_colour(const airwall_t& w) noexcept {
  switch (w.kind) {
    case kKindBlocks:
      return render::palette::kWallBlocks;
    case kKindPushes:
      return render::palette::kWallPushes;
    default:
      return render::palette::kWallOther;
  }
}

// The ticked wall Link's physics position is deepest in.
LinkWall find_link_wall(const AirwallFeature& a, const airmap_t& m) noexcept {
  LinkWall lw{};
  const auto drawn = game::link_drawn_pos();
  if (!drawn)
    return lw;
  const Vec3 p{drawn->x, drawn->y + kPhysY, drawn->z};
  for (usize i = 0; i < g_cache.n; ++i) {
    const airwall_t& w = map_wall(m, i);
    if (!kind_ticked(a, w))
      continue;
    const Vec3 d = p - g_cache.spheres[i].centre;
    const f32 r = g_cache.spheres[i].radius;
    if (d.x * d.x + d.y * d.y + d.z * d.z > r * r)
      continue;
    int up = 0;
    const f32 depth = box_depth_inside(w, p, up);
    if (depth > lw.depth) {
      lw = LinkWall{static_cast<int>(i), depth, up};
    }
  }
  return lw;
}

}  // namespace

void AirwallFeature::on_overlay(render::Overlay3D& ov) noexcept {
  set_link_box(ov, xray);
  g_near = 0;
  if (!shown)
    return;
  const airmap_t* am = current_airmap();
  const auto pose = game::CameraSteer::read_pose();
  if (!am || !pose)
    return;
  const Vec3 cam{static_cast<f32>(pose->eye[0]), static_cast<f32>(pose->eye[1]),
                 static_cast<f32>(pose->eye[2])};
  const LinkWall lw = find_link_wall(*this, *am);

  // Nearest first, so the overlay's line budget goes to what's close.
  std::array<u16, kMaxWalls> order{};
  std::array<f32, kMaxWalls> dist{};
  usize n = 0;
  for (usize i = 0; i < g_cache.n; ++i) {
    if (!kind_ticked(*this, map_wall(*am, i)))
      continue;
    const f32 dd = gz::dist(g_cache.spheres[i].centre, cam) - g_cache.spheres[i].radius;
    if (dd > kRange)
      continue;
    usize j = n++;
    while (j > 0 && dist[j - 1] > dd) {
      order[j] = order[j - 1];
      dist[j] = dist[j - 1];
      --j;
    }
    order[j] = static_cast<u16>(i);
    dist[j] = dd;
  }
  g_near = static_cast<int>(n);
  for (usize k = 0; k < n && ov.line_count() < render::kMaxOverlayLines; ++k) {
    const usize i = order[k];
    const airwall_t& w = map_wall(*am, i);
    const u32 col = static_cast<int>(i) == lw.index ? render::palette::kInside : wall_colour(w);
    draw_wall(ov, w, data_airshapes, col, false);
  }
}

void AirwallFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("scene", [this](app::MenuBuilder& v) {
    v.heading("collision")
        .submenu("environment", [this](app::MenuBuilder& env) {
          env.submenu("air walls", [this](app::MenuBuilder& m) {
               m.setting_toggle("show", shown)
                   .hint("the kinds ticked under it   red: link is inside it")
                   .setting_toggle("that push link back", show_push)
                   .hint("amber: he can't stand on them and is pushed off (forest temple ledge)")
                   .indent(2)
                   .setting_toggle("that stop link", show_block)
                   .hint("cyan: invisible walls he can't go through (rocks in the lost woods)")
                   .indent(2)
                   .setting_toggle("other kinds", show_all)
                   .hint("violet: walls for enemies, NPCs, animals, Epona, the camera, climbing")
                   .indent(2)
                   .setting_toggle("through link", xray)
                   .hint("also where link is in front of them (the game's style)")
                   .indent(2)
                   .back("return")
                   .dynamic_value("", [](StringSink& out) noexcept {
                     out.cat("count  ");
                     const airmap_t* am = current_airmap();
                     if (!am) {
                       out.cat("no air walls in this map");
                       return;
                     }
                     out.cat(g_cache.n_air_walls, " walls here, ", g_near, " within 60");
                   })
                   .dynamic_value("", [this](StringSink& out) noexcept {
                     out.cat("link   ");
                     const airmap_t* am = current_airmap();
                     if (!am) {
                       out.cat("no walls here");
                       return;
                     }
                     const LinkWall lw = find_link_wall(*this, *am);
                     if (lw.index < 0) {
                       out.cat("outside");
                       return;
                     }
                     out.cat("inside ", Fixed{lw.depth, 2});
                     out.cat(lw.up > 0 ? ", out up" : lw.up < 0 ? ", out down" : ", out sideways");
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
