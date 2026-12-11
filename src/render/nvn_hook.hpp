#pragma once

#include <span>

#include "core/string.hpp"
#include "core/types.hpp"
#include "render/nvn_types.hpp"

// Debugging only: the game's render target binds, recordings and submits are wrapped (for the
// frame trace's calls, the HUD test and rtbinds) when built with -DFRAMETRACE_HOOKS=1. Off by
// default: a release wraps none of them.
#ifndef FRAMETRACE_HOOKS
#define FRAMETRACE_HOOKS 0
#endif

namespace gz::render {

inline constexpr bool kWrapGameCalls = FRAMETRACE_HOOKS != 0;

// Optional decoupled trace callbacks registered by Layer 5 frametrace (zero L3 -> L5 coupling).
struct NvnTraceHooks {
  void (*on_set_render_targets)(NvnCommandBuffer* cmd, int num_colors,
                                NvnTexture* const* colors, const NvnTexture* depth) noexcept = nullptr;
  void (*on_draw)(NvnCommandBuffer* cmd, u32 kind, u32 count) noexcept = nullptr;
  // The handle EndRecording returned.
  void (*on_end_recording)(NvnCommandBuffer* cmd, NvnHandle handle) noexcept = nullptr;
  void (*on_queue_submit)(NvnQueue* queue, int num_cmds, const NvnHandle* handles) noexcept = nullptr;
  // Render thread, at each of the game's presents, before anything of ours is drawn on it: the
  // swapchain texture presented.
  void (*on_present)(const NvnTexture* presented) noexcept = nullptr;
};

// A texture's width, height and format (NVN's own queries), or false when NVN isn't loaded yet or
// `texture` isn't readable memory.
bool nvn_texture_info(uptr texture, int& width, int& height, int& format) noexcept;

// Installs the GOT hook on nvnBootstrapLoader so we intercept NVN device/swapchain/present.
const char* nvn_hook_game(uptr main_base) noexcept;

// Registers optional NVN command tracing hooks (nullptr disables).
void nvn_set_trace_hooks(const NvnTraceHooks* hooks) noexcept;

// Remote "texdump <hex texture> [bytes a pixel]": that texture's rows (as many as frame advance's
// kept picture holds) copied at the next present; nvn_texdump_write then writes them, after a
// 16-byte header (width, height, format, rows), to sloperinaGZ/dump/texture.bin. 0: nothing.
void nvn_request_texdump(uptr texture, int bpp) noexcept;
// Game thread, each frame: writes a finished texdump.
void nvn_texdump_write() noexcept;

// Frame advance: paused, the game's picture is kept at each of its presents (from the frame let
// through before the hold), for nvn_present_held; running, it's dropped.
void nvn_freeze(bool paused) noexcept;

// While frame advance holds the game's thread (the game presents nothing then): presents the kept
// picture with the menu, notices and overlays drawn over it afresh. False if nothing was presented.
bool nvn_present_held() noexcept;

// Presents made by the game, and by nvn_present_held.
u32 nvn_presents() noexcept;
u32 nvn_held_presents() noexcept;

// The HUD test: in each presented frame, the top left quarter of `target` is cleared to magenta
// at its `bind`th bind on a command buffer (`cmd`, or any with 0). A `target` or `bind` of 0 stops it.
void nvn_set_hud_test(uptr target, uptr cmd, int bind) noexcept;

// Each command buffer seen binding render targets, and its current run of binds of the HUD's
// picture. Returns how many were written.
usize nvn_hud_binds(std::span<uptr> cmds, std::span<int> runs) noexcept;

// The HUD's picture, the present count, and how many runs of binds of the picture ended at each
// length (15 for 15 or more), one item a line.
void nvn_hud_bind_log(StringSink& out) noexcept;

}  // namespace gz::render
