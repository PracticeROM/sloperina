#pragma once

#include <optional>

#include "app/feature.hpp"

namespace gz::features {

class TitleFeature final : public app::Feature {
 public:
  constexpr TitleFeature() noexcept = default;

  std::string_view name() const noexcept override { return "title"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_title(std::string_view args, StringSink& out) noexcept;

  enum class Status : u8 { None, Pending, Done, Failed };

  // Starts going to the title screen: "" if it started, else why not.
  std::string_view begin() noexcept;
  bool start() noexcept;  // begin(), with a notice if it can't start
  bool active() const noexcept { return run_.has_value(); }
  // How the last return to the title screen went, and its text ("at the title screen", why it failed...).
  Status status(std::string_view* text = nullptr) const noexcept {
    if (text)
      *text = status_text_;
    return status_;
  }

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

  void stop(bool ok, std::string_view reason) noexcept;

  std::optional<Run> run_{};
  Status status_ = Status::None;
  std::string_view status_text_{};
};

extern constinit TitleFeature g_title;
inline TitleFeature& title_feature() noexcept { return g_title; }

}  // namespace gz::features
