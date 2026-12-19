#include "features/link/title.hpp"

#include <array>

#include "app/binds.hpp"
#include "app/remote.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "core/hash.hpp"
#include "core/string.hpp"
#include "features/debug/freecam.hpp"
#include "features/saves/memfile.hpp"
#include "features/scene/eventskip.hpp"
#include "features/scene/warp.hpp"
#include "game/env.hpp"
#include "game/events.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {

constexpr u32 kFieldEventResult = "Sequence_EventResult"_mmh3;
constexpr u32 kFieldIsSaveLoading = "System_IsSaveLoading"_mmh3;
constexpr u32 kFieldFromGameOver = "Sequence_ToTitleFromGameOver"_mmh3;

constexpr std::string_view kCarrierEvent = "DefaultParentEvent";
constexpr std::string_view kCarrierAnyway = "DefaultBootEvent";
constexpr u32 kWriteFrames = 2;
constexpr u32 kEndAgainFrames = 20;
constexpr u32 kRequestAgainFrames = 30;
constexpr u32 kBDownFrames = 3;
constexpr u32 kLinkGoneFrames = 10;
constexpr u32 kReservedWaitFrames = 10 * kGameFps;
constexpr u32 kLogEveryFrames = kGameFps;
constexpr u32 kGiveUpFrames = 60 * kGameFps;

void act_title() noexcept {
  if (g_title.start())
    app::menu_system().set_open(false);  // so the way out can be watched
}

void set_title_buttons(u32 buttons) noexcept { platform::npad_input().arbitrator().title_buttons = buttons; }

bool gd_flag(u32 hash) noexcept {
  auto gd = game::active_gamedata();
  return gd.has_value() && gd->get_bool(hash).value_or(false);
}

void set_event_result(const char* val) noexcept {
  if (auto gd = game::active_gamedata(); gd.has_value())
    (void)gd->set_str16(kFieldEventResult, val);
}

}  // namespace

constinit TitleFeature g_title{};

void TitleFeature::stop(bool ok, std::string_view reason) noexcept {
  const Run r = run_.value_or(Run{});
  run_.reset();
  set_title_buttons(0);
  set_event_result("");
  if (!ok && r.set_game_over) {
    if (auto gd = game::active_gamedata(); gd.has_value())
      (void)gd->set_bool(kFieldFromGameOver, false);
  }
  platform::log_printf("title: %.*s (%u frames, %u requests)", static_cast<int>(reason.size()),
                       reason.data(), static_cast<unsigned>(r.frames),
                       static_cast<unsigned>(r.requests));
  status_ = ok ? Status::Done : Status::Failed;
  status_text_ = reason;
  if (!ok)
    render::post_notice(reason);
}

std::string_view TitleFeature::begin() noexcept {
  const auto env = game::active_env();
  if (!env.valid() || !env.build->gd_set_string16 || !env.build->event_mgr_ptr ||
      !env.build->event_req_submit)
    return "return to title screen: not known for this game version";
  if (run_)
    return "already on the way to the title screen";
  auto gd = game::active_gamedata();
  if (!gd.has_value() || !gd->ready() || !gd->manager())
    return "can't return to title screen: game data not found";
  if (!game::link_actor() && !gd_flag(game::field::kIsLoadingBanc.hash) && !warp_feature().pending() &&
      !memfile_feature().busy())
    return "already at the title screen";
  run_ = Run{.idle_frames = kRequestAgainFrames};  // request immediately
  if (freecam_feature().enabled)
    freecam_feature().set_enabled(false);  // the camera it hooks goes with the map
  if (warp_feature().pending() && !warp_feature().requested())
    warp_feature().cancel();  // armed for the next exit: nothing will load until Link takes one
  status_ = Status::Pending;
  status_text_ = "on the way to the title screen";
  platform::log_printf("title: going");
  return {};
}

bool TitleFeature::start() noexcept {
  const std::string_view problem = begin();
  if (!problem.empty())
    render::post_notice(problem);
  return problem.empty();
}

