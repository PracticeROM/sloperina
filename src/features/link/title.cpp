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
#include "render/cpu_ui.hpp"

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
constexpr u32 kGiveUpFrames = 60 * kGameFps;

void act_title() noexcept {
  if (g_title.start())
    app::menu_system().set_open(false);
}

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

std::string_view TitleFeature::start_problem() const noexcept {
  const auto env = game::active_env();
  if (!env.valid() || !env.build->gd_set_string16 || !env.build->event_req_submit)
    return "return to title screen: not known for this game version";
  if (run_)
    return "already on the way to the title screen";
  auto gd = game::active_gamedata();
  if (!gd.has_value() || !gd->manager())
    return "can't return to title screen: game data not found";
  if (!game::link_actor() && !gd_flag(game::field::kIsLoadingBanc.hash) && !warp_feature().pending() &&
      !memfile_feature().busy())
    return "already at the title screen";
  return {};
}

void TitleFeature::stop(bool ok, std::string_view reason) noexcept {
  outcome_ = ok ? Outcome::Done : Outcome::Failed;
  outcome_text_ = reason;
  const Run r = run_.value_or(Run{});
  run_.reset();
  set_event_result("");
  if (!ok && r.set_game_over) {
    if (auto gd = game::active_gamedata(); gd.has_value())
      (void)gd->set_bool(kFieldFromGameOver, false);
  }
  platform::log_printf("title: %.*s (%u frames, %u requests)", static_cast<int>(reason.size()),
                       reason.data(), static_cast<unsigned>(r.frames),
                       static_cast<unsigned>(r.requests));
  if (!ok)
    render::post_notice(reason);
}

bool TitleFeature::start() noexcept {
  const std::string_view problem = start_problem();
  if (!problem.empty()) {
    render::post_notice(problem);
    return false;
  }
  run_ = Run{.idle_frames = kRequestAgainFrames};  // request immediately
  outcome_ = Outcome::Pending;
  outcome_text_ = "on the way to the title screen";
  if (freecam_feature().enabled)
    freecam_feature().set_enabled(false);
  if (warp_feature().pending() && !warp_feature().requested())
    warp_feature().cancel();
  platform::log_raw("title: going");
  return true;
}

void TitleFeature::on_input(platform::InputArbitrator& arb) noexcept {
  if (!run_)
    return;
  auto gd = game::active_gamedata();
  const bool in_menu = gd.has_value() && (gd->game_menu_screen() || gd->game_paused());
  if (in_menu && (run_->menu_frames % (2u * kBDownFrames)) < kBDownFrames)
    arb.title_buttons |= app::btn::B;
}

void TitleFeature::on_frame(bool menu_open) noexcept {
  if (!menu_open && !run_ && app::binds().triggered(app::Command::Title))
    start();
  if (!run_)
    return;
  Run& r = *run_;

  if (++r.frames > kGiveUpFrames) {
    stop(false, "can't return to title screen: the game didn't leave play within a minute");
    return;
  }

  auto gd = game::active_gamedata();
  bool loading = gd_flag(game::field::kIsLoadingBanc.hash) || gd_flag(kFieldIsSaveLoading) ||
                 warp_feature().pending() || memfile_feature().busy();
  if (gd_flag(game::field::kIsLoadingBanc.hash))
    r.loaded = true;

  if (!loading && !r.loaded && gd.has_value() && r.reserved_frames < kReservedWaitFrames) {
    if (auto next = gd->get_str(game::field::kReservedNextMap); next.has_value() && !next->empty()) {
      ++r.reserved_frames;
      loading = true;
    }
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
  if (gd.has_value() && (gd->game_menu_screen() || gd->game_paused())) {
    busy = true;
    ++r.menu_frames;
  } else {
    r.menu_frames = 0;
  }

  if (game::event_running()) {
    busy = true;
    if (r.event_frames == 0) {
      const auto flow = eventskip_feature().flow_name();
      if (!flow.empty()) {
        platform::log_printf("title: event %s running", flow.c_str());
        if (flow.view().find("GameOver") != std::string_view::npos && gd.has_value())
          r.set_game_over = gd->set_bool(kFieldFromGameOver, true) || r.set_game_over;
      }
    }
    set_event_result("Title");
    if (r.event_frames >= kWriteFrames &&
        ((r.event_frames - kWriteFrames) % kEndAgainFrames) == 0) {
      if (eventskip_feature().end_now())
        r.ended_one = true;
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
  const auto outcome = g_title.outcome();
  if (outcome == TitleFeature::Outcome::Pending) {
    if (app::remote_controller().held())
      app::remote_controller().let_go();
    return false;
  }
  ok = outcome == TitleFeature::Outcome::Done;
  out.cat(ok ? "" : "err: ", "title: ", g_title.outcome_text(), '\n');
  return true;
}

}  // namespace

bool TitleFeature::remote_title(std::string_view args, StringSink& out) noexcept {
  if (!args.empty())
    return app::reply_err(out, "title: nothing goes after it");
  if (const std::string_view problem = start_problem(); !problem.empty())
    return app::reply_err(out, "title: ", problem);
  (void)start();
  app::remote_controller().wait_for({title_step, {}});
  return true;
}

std::span<const app::FeatureVerb> TitleFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("title", &TitleFeature::remote_title)};
  return kVerbs;
}

}  // namespace gz::features
