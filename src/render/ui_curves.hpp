#pragma once

#include <algorithm>

#include "core/types.hpp"

// Easing and fade curves for the UI's animations and soft edges.
namespace gz::render {

constexpr f32 smooth(f32 t) noexcept { return t * t * (3.0f - 2.0f * t); }

// Hermite cubic curve between keyframes at 0 and n.
constexpr f32 hermite(f32 f, f32 n, f32 v0, f32 s0, f32 v1, f32 s1) noexcept {
  const f32 t = std::clamp(f / n, 0.0f, 1.0f);
  const f32 t2 = t * t;
  const f32 t3 = t2 * t;
  return (2.0f * t3 - 3.0f * t2 + 1.0f) * v0 + (t3 - 2.0f * t2 + t) * (s0 * n) +
         (-2.0f * t3 + 3.0f * t2) * v1 + (t3 - t2) * (s1 * n);
}

constexpr f32 ease_out_quint(f32 t) noexcept {
  t = std::clamp(t, 0.0f, 1.0f);
  const f32 u = 1.0f - t;
  return 1.0f - u * u * u * u * u;
}

inline constexpr int kFadeRampStops = 8;

// Fills a symmetric smoothstep ramp of kFadeRampStops stops: positions lo..lo + fade_lo and
// hi - fade_hi..hi, with their alphas.
constexpr void fade_ramp(f32* pos, f32* alpha, f32 lo, f32 hi, f32 fade_lo, f32 fade_hi) noexcept {
  constexpr int kSteps = kFadeRampStops / 2 - 1;
  for (int i = 0; i <= kSteps; ++i) {
    const f32 t = static_cast<f32>(i) / static_cast<f32>(kSteps);
    pos[i] = lo + fade_lo * t;
    alpha[i] = smooth(t);
    pos[kFadeRampStops - 1 - i] = hi - fade_hi * t;
    alpha[kFadeRampStops - 1 - i] = alpha[i];
  }
}

}  // namespace gz::render
