#include "render/scene_depth.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstring>

#include "core/alloc.hpp"
#include "core/triple_buffer.hpp"
#include "platform/log.hpp"
#include "platform/time.hpp"

namespace gz::render {

namespace {

constexpr int kNvnFmtDepth32F = 0x34;
constexpr int kNvnTarget2D = 1;
constexpr int kNvnTextureCompressible = 0x8;
constexpr int kNvnPoolCpuNoAccess = 0x1;
constexpr int kNvnPoolCompressible = 0x80;
constexpr u32 kLinesKeep = 30;              // presents the copy goes on after the overlay last asked
constexpr u32 kLinesFresh = 2;              // presents a copy is good for
constexpr i32 kLinesPixels = 1536 * 864;    // the copy's most pixels (the game's scene resolution)
constexpr int kNvnSyncFlushForCpu = 0x1;
constexpr int kNvnSyncTimeoutExpired = 2;
constexpr int kNvnOriginLowerLeft = 0;

constexpr usize kPageSize = 0x1000;
constexpr i32 kMinSceneW = 256;
constexpr u32 kSceneGonePresents = 4;
constexpr usize kSlots = 8;
constexpr usize kMaxAskedBars = 16;
constexpr usize kMaxPoints = 64;  // 16 bars * 4 probes
constexpr usize kPointBytes = 16;
constexpr usize kResultSize = kSlots * kMaxPoints * kPointBytes;
constexpr u32 kUnwritten = 0x7FC0DEADu;
constexpr u32 kReadAfterPresents = 2;
constexpr i32 kMaxTries = 30;
constexpr f32 kNoDepthMs = 500.0f;
constexpr f32 kPendingMs = 300.0f;
constexpr f32 kFadeMs = 140.0f;
constexpr f32 kForgetMs = 1000.0f;
constexpr usize kMaxKnown = 32;

using CopyTexToTexFn = void (*)(NvnCommandBuffer*, const NvnTexture*, const void*,
                                const NvnRegion*, const NvnTexture*, const void*,
                                const NvnRegion*, int);

struct DepthNvnFns {
  NvnPoolProcs pool;
  int (*tex_format)(const NvnTexture*) = nullptr;
  int (*tex_width)(const NvnTexture*) = nullptr;
  int (*tex_height)(const NvnTexture*) = nullptr;
  void (*copy_to_buffer)(NvnCommandBuffer*, const NvnTexture*, const void*, const NvnRegion*, u64,
                         int) = nullptr;
  bool (*sync_init)(NvnSync*, NvnDevice*) = nullptr;
  void (*queue_fence)(NvnQueue*, NvnSync*, int, int) = nullptr;
  int (*sync_wait)(const NvnSync*, u64) = nullptr;
  int (*window_origin)(const NvnDevice*) = nullptr;
  void (*tb_device)(void*, NvnDevice*) = nullptr;
  void (*tb_defaults)(void*) = nullptr;
  void (*tb_target)(void*, int) = nullptr;
  void (*tb_format)(void*, int) = nullptr;
  void (*tb_size)(void*, int, int) = nullptr;
  void (*tb_flags)(void*, int) = nullptr;
  usize (*tb_storage_size)(const void*) = nullptr;
  usize (*tb_storage_align)(const void*) = nullptr;
  void (*tb_storage)(void*, const NvnMemoryPool*, isize) = nullptr;
  bool (*texture_init)(void*, const void*) = nullptr;
};

struct AskBatch {
  usize n_points = 0;
  usize n_bars = 0;
  std::array<f32, kMaxPoints> x{};
  std::array<f32, kMaxPoints> y{};
  std::array<f32, kMaxPoints> depth{};
  std::array<u8, kMaxPoints> bar_idx{};
  std::array<uptr, kMaxAskedBars> bar_id{};
};

enum SlotState : i32 {
  kSlotFree = 0,
  kSlotRecorded = 1,
  kSlotFenced = 2,
};

struct KnownBar {
  uptr id = 0;
  bool told = false;
  bool hidden = false;
  f32 shown = 0.0f;
  u64 born = 0;
  u64 drawn = 0;
};

constinit DepthNvnFns g_fns{};
constinit CopyTexToTexFn g_orig_copy_tex = nullptr;
constinit std::atomic<bool> g_ready{false};
constinit bool g_failed = false;
constinit bool g_lower_left = true;
// Set (game thread) while the world is covered (item wheel): depth sampling pauses and bars keep
// their last visibility instead of timing out to fully shown.
constinit std::atomic<bool> g_keep_last{false};
constinit std::atomic<const char*> g_notice_later{nullptr};

constinit std::atomic<u32> g_presents{0};
constinit u32 g_scene_area = 0;
constinit u32 g_scene_seen = 0;

constinit TripleBuffer<AskBatch> g_ask_channel{};
constinit std::array<std::atomic<i32>, kSlots> g_slot_state{};
constinit std::array<AskBatch, kSlots> g_slot_ask{};
constinit std::array<u32, kSlots> g_slot_fenced{};
constinit std::array<i32, kSlots> g_slot_tries{};
constinit std::array<NvnSync, kSlots> g_slot_sync{};
constinit NvnMemoryPool g_result_pool{};
constinit GameBuf g_result_mem{};

constinit std::array<KnownBar, kMaxKnown> g_known{};

constinit NvnDevice* g_device = nullptr;
constinit NvnMemoryPool g_line_pool{};
constinit NvnObj g_line_texture{};
constinit GameBuf g_line_mem{};
constinit i32 g_line_w = 0;
constinit i32 g_line_h = 0;
constinit std::atomic<bool> g_line_failed{false};
constinit std::atomic<bool> g_line_primed{false};
constinit std::atomic<u32> g_lines_asked{0};
constinit std::atomic<u32> g_line_copied{0};
constinit std::atomic<bool> g_line_any{false};
constinit u64 g_last_result = 0;

f32 ms_between(u64 then, u64 now) noexcept {
  const u64 freq = platform::tick_frequency();
  if (freq == 0 || now <= then)
    return 0.0f;
  return static_cast<f32>(now - then) * 1000.0f / static_cast<f32>(freq);
}

volatile u32* result_at(usize slot, usize i) noexcept {
  return reinterpret_cast<volatile u32*>(g_result_mem.data() +
                                         (slot * kMaxPoints + i) * kPointBytes);
}

bool init_depth_nvn(NvnGetProcFn get_proc, NvnDevice* dev) noexcept {
  if (!get_proc || !dev || !g_orig_copy_tex)
    return false;
  const char* missing = "nvnMemoryPool";
  auto fetch = [&]<typename Fn>(Fn& dst, const char* name) -> bool {
    dst = reinterpret_cast<Fn>(get_proc(dev, name));
    if (!dst)
      missing = name;
    return dst != nullptr;
  };
  auto& f = g_fns;
  if (!(f.pool.load(dev, get_proc, &missing) && fetch(f.tex_format, "nvnTextureGetFormat") &&
        fetch(f.tex_width, "nvnTextureGetWidth") && fetch(f.tex_height, "nvnTextureGetHeight") &&
        fetch(f.copy_to_buffer, "nvnCommandBufferCopyTextureToBuffer") &&
        fetch(f.sync_init, "nvnSyncInitialize") && fetch(f.queue_fence, "nvnQueueFenceSync") &&
        fetch(f.sync_wait, "nvnSyncWait") &&
        fetch(f.window_origin, "nvnDeviceGetWindowOriginMode") &&
        fetch(f.tb_device, "nvnTextureBuilderSetDevice") &&
        fetch(f.tb_defaults, "nvnTextureBuilderSetDefaults") &&
        fetch(f.tb_target, "nvnTextureBuilderSetTarget") &&
        fetch(f.tb_format, "nvnTextureBuilderSetFormat") &&
        fetch(f.tb_size, "nvnTextureBuilderSetSize2D") &&
        fetch(f.tb_flags, "nvnTextureBuilderSetFlags") &&
        fetch(f.tb_storage_size, "nvnTextureBuilderGetStorageSize") &&
        fetch(f.tb_storage_align, "nvnTextureBuilderGetStorageAlignment") &&
        fetch(f.tb_storage, "nvnTextureBuilderSetStorage") &&
        fetch(f.texture_init, "nvnTextureInitialize"))) {
    platform::log_printf("scene depth: NVN has no %s; the lines and bars show through as before", missing);
    g_failed = true;
    return false;
  }

  g_result_mem = GameBuf::alloc(kResultSize, kPageSize);
  bool ok = static_cast<bool>(g_result_mem) &&
            g_fns.pool.make_pool(dev, &g_result_pool, g_result_mem.data(), kResultSize,
                                 kNvnPoolCpuUncached | kNvnPoolGpuUncached);
  for (usize s = 0; s < kSlots && ok; ++s) {
    ok = g_fns.sync_init(&g_slot_sync[s], dev);
    g_slot_state[s].store(kSlotFree, std::memory_order_relaxed);
  }
  if (!ok) {
    platform::log_raw("scene depth: no memory or sync for the bars' read-back; they show through the scenery");
    g_failed = true;
    return false;
  }
  for (usize s = 0; s < kSlots; ++s)
    for (usize i = 0; i < kMaxPoints; ++i)
      *result_at(s, i) = kUnwritten;

  g_device = dev;
  g_lower_left = (g_fns.window_origin(dev) == kNvnOriginLowerLeft);
  g_ready.store(true, std::memory_order_release);
  platform::log_printf("scene depth ready (origin %s)", g_lower_left ? "lower left" : "upper left");
  return true;
}

bool is_scene_copy(const NvnTexture* src, const NvnRegion* sr, const NvnTexture* dst, i32& w,
                   i32& h) noexcept {
  if (!src || !dst || g_fns.tex_format(src) != kNvnFmtDepth32F ||
      g_fns.tex_format(dst) != kNvnFmtDepth32F) {
    return false;
  }
  w = g_fns.tex_width(src);
  h = g_fns.tex_height(src);
  if (w < kMinSceneW || g_fns.tex_width(dst) != w || g_fns.tex_height(dst) != h)
    return false;
  if (sr && (sr->x != 0 || sr->y != 0 || sr->w != w || sr->h != h))
    return false;
  const u32 area = static_cast<u32>(w) * static_cast<u32>(h);
  const u32 now = g_presents.load(std::memory_order_relaxed);
  if (now - g_scene_seen > kSceneGonePresents)
    g_scene_area = 0;
  if (area * 2u < g_scene_area)  // half-size depth copy
    return false;
  g_scene_area = area;
  g_scene_seen = now;
  return true;
}

void copy_points(NvnCommandBuffer* cmd, const NvnTexture* src, const void* view, i32 w,
                 i32 h) noexcept {
  (void)g_ask_channel.acquire();
  const auto& latest = g_ask_channel.read_buf();
  if (latest.n_points == 0)
    return;
  usize s = 0;
  while (s < kSlots && g_slot_state[s].load(std::memory_order_acquire) != kSlotFree)
    ++s;
  if (s == kSlots)
    return;
  g_slot_ask[s] = latest;
  const auto& a = g_slot_ask[s];
  const u64 base_addr =
      g_fns.pool.address(&g_result_pool) + static_cast<u64>(s * kMaxPoints * kPointBytes);
  for (usize i = 0; i < a.n_points; ++i) {
    i32 px = static_cast<i32>(a.x[i] * static_cast<f32>(w));
    i32 py = static_cast<i32>((g_lower_left ? (1.0f - a.y[i]) : a.y[i]) * static_cast<f32>(h));
    px = std::clamp(px, 0, w - 1);
    py = std::clamp(py, 0, h - 1);
    const NvnRegion texel{px, py, 0, 1, 1, 1};
    g_fns.copy_to_buffer(cmd, src, view, &texel, base_addr + static_cast<u64>(i * kPointBytes), 0);
  }
  g_slot_state[s].store(kSlotRecorded, std::memory_order_release);
}

void wrap_copy_tex_to_tex(NvnCommandBuffer* cmd, const NvnTexture* src, const void* src_view,
                          const NvnRegion* src_reg, const NvnTexture* dst,
                          const void* dst_view, const NvnRegion* dst_reg, int flags) {
  if (g_orig_copy_tex)
    g_orig_copy_tex(cmd, src, src_view, src_reg, dst, dst_view, dst_reg, flags);
  i32 w = 0, h = 0;
  if (!g_ready.load(std::memory_order_acquire) || !cmd || !is_scene_copy(src, src_reg, dst, w, h))
    return;
  // The scene's depth into ours, scaled to its size (the game's barrier before its copy covers it).
  const u32 now = g_presents.load(std::memory_order_relaxed);
  if (g_line_primed.load(std::memory_order_acquire) &&
      !g_line_failed.load(std::memory_order_relaxed) &&
      now - g_lines_asked.load(std::memory_order_relaxed) <= kLinesKeep) {
    const NvnRegion from{0, 0, 0, w, h, 1};
    const NvnRegion into{0, 0, 0, g_line_w, g_line_h, 1};
    g_orig_copy_tex(cmd, src, src_view, &from, reinterpret_cast<const NvnTexture*>(&g_line_texture),
                    nullptr, &into, 0);
    g_line_copied.store(now, std::memory_order_relaxed);
    g_line_any.store(true, std::memory_order_release);
  }
  if (!g_keep_last.load(std::memory_order_relaxed))
    copy_points(cmd, src, src_view, w, h);
}

i32 known_slot(uptr id, u64 now, bool make) noexcept {
  i32 free_slot = -1;
  for (usize i = 0; i < kMaxKnown; ++i) {
    if (g_known[i].drawn != 0 && g_known[i].id == id)
      return static_cast<i32>(i);
    if (free_slot < 0 && (g_known[i].drawn == 0 || ms_between(g_known[i].drawn, now) > kForgetMs))
      free_slot = static_cast<i32>(i);
  }
  if (!make || free_slot < 0)
    return -1;
  auto& k = g_known[static_cast<usize>(free_slot)];
  k.id = id;
  k.told = false;
  k.hidden = false;
  k.shown = 0.0f;
  k.born = now;
  k.drawn = now;
  return free_slot;
}

bool read_slot(usize s, u64 now) noexcept {
  const auto& a = g_slot_ask[s];
  std::array<bool, kMaxAskedBars> shows{};
  for (usize i = 0; i < a.n_points; ++i) {
    const u32 bits = *result_at(s, i);
    if (bits == kUnwritten)
      return false;
    if (!(std::bit_cast<f32>(bits) < a.depth[i]))
      shows[a.bar_idx[i]] = true;
  }
  for (usize b = 0; b < a.n_bars; ++b) {
    const i32 k = known_slot(a.bar_id[b], now, false);
    if (k >= 0) {
      g_known[static_cast<usize>(k)].told = true;
      g_known[static_cast<usize>(k)].hidden = !shows[b];
    }
  }
  g_last_result = now;
  return true;
}

bool make_line_texture(i32 w, i32 h) noexcept {
  NvnObj tb{};
  g_fns.tb_device(&tb, g_device);
  g_fns.tb_defaults(&tb);
  g_fns.tb_target(&tb, kNvnTarget2D);
  g_fns.tb_format(&tb, kNvnFmtDepth32F);
  g_fns.tb_size(&tb, w, h);
  g_fns.tb_flags(&tb, kNvnTextureCompressible);
  usize align = g_fns.tb_storage_align(&tb);
  if (align < kPageSize)
    align = kPageSize;
  const usize size = (g_fns.tb_storage_size(&tb) + align - 1) / align * align;
  g_line_mem = GameBuf::alloc(size, align);
  if (!g_line_mem ||
      !g_fns.pool.make_pool(g_device, &g_line_pool, g_line_mem.data(), size,
                            kNvnPoolCpuNoAccess | kNvnPoolGpuCached | kNvnPoolCompressible)) {
    platform::log_printf("scene depth: no memory for the lines' depth (%u KiB); they show through Link",
                         static_cast<unsigned>(size / 1024));
    g_notice_later.store("air walls: no memory to hide them behind Link", std::memory_order_release);
    g_line_mem = {};
    return false;
  }
  g_fns.tb_storage(&tb, &g_line_pool, 0);
  if (!g_fns.texture_init(&g_line_texture, &tb)) {
    platform::log_raw("scene depth: the lines' depth texture didn't initialise");
    return false;
  }
  g_line_w = w;
  g_line_h = h;
  platform::log_printf("scene depth: the lines' depth %dx%d (%u KiB)", w, h,
                       static_cast<unsigned>(size / 1024));
  return true;
}

}  // namespace

std::optional<SceneDepthLines> scene_depth_lines(i32 area_w, i32 area_h) noexcept {
  const u32 now = g_presents.load(std::memory_order_relaxed);
  g_lines_asked.store(now, std::memory_order_relaxed);
  if (!g_ready.load(std::memory_order_acquire) || g_line_failed.load(std::memory_order_relaxed) ||
      area_w <= 0 || area_h <= 0)
    return std::nullopt;
  if (!g_line_mem) {
    f32 k = 1.0f;
    while (static_cast<f32>(area_w) * k * static_cast<f32>(area_h) * k > static_cast<f32>(kLinesPixels))
      k *= 0.99f;
    if (!make_line_texture(static_cast<i32>(static_cast<f32>(area_w) * k) & ~7,
                           static_cast<i32>(static_cast<f32>(area_h) * k) & ~7)) {
      g_line_failed.store(true, std::memory_order_relaxed);
      return std::nullopt;
    }
  }
  const auto* tex = reinterpret_cast<const NvnTexture*>(&g_line_texture);
  if (!g_line_primed.load(std::memory_order_acquire))
    return SceneDepthLines{tex, g_line_w, g_line_h, true};
  const bool fresh = now - g_line_copied.load(std::memory_order_relaxed) <= kLinesFresh ||
                     g_keep_last.load(std::memory_order_relaxed);
  if (!g_line_any.load(std::memory_order_acquire) || !fresh)
    return std::nullopt;
  return SceneDepthLines{tex, g_line_w, g_line_h, false};
}

void scene_depth_primed() noexcept { g_line_primed.store(true, std::memory_order_release); }

void scene_depth_lines_give_up() noexcept { g_line_failed.store(true, std::memory_order_relaxed); }

const char* scene_depth_take_notice() noexcept {
  return g_notice_later.exchange(nullptr, std::memory_order_acquire);
}

void* scene_depth_wrap(std::string_view name, void* proc) noexcept {
  if (name == "nvnCommandBufferCopyTextureToTexture" && proc) {
    g_orig_copy_tex = reinterpret_cast<CopyTexToTexFn>(proc);
    return reinterpret_cast<void*>(&wrap_copy_tex_to_tex);
  }
  return nullptr;
}

void scene_depth_present(NvnGetProcFn get_proc, NvnDevice* device, NvnQueue* queue) noexcept {
  const u32 cur_presents = g_presents.fetch_add(1, std::memory_order_relaxed) + 1u;
  if (!g_ready.load(std::memory_order_acquire)) {
    if (g_failed || !init_depth_nvn(get_proc, device))
      return;
  }
  if (!queue)
    return;
  const u64 now = platform::monotonic_ticks();
  for (usize s = 0; s < kSlots; ++s) {
    const i32 st = g_slot_state[s].load(std::memory_order_acquire);
    if (st == kSlotRecorded) {
      g_fns.queue_fence(queue, &g_slot_sync[s], kNvnSyncAllGpuComplete, kNvnSyncFlushForCpu);
      g_slot_fenced[s] = cur_presents;
      g_slot_tries[s] = 0;
      g_slot_state[s].store(kSlotFenced, std::memory_order_release);
    } else if (st == kSlotFenced && cur_presents - g_slot_fenced[s] >= kReadAfterPresents) {
      if (g_fns.sync_wait(&g_slot_sync[s], 0) >= kNvnSyncTimeoutExpired)
        continue;
      if (!read_slot(s, now) && ++g_slot_tries[s] < kMaxTries) {
        g_fns.queue_fence(queue, &g_slot_sync[s], kNvnSyncAllGpuComplete, kNvnSyncFlushForCpu);
        g_slot_fenced[s] = cur_presents;
        continue;
      }
      for (usize i = 0; i < kMaxPoints; ++i)
        *result_at(s, i) = kUnwritten;
      g_slot_state[s].store(kSlotFree, std::memory_order_release);
    }
  }
}

void scene_depth_ask_bars(std::span<const DepthBarProbe> probes) noexcept {
  if (!g_ready.load(std::memory_order_acquire))
    return;
  auto& a = g_ask_channel.write_buf();
  a.n_points = 0;
  a.n_bars = 0;
  for (const auto& p : probes) {
    if (a.n_points >= kMaxPoints)
      break;
    // Find or register bar_id in this batch.
    usize bidx = a.n_bars;
    for (usize b = 0; b < a.n_bars; ++b) {
      if (a.bar_id[b] == p.id) {
        bidx = b;
        break;
      }
    }
    if (bidx == a.n_bars) {
      if (a.n_bars >= kMaxAskedBars)
        continue;
      a.bar_id[a.n_bars++] = p.id;
    }
    a.x[a.n_points] = p.x;
    a.y[a.n_points] = p.y;
    a.depth[a.n_points] = p.ref_depth;
    a.bar_idx[a.n_points] = static_cast<u8>(bidx);
    ++a.n_points;
  }
  g_ask_channel.publish();
}

f32 scene_depth_bar_alpha(uptr id, u64 now_ticks) noexcept {
  if (!g_ready.load(std::memory_order_acquire) || g_last_result == 0)
    return 1.0f;
  const bool keep = g_keep_last.load(std::memory_order_relaxed);
  if (!keep && ms_between(g_last_result, now_ticks) > kNoDepthMs)
    return 1.0f;
  const i32 k = known_slot(id, now_ticks, true);
  if (k < 0)
    return 1.0f;
  auto& kb = g_known[static_cast<usize>(k)];
  const f32 dt = ms_between(kb.drawn, now_ticks);
  kb.drawn = now_ticks;
  const bool show = kb.told ? !kb.hidden : (ms_between(kb.born, now_ticks) > kPendingMs);
  const f32 step = dt / kFadeMs;
  const f32 v = std::clamp(kb.shown + (show ? step : -step), 0.0f, 1.0f);
  kb.shown = v;
  return v * v * (3.0f - 2.0f * v);
}

void scene_depth_set_keep_last(bool keep) noexcept {
  g_keep_last.store(keep, std::memory_order_relaxed);
}

void scene_depth_reset() noexcept {
  g_last_result = 0;
  for (auto& k : g_known)
    k = {};
}

}  // namespace gz::render
