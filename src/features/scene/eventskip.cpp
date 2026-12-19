#include "features/scene/eventskip.hpp"

#include <array>

#include "app/binds.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "core/string.hpp"
#include "game/events.hpp"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {

constexpr u32 kRepeatFrames = 180;
constexpr u32 kGiveUpFrames = kRepeatFrames * 10;

// Closes the menu once started, so the skip can be watched.
void act_skip() noexcept {
  if (g_eventskip.skip_now())
    app::menu_system().set_open(false);
}

}  // namespace

constinit EventSkipFeature g_eventskip{};

FixedString<64> EventSkipFeature::flow_name() const noexcept {
  return game::current_event_flow_name();
}

bool EventSkipFeature::skip_now() noexcept {
  using game::EventSkip;
  if (!game::event_running()) {
    render::post_notice("no cutscene is playing");
    return false;
  }
  const EventSkip result = game::skip_current_event();
  // (a refused or failed skip still restarts the wait of one before it, with no more repeats)
  waited_ = 0;
  repeat_ = result == EventSkip::Timeline;
  switch (result) {
    case EventSkip::Timeline:
      render::post_notice("cutscene skipped");
      break;
    case EventSkip::Ended:
      render::post_notice("cutscene ended");
      break;
    case EventSkip::Refused:
      render::post_notice("the game refused the skip");
      return false;
    default:
      render::post_notice("event not found");
      return false;
  }
  waiting_ = true;
  return true;
}

bool EventSkipFeature::end_now() noexcept {
  return game::event_running() &&
         (game::end_current_event() || game::skip_event_timelines() == game::EventSkip::Timeline);
}

void EventSkipFeature::on_frame(bool menu_open) noexcept {
  if (!menu_open && app::binds().triggered(app::Command::EndCutscene))
    (void)skip_now();
  if (!waiting_)
    return;
  if (!game::event_active_or_busy()) {
    waiting_ = false;
    platform::log_printf("eventskip: the event was gone after %u frames", waited_);
    return;
  }
  if (++waited_ >= kGiveUpFrames) {
    waiting_ = false;
    render::post_notice("cutscene still playing, stopped skipping");
    return;
  }
  if (repeat_ && (waited_ % kRepeatFrames) == 0)
    (void)game::skip_event_timelines();
}

void EventSkipFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("scene", [](app::MenuBuilder& scene) {
    scene.action("end cutscene", act_skip)
        .hint("L: end the cutscene or event that's playing");
  });
}

bool EventSkipFeature::remote_eventskip(std::string_view args, StringSink& out) noexcept {
  if (!args.empty())
    return app::reply_err(out, "eventskip takes no arguments");
  out.cat(skip_now() ? "eventskip ok\n" : "eventskip: no event\n");
  return true;
}

std::span<const app::FeatureVerb> EventSkipFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb(
          "eventskip", &EventSkipFeature::remote_eventskip, "eventskip",
          "Ends the cutscene, dialogue or chest sequence that is playing; says `no event` when "
          "there is none."),
      app::feature_verb(
          "skip", &EventSkipFeature::remote_eventskip, "skip",
          "The same as `eventskip`.")};
  return kVerbs;
}

}  // namespace gz::features