void TitleFeature::on_frame(bool menu_open) noexcept {
  if (!menu_open && app::binds().triggered(app::Command::Title))  // unbound unless given buttons
    start();
  if (!run_)
    return;
  Run& r = *run_;
  set_title_buttons(0);

  if (++r.frames > kGiveUpFrames) {
    stop(false, "can't return to title screen: the game didn't leave play within a minute");
    return;
  }

  auto gd = game::active_gamedata();
  bool loading = gd_flag(game::field::kIsLoadingBanc.hash) || gd_flag(kFieldIsSaveLoading) ||
                 warp_feature().pending() || memfile_feature().busy();
  if (gd_flag(game::field::kIsLoadingBanc.hash))
    r.loaded = true;

  // A map change reserved (an exit, a warp) and not loaded yet: its event mustn't be ended now, or the load starts
  // on the way out and never finishes. It's let finish first; a reservation left over (no load within 10 s) is
  // ignored.
  const auto next = gd.has_value() ? gd->get_str(game::field::kReservedNextMap).value_or(FixedString<64>{})
                                   : FixedString<64>{};
  if (!loading && !r.loaded && !next.empty() && r.reserved_frames < kReservedWaitFrames) {
    ++r.reserved_frames;
    loading = true;
  }

  if (r.frames % kLogEveryFrames == 0) {
    const std::string_view next_name = next.empty() ? std::string_view{"-"} : next.view();
    platform::log_printf("title: waiting: loading %d, next map %.*s, menu %d, paused %d, event %d, link %d",
                         loading, static_cast<int>(next_name.size()), next_name.data(),
                         gd.has_value() && gd->game_menu_screen(), gd.has_value() && gd->game_paused(),
                         game::event_running(), game::link_actor() != 0);
  }
  if (!game::link_actor() && !loading) {
    if (++r.gone_frames >= kLinkGoneFrames)
      stop(true, r.ended_one ? "at the title screen" : "Link is gone: at the title screen");
    return;
  }
  r.gone_frames = 0;

  if (loading) {
    r.event_frames = 0;
    r.idle_frames = 0;
    return;
  }

  bool busy = false;
  if (gd.has_value() && (gd->game_menu_screen() || gd->game_paused() || gd->game_pausing())) {
    busy = true;
    ++r.menu_frames;
    if (r.menu_frames % (2u * kBDownFrames) < kBDownFrames)
      set_title_buttons(app::btn::B);
  } else {
    r.menu_frames = 0;
  }

  if (game::event_running()) {
    busy = true;
    if (r.event_frames == 0) {
      const auto flow = eventskip_feature().flow_name();
      if (!flow.empty()) {
        platform::log_printf("title: event %s running", flow.c_str());
        if (flow.view().contains("GameOver") && gd.has_value())
          r.set_game_over = gd->set_bool(kFieldFromGameOver, true) || r.set_game_over;
      }
    }
    set_event_result("Title");
    if (r.event_frames >= kWriteFrames &&
        ((r.event_frames - kWriteFrames) % kEndAgainFrames) == 0) {
      if (eventskip_feature().end_now())
        r.ended_one = true;
      platform::log_printf("title: ending the event (frame %u)", static_cast<unsigned>(r.event_frames));
    }
    ++r.event_frames;
  } else {
    r.event_frames = 0;
  }

  if (busy) {
    r.idle_frames = 0;
    return;
  }

  if (++r.idle_frames >= kRequestAgainFrames) {
    r.idle_frames = 0;
    const std::string_view carrier = (r.requests % 2u == 0u) ? kCarrierEvent : kCarrierAnyway;
    const bool taken = game::request_event(carrier);
    ++r.requests;
    platform::log_printf("title: requested %.*s: %s", static_cast<int>(carrier.size()),
                         carrier.data(), taken ? "taken" : "refused");
  }
}

void TitleFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [](app::MenuBuilder& sub) {
    sub.action("return to title screen", act_title);
  });
}

namespace {

// title: the line waits until Link is gone (ok) or the return failed (err). While the script holds
// the game, it is let go to leave play.
bool title_step(bool game_frame, StringSink& out, bool& ok) noexcept {
  if (game_frame)
    return false;
  std::string_view text;
  const auto status = g_title.status(&text);
  if (status == TitleFeature::Status::Pending) {
    if (app::remote_controller().held())
      app::remote_controller().let_go();
    return false;
  }
  ok = status == TitleFeature::Status::Done;
  out.cat(ok ? "" : "err: ", "title: ", text, '\n');
  return true;
}

}  // namespace

bool TitleFeature::remote_title(std::string_view args, StringSink& out) noexcept {
  if (!trim_ascii(args).empty())
    return app::reply_err(out, "title: nothing goes after it");
  if (const std::string_view problem = begin(); !problem.empty())
    return app::reply_err(out, "title: ", problem);
  app::remote_controller().wait_for({title_step, {}});
  return true;
}

std::span<const app::FeatureVerb> TitleFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "title", &TitleFeature::remote_title, "title",
          "Goes back to the game's title screen from whatever the game is doing (as **debug > "
          "return to title screen**), also with the game held (it's let go). `ok` once Link is "
          "gone and the game is at (or fading to) its title screen; `err` with the reason if "
          "it couldn't start (already at the title screen) or the game didn't leave play "
          "within a minute. Whatever isn't saved is lost, as with the pause screen's Return to "
          "Title.")};
  return kVerbs;
}

}  // namespace gz::features
