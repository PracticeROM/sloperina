#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "core/math.hpp"
#include "core/types.hpp"
#include "render/nvn_types.hpp"

namespace gz::render {

struct DepthBarProbe {
  uptr id = 0;
  f32 x = 0.0f;         // normalized [0..1] across picture
  f32 y = 0.0f;         // normalized [0..1] down picture
  f32 ref_depth = 1.0f; // GL-style [0..1] depth (with margin toward camera)
  f32 distance = 0.0f;  // view-space distance (for nearest-enemy priority)
};

// Called from nvn_hook's GetProcAddress wrapper: returns our wrapper for
// nvnCommandBufferCopyTextureToTexture, or nullptr for all other procs.
void* scene_depth_wrap(std::string_view name, void* proc) noexcept;

// Called on the NVN render thread once per present (fences & reads back completed point probes).
void scene_depth_present(NvnGetProcFn get_proc, NvnDevice* device, NvnQueue* queue) noexcept;

// Submits enemy HP bar probe positions for the next depth copy.
void scene_depth_ask_bars(std::span<const DepthBarProbe> bars) noexcept;

// Returns smoothed occlusion alpha [0..1] for enemy bar `id` (1.0 when depth unavailable).
f32 scene_depth_bar_alpha(uptr id, u64 now_ticks) noexcept;

// While set (the item wheel covers the world), the lines' last depth copy stays in use however old
// it is; the bars' probes go on as usual.
void scene_depth_set_keep_last(bool keep) noexcept;

// Forgets every bar's depth results (host tests).
void scene_depth_reset() noexcept;

// Our copy of the scene's depth (Depth32F, the area's shape at most the game's scene resolution),
// for hiding 3D overlay lines and faces behind the scenery.
struct SceneDepthLines {
  const NvnTexture* texture = nullptr;
  i32 w = 0;
  i32 h = 0;
  bool prime = false;  // new: clear it to the far plane before the GPU first copies into it
};

// Render thread, before the overlay is drawn: the depth texture when the game copied its scene depth
// into it lately (or `prime` the first time); nullopt otherwise. Asking keeps the copies going.
std::optional<SceneDepthLines> scene_depth_lines(i32 area_w, i32 area_h) noexcept;
// Render thread: the priming clear is in this frame's commands.
void scene_depth_primed() noexcept;
// Render thread: the overlay can't use the depth (no memory for its layer): stop copying.
void scene_depth_lines_give_up() noexcept;
// Game thread: a notice the render thread left for the game thread to show (a string literal),
// once, or null.
const char* scene_depth_take_notice() noexcept;

}  // namespace gz::render
