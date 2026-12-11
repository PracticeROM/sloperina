#pragma once

#include <optional>

#include "app/feature.hpp"

namespace gz::features {

class TitleFeature final : public app::Feature {
 public:
  constexpr TitleFeature() noexcept = default;

  std::string_view name() const noexcept override { return "title"; }
  void on_input(platform::InputArbitrator& arb) noexcept override;
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_title(std::string_view args, StringSink& out) noexcept;

  bool start() noexcept;  // false (with a notice) if it can't start
  bool active() const noexcept { return run_.has_value(); }

  // How the last return to the title screen went, and its text.
  enum class Outcome : u8 { Idle, Pending, Done, Failed };
  Outcome outcome() const noexcept { return outcome_; }
  std::string_view outcome_text() const noexcept { return outcome_text_; }

 private:
  // One return to the title screen, from start() until stop().
  struct Run {
    u32 frames = 0;           // since start()
    u32 event_frames = 0;     // the event running now has run
    u32 idle_frames = 0;      // since the last carrier event request, while nothing is busy
    u32 requests = 0;         // carrier event requests made
    u32 menu_frames = 0;      // a game menu or pause has been up
    u32 gone_frames = 0;      // Link has been gone outside a load
    u32 reserved_frames = 0;  // a reserved next map has kept it waiting
    bool ended_one = false;   // an event was ended
    bool loaded = false;      // a load started
    bool set_game_over = false;  // Sequence_ToTitleFromGameOver was set
  };

  // Why start() can't start now (empty: it can).
  std::string_view start_problem() const noexcept;
  void stop(bool ok, std::string_view reason) noexcept;

  std::optional<Run> run_{};
  Outcome outcome_ = Outcome::Idle;
  std::string_view outcome_text_{};
};

extern constinit TitleFeature g_title;
inline TitleFeature& title_feature() noexcept { return g_title; }

}  // namespace gz::features
