#pragma once

#include <string_view>
#include <variant>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/state_machine.hpp"
#include "core/string.hpp"

namespace gz::features {

class WarpFeature final : public app::Feature {
 public:
  constexpr WarpFeature() noexcept = default;

  std::string_view name() const noexcept override { return "warps"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_warp(std::string_view args, StringSink& out) noexcept;

  void start_warp(std::string_view map, std::string_view spawn, bool has_starter = true,
                  std::string_view custom_event = {}, bool silent = false) noexcept;
  void cancel() noexcept;

  bool pending() const noexcept { return !std::holds_alternative<Idle>(state_); }
  bool requested() const noexcept { return last_requested_; }
  bool abandoned() const noexcept { return last_abandoned_; }
  bool event_running() const noexcept;

  std::string_view last_target_map() const noexcept { return last_map_.view(); }
  std::string_view last_target_spawn() const noexcept { return last_spawn_.view(); }
  // "none", or "<starting|armed|done|cancelled|timed out>: <map label>".
  void format_state(StringSink& out) const noexcept;

  bool request_event(std::string_view event_name) noexcept;
  bool request_event_from(std::string_view event_name, const Mat34& starter_mtx,
                          uptr actor = 0) noexcept;

  bool arrival_cutscenes = false;

 private:
  struct Idle {};
  struct Route {
    FixedString<64> map;
    FixedString<64> spawn;
    bool has_starter = true;
    bool silent = false;
    FrameTimer timeout;
  };
  struct Requested : Route {};
  struct ArmedFallback : Route {};

  std::variant<Idle, Requested, ArmedFallback> state_{Idle{}};
  FixedString<64> last_map_{};
  FixedString<64> last_spawn_{};
  bool last_requested_ = false;
  bool last_abandoned_ = false;
  bool last_timed_out_ = false;
};

extern constinit WarpFeature g_warp;
inline WarpFeature& warp_feature() noexcept { return g_warp; }

}  // namespace gz::features
