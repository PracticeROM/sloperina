#pragma once

#include "render/gpu/gpu_context.hpp"

namespace gz::render::gpu {

// Input Display (gpu_input_display.cpp), consumed by the HUD layout in gpu_hud.cpp.
f32 input_display_scale(const InputDisplayFrame& pad, f32 fp_px) noexcept;

void measure_input_display_gpu(const InputDisplayFrame& pad, f32 fp_px, f32 band_sc, f32& out_w,
                               f32& out_h) noexcept;

void draw_input_display_at_gpu(const InputDisplayFrame& pad, f32 x, f32 y, f32 band_w, f32 band_h,
                               f32 fp_px, f32 band_sc, f32 opacity) noexcept;

}  // namespace gz::render::gpu
