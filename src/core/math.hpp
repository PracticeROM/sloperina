#pragma once

#include <numbers>

#include "core/types.hpp"

namespace gz {

inline constexpr f32 kPi = std::numbers::pi_v<f32>;
inline constexpr f32 kTwoPi = 2.0f * kPi;
inline constexpr f32 kDegToRad = kPi / 180.0f;
inline constexpr f32 kRadToDeg = 180.0f / kPi;

// True when `v` is not NaN and lies strictly within (-limit, limit).
constexpr bool is_bounded(f32 v, f32 limit) noexcept { return v > -limit && v < limit; }

inline f32 fast_sqrtf(f32 v) noexcept {
  if (v <= 0.0f)
    return 0.0f;
  return __builtin_sqrtf(v);
}

struct Vec2 {
  f32 x = 0.0f;
  f32 y = 0.0f;

  constexpr Vec2 operator+(Vec2 o) const noexcept { return {x + o.x, y + o.y}; }
  constexpr Vec2 operator-(Vec2 o) const noexcept { return {x - o.x, y - o.y}; }
  constexpr Vec2 operator*(f32 s) const noexcept { return {x * s, y * s}; }
};

struct Vec3 {
  f32 x = 0.0f;
  f32 y = 0.0f;
  f32 z = 0.0f;

  constexpr Vec3 operator+(Vec3 o) const noexcept { return {x + o.x, y + o.y, z + o.z}; }
  constexpr Vec3 operator-(Vec3 o) const noexcept { return {x - o.x, y - o.y, z - o.z}; }
  constexpr Vec3 operator-() const noexcept { return {-x, -y, -z}; }
  constexpr Vec3 operator*(f32 s) const noexcept { return {x * s, y * s, z * s}; }
  constexpr Vec3& operator+=(Vec3 o) noexcept { x += o.x; y += o.y; z += o.z; return *this; }
  constexpr Vec3& operator-=(Vec3 o) noexcept { x -= o.x; y -= o.y; z -= o.z; return *this; }
  constexpr Vec3& operator*=(f32 s) noexcept { x *= s; y *= s; z *= s; return *this; }

  constexpr f32 dot(Vec3 o) const noexcept { return x * o.x + y * o.y + z * o.z; }
  constexpr f32 len_sq() const noexcept { return dot(*this); }
  constexpr f32 len_sq_xz() const noexcept { return x * x + z * z; }
  f32 length() const noexcept { return fast_sqrtf(len_sq()); }
  f32 length_xz() const noexcept { return fast_sqrtf(len_sq_xz()); }
  // Unit vector in the same direction, or the zero vector when the length is zero.
  Vec3 normalized() const noexcept {
    const f32 l = length();
    return l > 0.0f ? *this * (1.0f / l) : Vec3{};
  }
  constexpr Vec3 cross(Vec3 o) const noexcept {
    return {y * o.z - z * o.y, z * o.x - x * o.z, x * o.y - y * o.x};
  }
  // True when no component is NaN and each lies strictly within (-limit, limit).
  constexpr bool bounded(f32 limit) const noexcept {
    return x > -limit && x < limit && y > -limit && y < limit && z > -limit && z < limit;
  }
};

constexpr f32 dist_sq(Vec3 a, Vec3 b) noexcept { return (a - b).len_sq(); }
constexpr f32 dist_sq_xz(Vec3 a, Vec3 b) noexcept { return (a - b).len_sq_xz(); }
inline f32 dist(Vec3 a, Vec3 b) noexcept { return (a - b).length(); }
inline f32 dist_xz(Vec3 a, Vec3 b) noexcept { return (a - b).length_xz(); }

struct Vec4 {
  f32 x = 0.0f;
  f32 y = 0.0f;
  f32 z = 0.0f;
  f32 w = 0.0f;
};

// Row-major 3x4 affine transform matrix (matches sead::Matrix34f).
struct Mat34 {
  f32 m[3][4] = {
      {1.0f, 0.0f, 0.0f, 0.0f},
      {0.0f, 1.0f, 0.0f, 0.0f},
      {0.0f, 0.0f, 1.0f, 0.0f},
  };
};

// Row-major 4x4 matrix (matches sead::Matrix44f).
struct Mat44 {
  f32 m[4][4] = {
      {1.0f, 0.0f, 0.0f, 0.0f},
      {0.0f, 1.0f, 0.0f, 0.0f},
      {0.0f, 0.0f, 1.0f, 0.0f},
      {0.0f, 0.0f, 0.0f, 1.0f},
  };

  static constexpr Mat44 zero() noexcept { return {{{}}}; }

  constexpr Vec4 mul(Vec4 v) const noexcept {
    return {
        m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z + m[0][3] * v.w,
        m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z + m[1][3] * v.w,
        m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z + m[2][3] * v.w,
        m[3][0] * v.x + m[3][1] * v.y + m[3][2] * v.z + m[3][3] * v.w,
    };
  }
};

}  // namespace gz
