#pragma once

// State shared by the gpu_context / gpu_atlas / gpu_draw units: the NVN procs, pools, textures,
// atlas map and the frame's quads.

#include <array>
#include <atomic>
#include <optional>

#include "core/alloc.hpp"
#include "render/gpu/gpu_context.hpp"

namespace gz::render::gpu::detail {

inline constexpr usize kPage = 0x1000;
inline constexpr usize kSlots = 2;
inline constexpr usize kElementSize = 0x100;
inline constexpr usize kElementWords = 46;
inline constexpr usize kUniformSize = 0x100;
inline constexpr int kPoolEntries = 512;
inline constexpr usize kCodeAlign = 0x100;
inline constexpr usize kCodePadding = 0x800;
inline constexpr usize kCmdReserve = 0x4000;  // kept free (nvn_hook's own commands, the restore)


enum : int {
  kPoolCpuUncached = 0x02,
  kPoolCpuCached = 0x04,
  kPoolGpuCached = 0x20,
  kPoolShaderCode = 0x40,
  kStageVertex = 0,
  kStageFragment = 1,
  kStagesGraphics = 0xFF,
  kBlendSrcAlpha = 5,
  kBlendOneMinusSrcAlpha = 6,
  kBlendAdd = 1,
  kFaceNone = 0,
  kPrimTriangleStrip = 5,
  kFmtRg8 = 0x0D,
  kFmtRg32f = 0x16,
  kFmtRgba8 = 0x25,
  kTarget2D = 1,
  kSwizzleR = 2,
  kSwizzleG = 3,
  kSwizzleB = 4,
  kSwizzleA = 5,
  kFilterLinear = 1,
  kWrapClampToEdge = 7,
  kBarrierOrderPrimitives = 1,
  kBarrierOrderFragments = 2,
  kBarrierInvalidateTexture = 0x10,
  kBarrierInvalidateTextureDescriptor = 0x40,
  kInfoTexDescSize = 0xF,
  kInfoSmpDescSize = 0x10,
  kInfoReservedTex = 0x11,
  kInfoReservedSmp = 0x12,
  kFmtR8 = 0x01,
  kSwizzleOne = 1,
  kTextureCompressible = 0x8,
  kDepthFuncLess = 2,
  kDepthFuncLequal = 4,
  kDepthFuncAlways = 8,
  kDepthModeNearIsMinusW = 0,
  kOriginLowerLeft = 0,
  kClearAllChannels = 0xF,
};

struct ShaderData {
  u64 data;
  const void* control;
};

// X(member, "nvnProcName", return type, (params)): drives both the proc struct and its loader.
#define GPU_NVN_REQUIRED(X) \
  X(program_init, "nvnProgramInitialize", bool, (NvnProgram*, NvnDevice*)) \
  X(program_set_shaders, "nvnProgramSetShaders", bool, (NvnProgram*, int, const ShaderData*)) \
  X(blend_defaults, "nvnBlendStateSetDefaults", void, (void*)) \
  X(blend_target, "nvnBlendStateSetBlendTarget", void, (void*, int)) \
  X(blend_func, "nvnBlendStateSetBlendFunc", void, (void*, int, int, int, int)) \
  X(blend_equation, "nvnBlendStateSetBlendEquation", void, (void*, int, int)) \
  X(colour_defaults, "nvnColorStateSetDefaults", void, (void*)) \
  X(colour_blend_enable, "nvnColorStateSetBlendEnable", void, (void*, int, bool)) \
  X(channel_defaults, "nvnChannelMaskStateSetDefaults", void, (void*)) \
  X(multisample_defaults, "nvnMultisampleStateSetDefaults", void, (void*)) \
  X(polygon_defaults, "nvnPolygonStateSetDefaults", void, (void*)) \
  X(polygon_cull, "nvnPolygonStateSetCullFace", void, (void*, int)) \
  X(depth_defaults, "nvnDepthStencilStateSetDefaults", void, (void*)) \
  X(depth_test, "nvnDepthStencilStateSetDepthTestEnable", void, (void*, bool)) \
  X(depth_write, "nvnDepthStencilStateSetDepthWriteEnable", void, (void*, bool)) \
  X(attrib_defaults, "nvnVertexAttribStateSetDefaults", void, (NvnVertexAttribState*)) \
  X(attrib_format, "nvnVertexAttribStateSetFormat", void, (NvnVertexAttribState*, int, isize)) \
  X(attrib_stream, "nvnVertexAttribStateSetStreamIndex", void, (NvnVertexAttribState*, int)) \
  X(stream_defaults, "nvnVertexStreamStateSetDefaults", void, (NvnVertexStreamState*)) \
  X(stream_stride, "nvnVertexStreamStateSetStride", void, (NvnVertexStreamState*, isize)) \
  X(tb_device, "nvnTextureBuilderSetDevice", void, (void*, NvnDevice*)) \
  X(tb_defaults, "nvnTextureBuilderSetDefaults", void, (void*)) \
  X(tb_target, "nvnTextureBuilderSetTarget", void, (void*, int)) \
  X(tb_format, "nvnTextureBuilderSetFormat", void, (void*, int)) \
  X(tb_size, "nvnTextureBuilderSetSize2D", void, (void*, int, int)) \
  X(tb_levels, "nvnTextureBuilderSetLevels", void, (void*, int)) \
  X(tb_flags, "nvnTextureBuilderSetFlags", void, (void*, int)) \
  X(tb_swizzle, "nvnTextureBuilderSetSwizzle", void, (void*, int, int, int, int)) \
  X(tb_storage_size, "nvnTextureBuilderGetStorageSize", usize, (const void*)) \
  X(tb_storage_align, "nvnTextureBuilderGetStorageAlignment", usize, (const void*)) \
  X(tb_storage, "nvnTextureBuilderSetStorage", void, (void*, const NvnMemoryPool*, isize)) \
  X(texture_init, "nvnTextureInitialize", bool, (void*, const void*)) \
  X(sb_device, "nvnSamplerBuilderSetDevice", void, (void*, NvnDevice*)) \
  X(sb_defaults, "nvnSamplerBuilderSetDefaults", void, (void*)) \
  X(sb_filter, "nvnSamplerBuilderSetMinMagFilter", void, (void*, int, int)) \
  X(sb_wrap, "nvnSamplerBuilderSetWrapMode", void, (void*, int, int, int)) \
  X(sampler_init, "nvnSamplerInitialize", bool, (void*, const void*)) \
  X(texture_pool_init, "nvnTexturePoolInitialize", bool, (void*, const NvnMemoryPool*, isize, int)) \
  X(sampler_pool_init, "nvnSamplerPoolInitialize", bool, (void*, const NvnMemoryPool*, isize, int)) \
  X(texture_pool_register, "nvnTexturePoolRegisterTexture", void, (const void*, int, const void*, const void*)) \
  X(sampler_pool_register, "nvnSamplerPoolRegisterSampler", void, (const void*, int, const void*)) \
  X(texture_handle, "nvnDeviceGetTextureHandle", NvnHandle, (const NvnDevice*, int, int)) \
  X(cmd_render_enable, "nvnCommandBufferSetRenderEnable", void, (NvnCommandBuffer*, bool)) \
  X(cmd_targets, "nvnCommandBufferSetRenderTargets", void, (NvnCommandBuffer*, int, NvnTexture* const*, const void* const*, const void*, const void*)) \
  X(cmd_viewport, "nvnCommandBufferSetViewport", void, (NvnCommandBuffer*, int, int, int, int)) \
  X(cmd_scissor, "nvnCommandBufferSetScissor", void, (NvnCommandBuffer*, int, int, int, int)) \
  X(cmd_program, "nvnCommandBufferBindProgram", void, (NvnCommandBuffer*, const NvnProgram*, int)) \
  X(cmd_blend, "nvnCommandBufferBindBlendState", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_colour, "nvnCommandBufferBindColorState", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_channels, "nvnCommandBufferBindChannelMaskState", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_multisample, "nvnCommandBufferBindMultisampleState", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_polygon, "nvnCommandBufferBindPolygonState", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_depth, "nvnCommandBufferBindDepthStencilState", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_attribs, "nvnCommandBufferBindVertexAttribState", void, (NvnCommandBuffer*, int, const NvnVertexAttribState*)) \
  X(cmd_streams, "nvnCommandBufferBindVertexStreamState", void, (NvnCommandBuffer*, int, const NvnVertexStreamState*)) \
  X(cmd_vertex_buffer, "nvnCommandBufferBindVertexBuffer", void, (NvnCommandBuffer*, int, NvnAddr, usize)) \
  X(cmd_uniform, "nvnCommandBufferBindUniformBuffer", void, (NvnCommandBuffer*, int, int, NvnAddr, usize)) \
  X(cmd_storage, "nvnCommandBufferBindStorageBuffer", void, (NvnCommandBuffer*, int, int, NvnAddr, usize)) \
  X(cmd_texture_pool, "nvnCommandBufferSetTexturePool", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_sampler_pool, "nvnCommandBufferSetSamplerPool", void, (NvnCommandBuffer*, const void*)) \
  X(cmd_texture, "nvnCommandBufferBindTexture", void, (NvnCommandBuffer*, int, int, NvnHandle)) \
  X(cmd_draw, "nvnCommandBufferDrawArrays", void, (NvnCommandBuffer*, int, int, int)) \
  X(cmd_copy_to_texture, "nvnCommandBufferCopyBufferToTexture", void, (NvnCommandBuffer*, NvnAddr, const void*, const void*, const NvnRegion*, int)) \
  X(cmd_barrier, "nvnCommandBufferBarrier", void, (NvnCommandBuffer*, int))

#define GPU_NVN_OPTIONAL(X) \
  X(device_get_int, "nvnDeviceGetInteger", void, (const NvnDevice*, int, int*)) \
  X(device_origin, "nvnDeviceGetWindowOriginMode", int, (const NvnDevice*)) \
  X(cmd_copy_stride, "nvnCommandBufferSetCopyRowStride", void, (NvnCommandBuffer*, isize)) \
  X(cmd_free, "nvnCommandBufferGetCommandMemoryFree", usize, (const NvnCommandBuffer*)) \
  X(tb_packaged_layout, "nvnTextureBuilderSetPackagedTextureLayout", void, (void*, const u8*)) \
  X(pool_flush, "nvnMemoryPoolFlushMappedRange", void, (const NvnMemoryPool*, isize, usize))

// Needed together for hiding overlay lines and faces behind the scenery.
#define GPU_NVN_DEPTH(X) \
  X(depth_func, "nvnDepthStencilStateSetDepthFunc", void, (void*, int)) \
  X(cmd_depth_range, "nvnCommandBufferSetDepthRange", void, (NvnCommandBuffer*, f32, f32)) \
  X(cmd_clear_depth, "nvnCommandBufferClearDepthStencil", void, (NvnCommandBuffer*, f32, bool, int, int)) \
  X(depth_mode, "nvnDeviceGetDepthMode", int, (const NvnDevice*)) \
  X(cmd_clear_colour, "nvnCommandBufferClearColor", void, (NvnCommandBuffer*, int, const f32*, int)) \
  X(view_defaults, "nvnTextureViewSetDefaults", void, (void*)) \
  X(view_swizzle, "nvnTextureViewSetSwizzle", void, (void*, int, int, int, int))

struct GpuNvn {
  NvnPoolProcs pool{};
#define X(n, str, ret, args) ret(*n) args = nullptr;
  GPU_NVN_REQUIRED(X)
  GPU_NVN_OPTIONAL(X)
  GPU_NVN_DEPTH(X)
#undef X
};

inline constinit GpuNvn g{};
inline constinit NvnDevice* g_dev = nullptr;
// written on the render thread, read on the game thread too (gpu_ui_ready)
inline constinit std::atomic<bool> g_ready{false};
inline constinit std::atomic<bool> g_failed{false};

inline constinit NvnMemoryPool g_code_pool{};
inline constinit GameBuf g_code_mem{};
inline constinit NvnProgram g_programs[2]{};

inline constinit NvnMemoryPool g_data_pool{};
inline constinit GameBuf g_data_mem{};
inline constinit NvnAddr g_data_gpu = 0;

inline constinit usize g_off_vertices = 0;
inline constinit usize g_off_shadow = 0;
inline constinit usize g_off_material = 0;
inline constinit usize g_off_view = 0;
inline constinit usize g_off_textures = 0;
inline constinit usize g_off_samplers = 0;
inline constinit usize g_off_elements = 0;
inline constinit usize g_off_staging = 0;
inline constinit usize g_off_icon_staging = 0;
inline constinit usize g_off_atlas = 0;
inline constinit usize g_off_icon_atlas = 0;

inline constinit NvnObj g_atlas{};
inline constinit NvnObj g_icon_atlas{};
inline constinit NvnObj g_sampler{};
inline constinit NvnObj g_texture_pool{};
inline constinit NvnObj g_sampler_pool{};
inline constinit NvnHandle g_atlas_handle = 0;
inline constinit NvnHandle g_icon_handle = 0;
inline constinit int g_our_tex_id = 0;
inline constinit int g_our_smp_id = 0;
inline constinit NvnMemoryPool g_ctrl_pool{};
// The game's pictures (game_image.hpp's shared batch: the controllers first), by shared index.
inline constinit NvnObj g_ctrl_tex[kSharedPics]{};
inline constinit NvnHandle g_ctrl_handle[kSharedPics]{};
inline constinit bool g_ctrl_ok[kSharedPics]{};
inline constinit bool g_ctrl_init_tried = false;
inline constinit bool g_descriptors_dirty = true;
inline constinit std::array<bool, kIconAtlasSlots> g_icon_uploaded{};
inline constinit u32 g_last_icon_ver = 0;

inline constinit NvnObj g_blend{};
inline constinit NvnObj g_colour{};
inline constinit NvnObj g_channels{};
inline constinit NvnObj g_multisample{};
inline constinit NvnObj g_polygon{};
inline constinit NvnObj g_depth{};
inline constinit NvnVertexAttribState g_attribs[2]{};
inline constinit NvnVertexStreamState g_streams[1]{};

// gz's glyph map: 2048 hash slots (a power of two), filled to 3/4 at most.
inline constexpr usize kAtlasSlots = 2048;
inline constinit std::array<AtlasEntry, kAtlasSlots * 3 / 4> g_atlas_map{};
inline constinit std::array<u16, kAtlasSlots> g_atlas_index{};  // an entry of g_atlas_map plus one, 0: empty
inline constinit usize g_atlas_count = 0;
// The atlas ran out of room: started afresh at the next frame, once the GPU is done with it.
inline constinit bool g_atlas_full = false;
inline constinit i32 g_atlas_cx = 1;
inline constinit i32 g_atlas_cy = 1;
inline constinit i32 g_atlas_row_h = 0;
inline constinit i32 g_dirty_y0 = kAtlasH;
inline constinit i32 g_dirty_y1 = 0;

inline constinit std::array<Quad, kMaxQuads> g_quads{};
inline constinit usize g_n_quads = 0;
struct ColourMapping {
  GpuColor black{0, 0, 0, 0};
  GpuColor white{0, 0, 0, 0};
};
inline constinit std::array<ColourMapping, kMaxMaterials> g_mappings{};
inline constinit usize g_n_mappings = 0;

// The depth layer: R8 coverage at the scene depth copy's size. Depth-tested quads are drawn into
// it one colour at a time, in white with their alpha, against that depth; it is then laid over the
// picture in that colour (sampled as 1, 1, 1, R).
inline constinit bool g_depth_usable = false;
inline constinit NvnObj g_depth_tested{};
inline constinit NvnObj g_depth_beyond{};
inline constinit NvnObj g_depth_far{};
inline constinit usize g_off_world = 0;
inline constinit usize g_off_mask = 0;
inline constinit usize g_off_materials = 0;  // kSlots x kMaxMaterials uniforms
inline constinit NvnMemoryPool g_layer_pool{};
inline constinit NvnObj g_layer{};
inline constinit NvnObj g_layer_view{};
inline constinit GameBuf g_layer_mem{};
inline constinit i32 g_layer_w = 0;
inline constinit i32 g_layer_h = 0;
inline constinit NvnHandle g_layer_handle = 0;
inline constinit bool g_layer_failed = false;
inline constinit const NvnTexture* g_frame_depth = nullptr;
inline constinit bool g_frame_depth_clear = false;
inline constinit std::array<GpuColor, kLayerColours> g_layer_colours{};
inline constinit std::array<bool, kLayerColours> g_layer_scene{};
inline constinit std::optional<OverlayLinkBox> g_frame_link{};
inline constinit usize g_n_layer_colours = 0;
inline constinit f32 g_world[16]{};  // world points to clip space, column-major
inline constexpr f32 kFaceNearer = 0.05f;  // units a face is tested nearer than it is
inline constexpr u8 kTexSlotLayer = 5;
// A game picture's texture slot (and id after g_our_tex_id): the controllers 2..4, the rest from 6.
constexpr u8 pic_tex_slot(usize i) noexcept { return static_cast<u8>(i < 3 ? 2 + i : 3 + i); }
constexpr bool is_pic_tex_slot(int slot) noexcept {
  return (slot >= 2 && slot <= 4) || (slot >= 6 && slot < 3 + static_cast<int>(kSharedPics));
}
constexpr usize pic_of_tex_slot(int slot) noexcept { return static_cast<usize>(slot <= 4 ? slot - 2 : slot - 3); }

// The clip z giving depth `d` (0..1): GL depth mode maps clip z -1..1 to depth 0..1.
f32 clip_z(f32 d) noexcept;

}  // namespace gz::render::gpu::detail
