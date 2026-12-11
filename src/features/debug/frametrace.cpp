#include "core/binary.hpp"
#include "features/debug/frametrace.hpp"

#include <array>
#include <cstdio>

#include "app/remote.hpp"
#include "platform/fs.hpp"
#include "platform/log.hpp"
#include "render/nvn_hook.hpp"

namespace gz::features {

namespace {

constinit u32 g_rt_events = 0;
constinit u32 g_draw_events = 0;
constinit u32 g_submit_events = 0;

void on_set_rt(render::NvnCommandBuffer*, int, render::NvnTexture* const*,
               const render::NvnTexture*) noexcept {
  ++g_rt_events;
}

void on_draw(render::NvnCommandBuffer*, u32, u32) noexcept { ++g_draw_events; }

void on_submit(render::NvnQueue*, int) noexcept { ++g_submit_events; }

constexpr render::NvnTraceHooks kTraceHooks{
    .on_set_render_targets = on_set_rt,
    .on_draw = on_draw,
    .on_queue_submit = on_submit,
};

}  // namespace

constinit FrameTraceFeature g_frametrace{};

void FrameTraceFeature::set_enabled(bool on) noexcept {
  enabled = on;
  render::nvn_set_trace_hooks(enabled ? &kTraceHooks : nullptr);
}

void FrameTraceFeature::capture_one_frame() noexcept {
  g_rt_events = 0;
  g_draw_events = 0;
  g_submit_events = 0;
  armed_ = true;
  set_enabled(true);
}

void FrameTraceFeature::flush_to_sd() noexcept {
  auto& fs = platform::sd_fs();
  (void)platform::ensure_dir_path(fs, platform::sd_path<"dump">());
  std::array<char, 256> buf{};
  const int n = std::snprintf(buf.data(), buf.size(),
                              "frametrace: set_rt=%u draws=%u submits=%u\n", g_rt_events,
                              g_draw_events, g_submit_events);
  if (n > 0) {
    (void)fs.write_file(platform::sd_path<"dump/frametrace.txt">(),
                        bytes_of(buf.data(), static_cast<usize>(n)));
  }
}

void FrameTraceFeature::on_frame(bool /*menu_open*/) noexcept {
  if (armed_) {
    rt_count_ = g_rt_events;
    event_count_ = g_rt_events + g_draw_events + g_submit_events;
    flush_to_sd();
    armed_ = false;
  }
}

// "frametrace": the next frame's render calls are traced.
bool FrameTraceFeature::remote_frametrace(std::string_view /*args*/, StringSink& out) noexcept {
  capture_one_frame();
  out.cat("frametrace: the next frame goes to the log\n");
  return true;
}

// "rtlist": the colour targets a frametrace saw bound. The trace here counts binds and keeps no
// targets, so there are none to list.
bool FrameTraceFeature::remote_rtlist(std::string_view /*args*/, StringSink& out) noexcept {
  out.cat("rtlist: 0 targets\n");
  return true;
}

std::span<const app::FeatureVerb> FrameTraceFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb("frametrace", &FrameTraceFeature::remote_frametrace),
      app::feature_verb("rtlist", &FrameTraceFeature::remote_rtlist)};
  return kVerbs;
}

}  // namespace gz::features
