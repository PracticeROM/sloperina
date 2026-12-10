#pragma once

#include <array>

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

class FrameTraceFeature final : public app::Feature {
 public:
  constexpr FrameTraceFeature() noexcept = default;

  std::string_view name() const noexcept override { return "frametrace"; }
  void on_frame(bool menu_open) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_frametrace(std::string_view args, StringSink& out) noexcept;
  bool remote_rtlist(std::string_view args, StringSink& out) noexcept;

  void set_enabled(bool on) noexcept;
  void capture_one_frame() noexcept;

  bool enabled = false;

 private:
  void flush_to_sd() noexcept;

  bool armed_ = false;
  u32 event_count_ = 0;
  u32 rt_count_ = 0;
};

extern constinit FrameTraceFeature g_frametrace;
inline FrameTraceFeature& frametrace_feature() noexcept { return g_frametrace; }

}  // namespace gz::features
