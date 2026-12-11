#include "features/debug/frametrace.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>

#include "core/binary.hpp"
#include "platform/fs.hpp"
#include "platform/log.hpp"
#include "render/nvn_hook.hpp"

namespace gz::features {

namespace {

constexpr usize kMaxEvents = 4096;
constexpr usize kRtSeen = 48;
constexpr usize kHandles = 6;

enum Kind : u8 { kRt, kDraw, kEnd, kSubmit };

struct Event {
  u8 kind = kRt;
  u8 n_colors = 0;
  uptr cmd = 0;
  u64 a = 0;                  // kRt colour 0, kEnd its handle, kSubmit the first handle
  u32 w = 0, h = 0, fmt = 0;  // colour 0's
  u32 dw = 0, dh = 0, dfmt = 0;
  std::atomic<u32> draws{0};  // kRt: draws after it on this command buffer
  u32 n = 0;                  // kSubmit: handles
  std::array<u64, kHandles> handles{};  // kSubmit: the first few
};

struct RtSeen {
  uptr tex = 0;
  u32 sets = 0;
};

// Off; armed (starts at the next present); recording; to be written (on the game's thread).
enum State : u32 { kOff, kArmed, kRecording, kToWrite };

constinit std::array<Event, kMaxEvents> g_ev{};
constinit std::atomic<u32> g_n_ev{0};
constinit std::atomic<u32> g_state{kOff};
constinit std::atomic<uptr> g_presented{0};
// The colour targets bound this frame and in the last whole one (rtlist): always kept, cheaply.
constinit std::array<RtSeen, kRtSeen> g_rt_now{};
constinit std::array<RtSeen, kRtSeen> g_rt_last{};
constinit std::atomic<u32> g_n_rt_now{0};
constinit std::atomic<u32> g_n_rt_last{0};

i32 add() noexcept {
  const u32 i = g_n_ev.fetch_add(1, std::memory_order_relaxed);
  return i < kMaxEvents ? static_cast<i32>(i) : -1;
}

bool recording() noexcept { return g_state.load(std::memory_order_acquire) == kRecording; }

void tex_info(const render::NvnTexture* t, u32& w, u32& h, u32& fmt) noexcept {
  int tw = 0, th = 0, tf = 0;
  if (t && render::nvn_texture_info(reinterpret_cast<uptr>(t), tw, th, tf)) {
    w = static_cast<u32>(tw), h = static_cast<u32>(th), fmt = static_cast<u32>(tf);
    return;
  }
  w = h = fmt = 0;
}

void note_rt(const render::NvnTexture* t) noexcept {
  if (!t)
    return;
  const u32 n = g_n_rt_now.load(std::memory_order_relaxed);
  for (u32 i = 0; i < n && i < kRtSeen; ++i)
    if (g_rt_now[i].tex == reinterpret_cast<uptr>(t)) {
      ++g_rt_now[i].sets;
      return;
    }
  const u32 i = g_n_rt_now.fetch_add(1, std::memory_order_relaxed);
  if (i < kRtSeen)
    g_rt_now[i] = RtSeen{reinterpret_cast<uptr>(t), 1};
}

void on_set_rt(render::NvnCommandBuffer* cmd, int n, render::NvnTexture* const* colors,
               const render::NvnTexture* depth) noexcept {
  if (n > 0 && colors)
    note_rt(colors[0]);
  if (!recording())
    return;
  const i32 i = add();
  if (i < 0)
    return;
  Event& e = g_ev[static_cast<usize>(i)];
  const render::NvnTexture* c = n > 0 && colors ? colors[0] : nullptr;
  e.kind = kRt;
  e.cmd = reinterpret_cast<uptr>(cmd);
  e.n_colors = static_cast<u8>(n);
  e.draws.store(0, std::memory_order_relaxed);
  e.a = reinterpret_cast<uptr>(c);
  tex_info(c, e.w, e.h, e.fmt);
  tex_info(depth, e.dw, e.dh, e.dfmt);
}

// A draw: counted on the latest render target event of the same command buffer.
void on_draw(render::NvnCommandBuffer* cmd, u32 /*kind*/, u32 /*count*/) noexcept {
  if (!recording())
    return;
  const u32 top = std::min<u32>(g_n_ev.load(std::memory_order_relaxed), kMaxEvents);
  for (u32 i = top; i-- > 0 && i + 64 >= top;)
    if (g_ev[i].cmd == reinterpret_cast<uptr>(cmd) && g_ev[i].kind == kRt) {
      g_ev[i].draws.fetch_add(1, std::memory_order_relaxed);
      return;
    }
  const i32 i = add();  // none seen yet on it this frame
  if (i >= 0) {
    g_ev[static_cast<usize>(i)].kind = kDraw;
    g_ev[static_cast<usize>(i)].cmd = reinterpret_cast<uptr>(cmd);
  }
}

void on_end_recording(render::NvnCommandBuffer* cmd, render::NvnHandle handle) noexcept {
  if (!recording())
    return;
  const i32 i = add();
  if (i < 0)
    return;
  Event& e = g_ev[static_cast<usize>(i)];
  e.kind = kEnd;
  e.cmd = reinterpret_cast<uptr>(cmd);
  e.a = handle;
}

void on_queue_submit(render::NvnQueue* queue, int n, const render::NvnHandle* handles) noexcept {
  if (!recording())
    return;
  const i32 i = add();
  if (i < 0)
    return;
  Event& e = g_ev[static_cast<usize>(i)];
  e.kind = kSubmit;
  e.cmd = reinterpret_cast<uptr>(queue);
  e.n = static_cast<u32>(n);
  e.a = n > 0 && handles ? handles[0] : 0;
  for (usize k = 0; k < kHandles; ++k)
    e.handles[k] = static_cast<int>(k) < n && handles ? handles[k] : 0;
}

// Render thread, at each of the game's presents.
void on_present(const render::NvnTexture* presented) noexcept {
  {  // the frame's targets, kept for rtlist
    const u32 n = std::min<u32>(g_n_rt_now.load(std::memory_order_relaxed), kRtSeen);
    for (u32 i = 0; i < n; ++i)
      g_rt_last[i] = g_rt_now[i];
    g_n_rt_last.store(n, std::memory_order_release);
    g_n_rt_now.store(0, std::memory_order_relaxed);
  }
  const u32 state = g_state.load(std::memory_order_acquire);
  if (state == kArmed) {
    g_n_ev.store(0, std::memory_order_relaxed);
    g_state.store(kRecording, std::memory_order_release);
    return;
  }
  if (state != kRecording)
    return;
  g_presented.store(reinterpret_cast<uptr>(presented), std::memory_order_relaxed);
  g_state.store(kToWrite, std::memory_order_release);  // written on the game's thread
}

// Debugging only: the game's render target binds, recordings and submits go into the trace and
// rtlist. Off, as in 0.0.18's release (its FRAMETRACE_HOOKS), the trace has only the present.
#ifndef FRAMETRACE_HOOKS
#define FRAMETRACE_HOOKS 0
#endif
constexpr bool kTraceCalls = FRAMETRACE_HOOKS != 0;

constexpr render::NvnTraceHooks kTraceHooks{
    .on_set_render_targets = kTraceCalls ? on_set_rt : nullptr,
    .on_draw = kTraceCalls ? on_draw : nullptr,
    .on_end_recording = kTraceCalls ? on_end_recording : nullptr,
    .on_queue_submit = kTraceCalls ? on_queue_submit : nullptr,
    .on_present = on_present,
};

}  // namespace

constinit FrameTraceFeature g_frametrace{};

void FrameTraceFeature::on_init() noexcept { render::nvn_set_trace_hooks(&kTraceHooks); }

void FrameTraceFeature::arm() noexcept {
  u32 off = kOff;
  (void)g_state.compare_exchange_strong(off, kArmed, std::memory_order_acq_rel);
}

void FrameTraceFeature::on_frame(bool /*menu_open*/) noexcept {
  if (g_state.load(std::memory_order_acquire) == kToWrite)
    write();
}

void FrameTraceFeature::write() noexcept {
  const uptr presented = g_presented.load(std::memory_order_relaxed);
  g_state.store(kOff, std::memory_order_release);
  const u32 n = std::min<u32>(g_n_ev.load(std::memory_order_relaxed), kMaxEvents);
  // to sloperinaGZ/dump/frametrace.txt: the log takes only so much at once
  auto& fs = platform::sd_fs();
  constexpr auto kPath = platform::sd_path<"dump/frametrace.txt">();
  (void)platform::ensure_dir_path(fs, platform::sd_path<"dump">());
  (void)fs.delete_file(kPath);
  auto file = fs.create_file(kPath, 0).has_value()
                  ? fs.open_scoped_file(kPath, platform::OpenMode::Write | platform::OpenMode::AllowAppend)
                  : Err(platform::FsError::IoError);
  if (!file.has_value()) {
    platform::log_printf("frametrace: couldn't write %s", kPath.data());
    return;
  }
  std::array<char, 512> line{};
  i64 at = 0;
  const auto put = [&](int len) noexcept {
    if (len <= 0)
      return;
    const usize size = std::min<usize>(static_cast<usize>(len), line.size() - 1);
    // Each write flushed: the file system refuses to close a file with writes not flushed.
    (void)file->write_at(at, bytes_of(line.data(), size), true);
    at += static_cast<i64>(size);
  };
  const auto ul = [](u64 v) noexcept { return static_cast<unsigned long>(v); };
  const auto ull = [](u64 v) noexcept { return static_cast<unsigned long long>(v); };
  put(std::snprintf(line.data(), line.size(), "%d events, presented %#lx\n", static_cast<int>(n), ul(presented)));
  int draws_run = 0;
  uptr run_cmd = 0;
  for (u32 i = 0; i < n; ++i) {
    const Event& e = g_ev[i];
    const int idx = static_cast<int>(i);
    if (e.kind == kDraw) {  // runs of draws on one command buffer: one line
      if (e.cmd == run_cmd) {
        ++draws_run;
        continue;
      }
      if (draws_run)
        put(std::snprintf(line.data(), line.size(), "  ... %d draws on %#lx\n", draws_run, ul(run_cmd)));
      run_cmd = e.cmd, draws_run = 1;
      continue;
    }
    if (draws_run) {
      put(std::snprintf(line.data(), line.size(), "  ... %d draws on %#lx\n", draws_run, ul(run_cmd)));
      draws_run = 0, run_cmd = 0;
    }
    if (e.kind == kRt)
      put(std::snprintf(line.data(), line.size(), "%4d cmd %#lx rt %#lx%s %ux%u fmt %#x depth %ux%u fmt %#x: %u draws\n",
                        idx, ul(e.cmd), ul(e.a), e.a == presented ? " PRESENTED" : "", e.w, e.h, e.fmt, e.dw, e.dh,
                        e.dfmt, e.draws.load(std::memory_order_relaxed)));
    else if (e.kind == kEnd)
      put(std::snprintf(line.data(), line.size(), "%4d cmd %#lx end -> %#llx\n", idx, ul(e.cmd), ull(e.a)));
    else if (e.kind == kSubmit)
      put(std::snprintf(line.data(), line.size(), "%4d SUBMIT queue %#lx n %u: %#llx %#llx %#llx %#llx %#llx %#llx\n",
                        idx, ul(e.cmd), e.n, ull(e.handles[0]), ull(e.handles[1]), ull(e.handles[2]),
                        ull(e.handles[3]), ull(e.handles[4]), ull(e.handles[5])));
  }
  platform::log_printf("frametrace: %d events to %s", static_cast<int>(n), kPath.data());
}

bool FrameTraceFeature::remote_frametrace(std::string_view /*args*/, StringSink& out) noexcept {
  arm();
  out.cat("frametrace: the next frame goes to the log\n");
  return true;
}

bool FrameTraceFeature::remote_rtlist(std::string_view /*args*/, StringSink& out) noexcept {
  const u32 n = std::min<u32>(g_n_rt_last.load(std::memory_order_acquire), kRtSeen);
  for (u32 i = 0; i < n; ++i) {
    int w = 0, h = 0, f = 0;
    (void)render::nvn_texture_info(g_rt_last[i].tex, w, h, f);
    std::array<char, 96> line{};
    const int len = std::snprintf(line.data(), line.size(), "rtlist: %#lx %dx%d format %#x, bound %u times\n",
                                  static_cast<unsigned long>(g_rt_last[i].tex), w, h, static_cast<unsigned>(f),
                                  g_rt_last[i].sets);
    if (len > 0)
      out.append(std::string_view(line.data(), std::min<usize>(static_cast<usize>(len), line.size() - 1)));
  }
  out.cat("rtlist: ", n, " targets\n");
  return true;
}

std::span<const app::FeatureVerb> FrameTraceFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb("frametrace", &FrameTraceFeature::remote_frametrace),
      app::feature_verb("rtlist", &FrameTraceFeature::remote_rtlist)};
  return kVerbs;
}

}  // namespace gz::features
