#pragma once

#include <array>
#include <span>
#include <string_view>

#include "core/math.hpp"
#include "core/types.hpp"

#include "game/generated/data.h"

namespace gz::render {
class Overlay3D;
}

namespace gz::features {

// Geometry of the generated air-wall-shaped volumes (air walls, void areas, loading zones), shared
// by the air wall and void views and levitation's loading-zone check.

// A wall's placement: world = t + R (s * local), with R = Rz Ry Rx of r (sead's makeR).
struct WallFrame {
  std::array<f32, 9> R{};  // row-major
  Vec3 t{};
  Vec3 s{};

  static WallFrame of(const airwall_t& w) noexcept;
  Vec3 to_world(Vec3 local) const noexcept;
  // The inverse: s^-1 R^T (world - t); a zero scale axis maps to 0.
  Vec3 to_local(Vec3 world) const noexcept;
};

// The airmap_t named `map` in `maps` (data_airmaps or data_exitmaps), or nullptr.
const airmap_t* find_airmap(std::span<const airmap_t> maps, std::string_view map) noexcept;
inline std::span<const airmap_t> wall_maps() noexcept {
  return {data_airmaps, static_cast<usize>(data_n_airmaps)};
}
inline std::span<const airmap_t> exit_maps() noexcept {
  return {data_exitmaps, static_cast<usize>(data_n_exitmaps)};
}

// How far (world units) `local` (a point in the wall's local space) is inside `sh`, grown by
// `margin` world units; 0 when outside.
f32 shape_penetration(const WallFrame& f, const airshape_t& sh, Vec3 local,
                      f32 margin = 0.0f) noexcept;
// Deepest penetration of `world` into any of the wall's shapes (from `shapes`, the array the wall
// indexes: data_airshapes or data_exitshapes).
f32 wall_penetration(const airwall_t& w, const airshape_t* shapes, Vec3 world,
                     f32 margin = 0.0f) noexcept;

// Outlines each of the wall's shapes (box edges; cylinder end rings and four side lines), and
// with a non-zero `fill_rgba` fills their sides (box faces, cylinder side quads). `scene_tested`:
// hidden where the scenery is nearer.
void draw_wall(render::Overlay3D& ov, const airwall_t& w, const airshape_t* shapes, u32 rgba,
               bool scene_tested, u32 fill_rgba = 0) noexcept;

}  // namespace gz::features
