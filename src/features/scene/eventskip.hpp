#pragma once

#include <string_view>

#include "app/feature.hpp"
#include "core/string.hpp"

namespace gz::features {

class EventSkipFeature final : public app::Feature {
 public:
  constexpr EventSkipFeature() noexcept = default;

  std::string_view name() const noexcept override { return "eventskip"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_eventskip(std::string_view args, StringSink& out) noexcept;

  // Skips the running cutscene, or ends an event with none, saying how it went; then keeps asking
  // a timeline to skip until the event is gone.
  bool skip_now() noexcept;
  // Ends the running event at once, quietly.
  bool end_now() noexcept;
  FixedString<64> flow_name() const noexcept;

 private:
  bool waiting_ = false;
  bool repeat_ = false;
  u32 waited_ = 0;
};

extern constinit EventSkipFeature g_eventskip;
inline EventSkipFeature& eventskip_feature() noexcept { return g_eventskip; }

}  // namespace gz::features
