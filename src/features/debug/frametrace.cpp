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

struct Event {
  uptr cmd = 0;
  uptr color = 0;  // colour 0
  u32 n_colors = 0;
  u32 w = 0, h = 0, fmt = 0;  // colour 0's
  u32 dw = 0, dh = 0, dfmt = 0;
  std::atomic<u32> draws{0};
};

struct RtSeen {
  uptr tex = 0;
  u32 sets = 0;
};

enum State : u32 { kOff, kArmed, kRecording, kToWrite };

constinit std::array<Event, kMaxEvents> g_ev{};
constinit std::atomic<u32> g_n_ev{0};
constinit std::atomic<u32> g_state{kOff};
// The colour targets bound this frame and in the last whole one (rtlist): always kept, cheaply.
constinit std::array<RtSeen, kRtSeen> g_rt_now{};
constinit std::array<RtSeen, kRtSeen> g_rt_last{};
constinit std::atomic<u32> g_n_rt_now{0};
constinit u32 g_n_rt_last = 0;

i32 add() noexcept {
  const u32 i = g_n_ev.fetch_add(1, std::memory_order_relaxed);
  return i < kMaxEvents ? static_cast<i32>(i) : -1;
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
               const render::NvnTexture* /*depth*/) noexcept {
  if (n > 0 && colors)
    note_rt(colors[0]);
  if (g_state.load(std::memory_order_acquire) != kRecording)
    return;
  const i32 i = add();
  if (i < 0)
    return;
  Event& e = g_ev[static_cast<usize>(i)];
  e.cmd = reinterpret_cast<uptr>(cmd);
  e.n_colors = static_cast<u32>(n);
  e.color = n > 0 && colors ? reinterpret_cast<uptr>(colors[0]) : 0;
  e.w = e.h = e.fmt = e.dw = e.dh = e.dfmt = 0;
  e.draws.store(0, std::memory_order_relaxed);
}

// A draw: counted on the latest render target event of the same command buffer.
void on_draw(render::NvnCommandBuffer* cmd, u32 /*kind*/, u32 /*count*/) noexcept {
  if (g_state.load(std::memory_order_acquire) != kRecording)
    return;
  const u32 top = std::min<u32>(g_n_ev.load(std::memory_order_relaxed), kMaxEvents);
  for (u32 i = top; i-- > 0 && i + 64 >= top;)
    if (g_ev[i].cmd == reinterpret_cast<uptr>(cmd)) {
      g_ev[i].draws.fetch_add(1, std::memory_order_relaxed);
      return;
    }
}

constexpr render::NvnTraceHooks kTraceHooks{
    .on_set_render_targets = on_set_rt,
    .on_draw = on_draw,
};

}  // namespace

constinit FrameTraceFeature g_frametrace{};

void FrameTraceFeature::on_init() noexcept { render::nvn_set_trace_hooks(&kTraceHooks); }

void FrameTraceFeature::arm() noexcept {
  u32 off = kOff;
  (void)g_state.compare_exchange_strong(off, kArmed, std::memory_order_acq_rel);
}

void FrameTraceFeature::on_frame(bool /*menu_open*/) noexcept {
  {  // the frame's targets, kept for rtlist
    const u32 n = std::min<u32>(g_n_rt_now.load(std::memory_order_relaxed), kRtSeen);
    for (u32 i = 0; i < n; ++i)
      g_rt_last[i] = g_rt_now[i];
    g_n_rt_last = n;
    g_n_rt_now.store(0, std::memory_order_relaxed);
  }
  const u32 state = g_state.load(std::memory_order_acquire);
  if (state == kArmed) {
    g_n_ev.store(0, std::memory_order_relaxed);
    g_state.store(kRecording, std::memory_order_release);
  } else if (state == kRecording) {
    g_state.store(kToWrite, std::memory_order_release);
    write();
  }
}

void FrameTraceFeature::write() noexcept {
  g_state.store(kOff, std::memory_order_release);
  const u32 n = std::min<u32>(g_n_ev.load(std::memory_order_relaxed), kMaxEvents);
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
  put(std::snprintf(line.data(), line.size(), "%u events, presented %#lx\n", n, 0ul));
  for (u32 i = 0; i < n; ++i) {
    const Event& e = g_ev[i];
    put(std::snprintf(line.data(), line.size(),
                      "%4u cmd %#lx rt %#lx %ux%u fmt %#x depth %ux%u fmt %#x: %u draws\n", i,
                      static_cast<unsigned long>(e.cmd), static_cast<unsigned long>(e.color), e.w,
                      e.h, e.fmt, e.dw, e.dh, e.dfmt, e.draws.load(std::memory_order_relaxed)));
  }
  platform::log_printf("frametrace: %u events to %s", n, kPath.data());
}

bool FrameTraceFeature::remote_frametrace(std::string_view /*args*/, StringSink& out) noexcept {
  arm();
  out.cat("frametrace: the next frame goes to the log\n");
  return true;
}

bool FrameTraceFeature::remote_rtlist(std::string_view /*args*/, StringSink& out) noexcept {
  const u32 n = g_n_rt_last;
  for (u32 i = 0; i < n; ++i) {
    // Sizes and formats: not known here (the renderer doesn't say them).
    std::array<char, 96> line{};
    const int len = std::snprintf(line.data(), line.size(), "rtlist: %#lx %dx%d format %#x, bound %u times\n",
                                  static_cast<unsigned long>(g_rt_last[i].tex), 0, 0, 0u,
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
