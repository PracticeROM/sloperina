#pragma once

#include <string_view>

#include "core/types.hpp"
#include "render/cpu_ui.hpp"
#include "render/nvn_types.hpp"
#include "render/overlay3d.hpp"

namespace gz::render {

struct GpuColor {
  f32 r = 1.0f;
  f32 g = 1.0f;
  f32 b = 1.0f;
  f32 a = 1.0f;
};

// Initializes the NVN GPU UI pipeline using the game's MergeShader and ClarimoUDPE fonts.
// Must be called on the NVN render thread once `ui_shader_load()` and `game_font_load()` succeed.
bool gpu_ui_init(NvnDevice* device, NvnGetProcFn get_proc) noexcept;
bool gpu_ui_ready() noexcept;
// Not set up yet, and could be now (the shader and the fonts are loaded, nothing failed).
bool gpu_ui_can_init() noexcept;
// Something is still fading out (the controls bar): drawn though nothing new is published.
bool gpu_ui_fading() noexcept;
// The glyph atlas is full: it starts afresh in the next frame drawn, which must wait for the GPU to
// be done with every slot's copy of it.
bool gpu_ui_atlas_resetting() noexcept;

// Where a frame is drawn: the swapchain texture, the part of it that's shown (everything is laid
// out in that area), the texture's height, and the game's texture and sampler pools, put back
// after our drawing for the game's next commands.
struct GpuTarget {
  NvnTexture* tex = nullptr;
  NvnRect area{};
  i32 tex_h = 0;
  const void* game_texture_pool = nullptr;
  const void* game_sampler_pool = nullptr;
};

// Renders the active menu/watch/guide/notice panels and 3D overlay via NVN GPU shaders into `cmd`.
// Returns true if any GPU draw calls were recorded.
bool gpu_ui_render(NvnCommandBuffer* cmd, const GpuTarget& target, usize slot_idx,
                   const CpuUiFrame& frame, const Overlay3DList& ov) noexcept;

}  // namespace gz::render
