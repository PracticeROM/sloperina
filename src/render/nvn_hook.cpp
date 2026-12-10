#include "render/nvn_hook.hpp"

#include <array>
#include <atomic>
#include <string_view>
#include <type_traits>

#include "core/alloc.hpp"
#include "platform/got.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "platform/svc.hpp"
#include "render/cpu_ui.hpp"
#include "render/gpu_ui.hpp"
#include "render/nvn_types.hpp"
#include "render/overlay3d.hpp"
#include "render/scene_depth.hpp"

extern "C" void* nvnBootstrapLoader(const char* name);

namespace gz::render {

namespace {

using BootstrapFn = void* (*)(const char*);
using PresentFn = void (*)(NvnQueue*, NvnWindow*, int);
using SetTexturesFn = void (*)(void*, int, NvnTexture* const*);
using DeviceInitFn = bool (*)(NvnDevice*, const void*);

constexpr usize kMaxTextures = 8;
constexpr usize kSlots = 2;
constexpr usize kPage = 0x1000;
constexpr usize kCmdMemSize = 0x40000;
constexpr usize kCtrlMemSize = 0x8000;
constexpr usize kPixelBufSize = 0x180000;  // 1.5 MiB per slot (CPU fallback)
constexpr usize kSlotPoolSize = kCmdMemSize + kPixelBufSize;
constexpr u64 kSlotWaitNs = 100'000'000ull;

struct NvnFns {
  NvnPoolProcs pool{};
  bool (*cmd_init)(NvnCommandBuffer*, NvnDevice*) = nullptr;
  void (*cmd_add_command)(NvnCommandBuffer*, const NvnMemoryPool*, isize, usize) = nullptr;
  void (*cmd_add_control)(NvnCommandBuffer*, void*, usize) = nullptr;
  void (*cmd_begin)(NvnCommandBuffer*) = nullptr;
  NvnHandle (*cmd_end)(NvnCommandBuffer*) = nullptr;
  void (*cmd_copy_to_texture)(NvnCommandBuffer*, NvnAddr, const NvnTexture*, const void*,
                              const NvnRegion*, int) = nullptr;
  void (*queue_submit)(NvnQueue*, int, const NvnHandle*) = nullptr;
  void (*queue_fence)(NvnQueue*, NvnSync*, int, int) = nullptr;
  bool (*sync_init)(NvnSync*, NvnDevice*) = nullptr;
  int (*sync_wait)(const NvnSync*, u64) = nullptr;
  int (*tex_width)(const NvnTexture*) = nullptr;
  int (*tex_height)(const NvnTexture*) = nullptr;
  int (*tex_format)(const NvnTexture*) = nullptr;
  void (*cmd_clear_color)(NvnCommandBuffer*, int, const f32*, int) = nullptr;
  void (*cmd_scissor)(NvnCommandBuffer*, int, int, int, int) = nullptr;
};

struct RenderSlot {
  GameBuf pool_mem{};
  GameBuf ctrl_mem{};
  NvnMemoryPool pool{};
  NvnCommandBuffer cmd{};
  NvnSync sync{};
  NvnAddr pool_gpu_addr = 0;
  bool fenced = false;
};

constinit void* g_next_bootstrap = nullptr;
constinit NvnGetProcFn g_real_getproc = nullptr;
constinit PresentFn g_real_present = nullptr;
constinit SetTexturesFn g_real_set_textures = nullptr;
constinit DeviceInitFn g_real_device_init = nullptr;
constinit NvnDevice* g_device = nullptr;
constinit std::array<NvnTexture*, kMaxTextures> g_swapchain{};
constinit int g_swapchain_count = 0;
constinit NvnFns g_fn{};
constinit std::array<RenderSlot, kSlots> g_slots{};
constinit usize g_cur_slot = 0;
constinit bool g_ready = false;
constinit bool g_failed = false;
constinit u32 g_fail_code = 0;
constinit std::atomic<u32> g_presents{0};
constinit std::atomic<bool> g_texdump_req{false};
constinit std::atomic<const NvnTraceHooks*> g_trace_hooks{nullptr};

using SetRtFn = void (*)(NvnCommandBuffer*, int, NvnTexture* const*, const void* const*,
                         const NvnTexture*, const void*);
using EndRecFn = NvnHandle (*)(NvnCommandBuffer*);
using QueueSubmitFn = void (*)(NvnQueue*, int, const NvnHandle*);

constinit SetRtFn g_real_set_rt = nullptr;
constinit EndRecFn g_real_end_rec = nullptr;
constinit QueueSubmitFn g_real_submit = nullptr;

// The HUD's picture: the game draws its scene and HUD into a texture of its own, and its last pass
// binds that texture, then the swapchain texture. Per command buffer: the target it bound last,
// how many binds of the picture it has made in a row, and (for the HUD test) how many binds of the
// test's target it has made in the current presented frame.
struct BindRun {
  uptr cmd = 0;
  const NvnTexture* last = nullptr;
  int run = 0;
  int k = 0;
};
constexpr usize kRunCmds = 32;
constexpr usize kRunHist = 16;
constinit std::array<BindRun, kRunCmds> g_runs{};
constinit usize g_n_runs = 0;
constinit u32 g_runs_frame = 0;
constinit std::array<u32, kRunHist> g_run_hist{};
constinit std::atomic<const NvnTexture*> g_hud_picture{nullptr};
constinit std::atomic<bool> g_runs_lock{false};

constinit std::atomic<uptr> g_hud_test_target{0};
constinit std::atomic<uptr> g_hud_test_cmd{0};
constinit std::atomic<int> g_hud_test_bind{0};

void runs_lock() noexcept {
  while (g_runs_lock.exchange(true, std::memory_order_acquire)) {
  }
}
void runs_unlock() noexcept { g_runs_lock.store(false, std::memory_order_release); }

bool is_swapchain(const NvnTexture* t) noexcept {
  for (int i = 0; i < g_swapchain_count; ++i)
    if (g_swapchain[static_cast<usize>(i)] == t)
      return true;
  return false;
}

// After the game's own SetRenderTargets, on whichever thread records `cmd`: the HUD's picture and
// its bind runs, and the HUD test's magenta clear of the target's top left quarter at its nth bind.
void after_set_rt(NvnCommandBuffer* cmd, const NvnTexture* target) noexcept {
  const uptr target_addr = reinterpret_cast<uptr>(target);
  const uptr cmd_addr = reinterpret_cast<uptr>(cmd);
  const u32 presents = g_presents.load(std::memory_order_relaxed);
  runs_lock();
  if (g_runs_frame != presents) {
    for (usize i = 0; i < g_n_runs; ++i)
      g_runs[i].k = 0;
    g_runs_frame = presents;
  }
  usize i = 0;
  while (i < g_n_runs && g_runs[i].cmd != cmd_addr)
    ++i;
  if (i == g_n_runs) {
    if (g_n_runs == kRunCmds) {
      runs_unlock();
      return;
    }
    g_runs[g_n_runs++] = BindRun{cmd_addr, nullptr, 0, 0};
  }
  BindRun& r = g_runs[i];
  const NvnTexture* before = r.last;
  r.last = target;
  if (is_swapchain(target) && before && !is_swapchain(before))
    g_hud_picture.store(before, std::memory_order_relaxed);
  const bool hud = target && target == g_hud_picture.load(std::memory_order_relaxed);
  if (r.run && !(hud && before == target))
    ++g_run_hist[static_cast<usize>(r.run) < kRunHist - 1 ? static_cast<usize>(r.run) : kRunHist - 1];
  r.run = hud ? (before == target ? r.run + 1 : 1) : 0;
  const uptr test_target = g_hud_test_target.load(std::memory_order_relaxed);
  const int k = test_target && target_addr == test_target ? ++r.k : 0;
  runs_unlock();

  const int bind = g_hud_test_bind.load(std::memory_order_relaxed);
  const uptr test_cmd = g_hud_test_cmd.load(std::memory_order_relaxed);
  if (k && k == bind && (!test_cmd || test_cmd == cmd_addr) && g_fn.cmd_clear_color &&
      g_fn.cmd_scissor && g_fn.tex_width && g_fn.tex_height) {
    static constexpr f32 kMagenta[4] = {1.0f, 0.0f, 1.0f, 1.0f};
    const int w = g_fn.tex_width(target), h = g_fn.tex_height(target);
    g_fn.cmd_scissor(cmd, 0, 0, w / 2, h / 2);
    g_fn.cmd_clear_color(cmd, 0, kMagenta, 0xF);
    g_fn.cmd_scissor(cmd, 0, 0, w, h);
  }
}

void hook_set_rt(NvnCommandBuffer* cmd, int num_colors, NvnTexture* const* colors,
                 const void* const* color_views, const NvnTexture* depth, const void* depth_view) {
  if (const auto* th = g_trace_hooks.load(std::memory_order_acquire); th && th->on_set_render_targets)
    th->on_set_render_targets(cmd, num_colors, colors, depth);
  g_real_set_rt(cmd, num_colors, colors, color_views, depth, depth_view);
  if (num_colors > 0 && colors && colors[0])
    after_set_rt(cmd, colors[0]);
}

NvnHandle hook_end_rec(NvnCommandBuffer* cmd) {
  if (const auto* th = g_trace_hooks.load(std::memory_order_acquire); th && th->on_end_recording)
    th->on_end_recording(cmd);
  return g_real_end_rec(cmd);
}

void hook_submit(NvnQueue* queue, int num_cmds, const NvnHandle* handles) {
  if (const auto* th = g_trace_hooks.load(std::memory_order_acquire); th && th->on_queue_submit)
    th->on_queue_submit(queue, num_cmds);
  g_real_submit(queue, num_cmds, handles);
}

bool load_nvn_procs() noexcept {
  if (!g_real_getproc || !g_device)
    return false;
  auto load = [&]<typename Fn>(Fn& dst, const char* name) -> bool {
    dst = reinterpret_cast<Fn>(g_real_getproc(g_device, name));
    return dst != nullptr;
  };
  return g_fn.pool.load(g_device, g_real_getproc) &&
         load(g_fn.cmd_init, "nvnCommandBufferInitialize") &&
         load(g_fn.cmd_add_command, "nvnCommandBufferAddCommandMemory") &&
         load(g_fn.cmd_add_control, "nvnCommandBufferAddControlMemory") &&
         load(g_fn.cmd_begin, "nvnCommandBufferBeginRecording") &&
         load(g_fn.cmd_end, "nvnCommandBufferEndRecording") &&
         load(g_fn.cmd_copy_to_texture, "nvnCommandBufferCopyBufferToTexture") &&
         load(g_fn.queue_submit, "nvnQueueSubmitCommands") &&
         load(g_fn.queue_fence, "nvnQueueFenceSync") &&
         load(g_fn.sync_init, "nvnSyncInitialize") &&
         load(g_fn.sync_wait, "nvnSyncWait") &&
         load(g_fn.tex_width, "nvnTextureGetWidth") &&
         load(g_fn.tex_height, "nvnTextureGetHeight") &&
         load(g_fn.tex_format, "nvnTextureGetFormat") &&
         (load(g_fn.cmd_clear_color, "nvnCommandBufferClearColor"),
          load(g_fn.cmd_scissor, "nvnCommandBufferSetScissor"), true);
}

bool init_render_slots() noexcept {
  if (g_ready)
    return true;
  if (g_failed)
    return false;
  if (!load_nvn_procs()) {
    g_failed = true;
    g_fail_code = g_device ? 1u : 4u;
    platform::log_raw("nvn: missing required NVN procs");
    return false;
  }

  for (auto& s : g_slots) {
    s.pool_mem = GameBuf::alloc(kSlotPoolSize, kPage);
    s.ctrl_mem = GameBuf::alloc(kCtrlMemSize, kPage);
    if (!s.pool_mem || !s.ctrl_mem) {
      g_failed = true;
      g_fail_code = 2u;
      platform::log_raw("nvn: failed to allocate render slot memory");
      return false;
    }
    const int pool_flags = (NvnPoolFlag::CpuUncached | NvnPoolFlag::GpuCached).raw();
    if (!g_fn.pool.make_pool(g_device, &s.pool, s.pool_mem.data(), kSlotPoolSize, pool_flags) ||
        !g_fn.cmd_init(&s.cmd, g_device) || !g_fn.sync_init(&s.sync, g_device)) {
      g_failed = true;
      g_fail_code = 3u;
      platform::log_raw("nvn: failed to initialize pool/cmd/sync");
      return false;
    }
    s.pool_gpu_addr = g_fn.pool.address(&s.pool);
    s.fenced = false;
  }
  g_ready = true;
  platform::log_raw("nvn: CPU overlay ready");
  return true;
}

void draw_cpu_overlay(NvnQueue* queue, int tex_index) noexcept {
  if (tex_index < 0 || tex_index >= g_swapchain_count)
    return;
  NvnTexture* tex = g_swapchain[static_cast<usize>(tex_index)];
  if (!tex)
    return;

  auto& ch = cpu_ui_channel();
  ch.acquire();
  const auto& frame = ch.read_buf();

  auto& ov_ch = overlay3d_channel();
  ov_ch.acquire();
  const auto& ov = ov_ch.read_buf();
  const bool has_3d = ov.has_camera && (!ov.lines.empty() || !ov.tris.empty() || !ov.bars.empty() ||
                                        !ov.labels.empty());
  const bool has_ui = frame.menu.visible || frame.notice.visible || frame.watches.visible ||
                      frame.input_display.visible || frame.guide.visible ||
                      frame.log_notices.count > 0 || frame.splash.visible ||
                      frame.pause_icon.visible;

  if (!has_ui && !has_3d)
    return;

  if (!init_render_slots())
    return;

  const int fmt = g_fn.tex_format(tex);
  const int tw = g_fn.tex_width(tex);
  const int th = g_fn.tex_height(tex);
  const usize bpp = nvn_format_bpp(fmt);
  if (bpp == 0 || tw <= 0 || th <= 0)
    return;

  RenderSlot& slot = g_slots[g_cur_slot];
  if (slot.fenced) {
    const int wait_rc = g_fn.sync_wait(&slot.sync, kSlotWaitNs);
    if (wait_rc != kNvnSyncAlreadySignalled && wait_rc != kNvnSyncConditionSatisfied)
      return;
    slot.fenced = false;
  }

  g_fn.cmd_add_command(&slot.cmd, &slot.pool, 0, kCmdMemSize);
  g_fn.cmd_add_control(&slot.cmd, slot.ctrl_mem.data(), kCtrlMemSize);
  g_fn.cmd_begin(&slot.cmd);

  usize buf_off = kCmdMemSize;
  bool drew_any = false;

  if (!gpu_ui_ready())
    (void)gpu_ui_init(g_device, g_real_getproc);

  if (gpu_ui_ready()) {
    if (gpu_ui_render(&slot.cmd, tex, tw, th, g_cur_slot, frame, ov))
      drew_any = true;
  } else {
    auto emit_panel = [&](const TextPanel& panel) {
      if (!panel.visible || buf_off >= kSlotPoolSize)
        return;
      buf_off = (buf_off + 255u) & ~usize{255u};
      if (buf_off >= kSlotPoolSize)
        return;
      const auto sz =
          rasterize_panel(panel, fmt, slot.pool_mem.data() + buf_off, kSlotPoolSize - buf_off);
      if (sz.w <= 0 || sz.h <= 0 || panel.x < 0 || panel.y < 0 || panel.x + sz.w > tw || panel.y + sz.h > th)
        return;
      const NvnRegion region{panel.x, panel.y, 0, sz.w, sz.h, 1};
      g_fn.cmd_copy_to_texture(&slot.cmd, slot.pool_gpu_addr + buf_off, tex, nullptr, &region, 0);
      buf_off += static_cast<usize>(sz.w) * static_cast<usize>(sz.h) * bpp;
      drew_any = true;
    };

    emit_panel(frame.menu);
    emit_panel(frame.notice);
  }

  const NvnHandle handle = g_fn.cmd_end(&slot.cmd);
  if (drew_any) {
    g_fn.queue_submit(queue, 1, &handle);
    g_fn.queue_fence(queue, &slot.sync, kNvnSyncAllGpuComplete, 0);
    slot.fenced = true;
    g_cur_slot = (g_cur_slot + 1u) % kSlots;
  }
}

void hook_present(NvnQueue* queue, NvnWindow* window, int index) {
  g_presents.fetch_add(1u, std::memory_order_relaxed);
  scene_depth_present(g_real_getproc, g_device, queue);
  if (g_texdump_req.exchange(false, std::memory_order_acq_rel))
    platform::log_printf("nvn: texdump requested on present #%u", g_presents.load(std::memory_order_relaxed));
  draw_cpu_overlay(queue, index);
  g_real_present(queue, window, index);
}

void hook_set_textures(void* builder, int count, NvnTexture* const* textures) {
  g_swapchain_count = 0;
  const int n = count < static_cast<int>(kMaxTextures) ? count : static_cast<int>(kMaxTextures);
  for (int i = 0; i < n; ++i)
    g_swapchain[static_cast<usize>(i)] = textures[i];
  g_swapchain_count = n;
  g_real_set_textures(builder, count, textures);
}

bool hook_device_init(NvnDevice* dev, const void* builder) {
  const bool ok = g_real_device_init(dev, builder);
  if (ok)
    g_device = dev;
  return ok;
}

// Stores the real proc in `Real` and returns `Hook` to hand the game in its place.
template <auto& Real, auto Hook>
void* install_proc(void* proc) noexcept {
  Real = reinterpret_cast<std::remove_reference_t<decltype(Real)>>(proc);
  return reinterpret_cast<void*>(Hook);
}

struct ProcHook {
  std::string_view name;
  void* (*install)(void*) noexcept;
};

constexpr std::array<ProcHook, 6> kProcHooks = {{
    {"nvnQueuePresentTexture", &install_proc<g_real_present, &hook_present>},
    {"nvnWindowBuilderSetTextures", &install_proc<g_real_set_textures, &hook_set_textures>},
    {"nvnDeviceInitialize", &install_proc<g_real_device_init, &hook_device_init>},
    {"nvnCommandBufferSetRenderTargets", &install_proc<g_real_set_rt, &hook_set_rt>},
    {"nvnCommandBufferEndRecording", &install_proc<g_real_end_rec, &hook_end_rec>},
    {"nvnQueueSubmitCommands", &install_proc<g_real_submit, &hook_submit>},
}};

void* hook_getproc(NvnDevice* dev, const char* name) {
  if (dev && !g_device)
    g_device = dev;
  void* proc = g_real_getproc(dev, name);
  if (!proc || !name)
    return proc;
  const std::string_view sv(name);
  for (const auto& [proc_name, install] : kProcHooks) {
    if (sv == proc_name)
      return install(proc);
  }
  if (void* depth_proc = scene_depth_wrap(sv, proc))
    return depth_proc;
  return proc;
}

void* hook_bootstrap(const char* name) {
  void* proc = reinterpret_cast<BootstrapFn>(g_next_bootstrap)(name);
  if (proc && name && std::string_view(name) == "nvnDeviceGetProcAddress") {
    g_real_getproc = reinterpret_cast<NvnGetProcFn>(proc);
    return reinterpret_cast<void*>(&hook_getproc);
  }
  return proc;
}

}  // namespace

const char* nvn_hook_game(uptr main_base) noexcept {
  return platform::got_hook(main_base, "nvnBootstrapLoader",
                            reinterpret_cast<void*>(&hook_bootstrap),
                            reinterpret_cast<void*>(&nvnBootstrapLoader), &g_next_bootstrap);
}

void nvn_set_trace_hooks(const NvnTraceHooks* hooks) noexcept {
  g_trace_hooks.store(hooks, std::memory_order_release);
}

void nvn_request_texdump() noexcept { g_texdump_req.store(true, std::memory_order_release); }

void nvn_set_hud_test(uptr target, uptr cmd, int bind) noexcept {
  g_hud_test_bind.store(target ? bind : 0, std::memory_order_relaxed);
  g_hud_test_cmd.store(cmd, std::memory_order_relaxed);
  g_hud_test_target.store(bind > 0 ? target : 0, std::memory_order_relaxed);
}

usize nvn_hud_binds(std::span<uptr> cmds, std::span<int> runs) noexcept {
  runs_lock();
  usize n = 0;
  for (; n < g_n_runs && n < cmds.size() && n < runs.size(); ++n) {
    cmds[n] = g_runs[n].cmd;
    runs[n] = g_runs[n].run;
  }
  runs_unlock();
  return n;
}

void nvn_hud_bind_log(StringSink& out) noexcept {
  out.cat("the HUD's picture 0x");
  out.cat(Hex{reinterpret_cast<uptr>(g_hud_picture.load(std::memory_order_relaxed)), 0, false});
  out.cat(", present ", g_presents.load(std::memory_order_relaxed), "\nruns");
  runs_lock();
  for (usize i = 1; i < kRunHist; ++i) {
    out.cat(' ', i, ':', g_run_hist[i]);
  }
  runs_unlock();
  out.push_back('\n');
}

}  // namespace gz::render
