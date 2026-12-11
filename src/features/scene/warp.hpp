#pragma once

#include <string_view>

#include "app/feature.hpp"
#include "core/math.hpp"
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

  // Requests the exit's own event to `map` / `spawn` (instant); if the game refuses it, the next
  // exit Link takes leads there instead (unless `silent`). A spawn of the warp list takes its own
  // starter and arrival event from the list; `has_starter` / `custom_event` are for other spawns.
  // `silent` (memfile loads): no arrival event or starter, and no fallback: false at once if the
  // game refused the request.
  bool start_warp(std::string_view map, std::string_view spawn, bool has_starter = true,
                  std::string_view custom_event = {}, bool silent = false) noexcept;
  void cancel() noexcept;

  // Requested or armed, not yet happened.
  bool pending() const noexcept { return state_ == State::Armed || state_ == State::Requested; }
  // The last warp went through the game's event (instant), not the exit fallback.
  bool requested() const noexcept { return state_ == State::Requested || state_ == State::Done; }
  // Cancelled or timed out before Link left the map.
  bool abandoned() const noexcept {
    return state_ == State::Cancelled || state_ == State::TimedOut;
  }
  bool event_running() const noexcept;

  // Where the last accepted or armed warp led (empty: none yet).
  std::string_view last_target_map() const noexcept { return target_.map.view(); }
  std::string_view last_target_spawn() const noexcept { return target_.spawn.view(); }
  // "none", or "<starting|armed|done|skipped (dungeon door)|cancelled|timed out>: <map label>".
  void format_state(StringSink& out) const noexcept;

  bool request_event(std::string_view event_name) noexcept;
  bool request_event_from(std::string_view event_name, const Mat34& starter_mtx,
                          uptr actor = 0) noexcept;

  bool arrival_cutscenes = false;

 private:
  enum class State : u8 { None, Armed, Done, Skipped, Cancelled, TimedOut, Requested };
  struct Target {
    FixedString<64> map{};
    FixedString<64> spawn{};
    FixedString<64> event{};  // the spawn's own arrival
    bool starter = false;
  };

  void arm_exit_swap(const Target& t) noexcept;
  void wait_for_reservation() noexcept;
  void swap_exit_destination() noexcept;
  void fix_reservation() noexcept;
  std::string_view arrival_event(const Target& t) const noexcept;
  bool deadline_passed() const noexcept;

  State state_ = State::None;
  bool silent_arrival_ = false;
  u32 deadline_frame_ = 0;
  Target target_{};
};

extern constinit WarpFeature g_warp;
inline WarpFeature& warp_feature() noexcept { return g_warp; }

}  // namespace gz::features
