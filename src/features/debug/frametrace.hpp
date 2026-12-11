#pragma once

#include "app/feature.hpp"
#include "core/types.hpp"

namespace gz::features {

// Remote "frametrace": one frame of the game's render target changes (each with how many draws
// follow it on its command buffer), from one frame to the next, to sloperinaGZ/dump/frametrace.txt.
// Remote "rtlist": the colour targets bound in the last whole frame. Debugging only.
class FrameTraceFeature final : public app::Feature {
 public:
  constexpr FrameTraceFeature() noexcept = default;

  std::string_view name() const noexcept override { return "frametrace"; }
  void on_init() noexcept override;
  void on_frame(bool menu_open) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_frametrace(std::string_view args, StringSink& out) noexcept;
  bool remote_rtlist(std::string_view args, StringSink& out) noexcept;

  // Records from the next frame on, and writes the file once it's whole.
  void arm() noexcept;

 private:
  void write() noexcept;
};

extern constinit FrameTraceFeature g_frametrace;
inline FrameTraceFeature& frametrace_feature() noexcept { return g_frametrace; }

}  // namespace gz::features
