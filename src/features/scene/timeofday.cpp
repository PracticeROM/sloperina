#include "features/scene/timeofday.hpp"

#include <array>
#include <cstdio>
#include <optional>

#include "app/binds.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "game/world.hpp"
#include "game/env.hpp"
#include "platform/input.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {

// Minutes since midnight of the current clock, or nullopt without one.
std::optional<i32> clock_minutes() noexcept {
  return g_tod.get_seconds().transform(
      [](f32 s) { return (static_cast<i32>(s / 60.0f) % 1440 + 1440) % 1440; });
}

constexpr u32 kFreezeEvery = 10;  // frames between settings of a frozen clock

template <u32 Hour>
void set_hour() noexcept {
  if (!g_tod.set_seconds(static_cast<f32>(Hour) * 3600.0f))
    render::post_notice("time of day: no clock now");
}

// The clock's hour (Minute false) or minute, or kNumUnknown without one.
template <bool Minute>
i32 get_part() noexcept {
  return clock_minutes()
      .transform([](i32 mins) { return Minute ? mins % 60 : mins / 60; })
      .value_or(app::kNumUnknown);
}

template <bool Minute>
void set_part(i32 v) noexcept {
  const auto mins = clock_minutes();
  if (!mins) {
    render::post_notice("time of day: no clock now");
    return;
  }
  i32 hour = *mins / 60, minute = *mins % 60;
  if (Minute)
    minute = static_cast<i32>(static_cast<u32>(v) % 60u);
  else
    hour = static_cast<i32>(static_cast<u32>(v) % 24u);
  (void)g_tod.set_seconds(static_cast<f32>(hour * 3600 + minute * 60));
}

}  // namespace

constinit TimeOfDayFeature g_tod{};

uptr TimeOfDayFeature::time_address() const noexcept { return game::world_clock(); }

std::optional<f32> TimeOfDayFeature::get_seconds() const noexcept {
  return game::world_time_seconds().transform([](u32 s) { return static_cast<f32>(s); });
}

bool TimeOfDayFeature::set_seconds(f32 seconds) noexcept {
  constexpr f32 kDay = static_cast<f32>(game::kDaySeconds);
  while (seconds < 0.0f)
    seconds += kDay;
  while (seconds >= kDay)
    seconds -= kDay;
  if (!game::set_world_time_seconds(static_cast<u32>(seconds)))
    return false;
  if (frozen) {  // held at the new time from now on
    frozen_seconds_ = seconds;
    has_frozen_ = true;
  }
  return true;
}

void TimeOfDayFeature::on_frame(bool /*menu_open*/) noexcept {
  if (!frozen) {
    has_frozen_ = false;
    return;
  }
  if (!has_frozen_) {
    if (auto cur = get_seconds(); cur.has_value()) {
      frozen_seconds_ = *cur;
      has_frozen_ = true;
    }
    return;
  }
  if (++frames_ % kFreezeEvery)
    return;
  if (const auto now = get_seconds(); now && *now != frozen_seconds_)
    (void)game::set_world_time_seconds(static_cast<u32>(frozen_seconds_));
}

void TimeOfDayFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("scene", [&](app::MenuBuilder& scene) {
    scene.submenu("time of day", [&](app::MenuBuilder& sub) {
      sub.dynamic_value(
             "",
             [](StringSink& out) noexcept {
               const auto mins = clock_minutes();
               if (!mins) {
                 out.cat("no clock now");
                 return;
               }
               const i32 hh = *mins / 60;
               std::array<char, 48> buf{};
               const int n = std::snprintf(buf.data(), buf.size(), "now %02u:%02u  (%s)%s",
                                           static_cast<unsigned>(hh), static_cast<unsigned>(*mins % 60),
                                           hh >= 6 && hh < 18 ? "day" : "night",
                                           g_tod.frozen ? "  frozen" : "");
               if (n > 0)
                 out.append({buf.data(), static_cast<usize>(n) < buf.size() ? static_cast<usize>(n)
                                                                           : buf.size() - 1});
             },
             false)
          .number("hour", get_part<false>, set_part<false>, 0, []() noexcept { return 23; })
          .hint("d-left/right: the clock's hour (0 to 23); with L held, by 10")
          .number("minute", get_part<true>, set_part<true>, 0, []() noexcept { return 59; })
          .hint("d-left/right: the clock's minute; with L held, by 10");
      sub.check("freeze time", [this]() noexcept { return frozen; },
                [this](bool on) noexcept {
                  const auto now = get_seconds();
                  if (on && !now) {
                    render::post_notice("time of day: no clock now");
                    return;
                  }
                  if (on) {
                    frozen_seconds_ = *now;
                    has_frozen_ = true;
                  }
                  frozen = on;
                })
          .hint("hold the clock at the time it shows (setting it moves the held time)")
          .log_label("time frozen:")
          .heading("set to")
          .action("dawn  06:00", set_hour<6>)
          .hint("L: set the clock to this time")
          .action("noon  12:00", set_hour<12>)
          .hint("L: set the clock to this time")
          .action("dusk  18:00", set_hour<18>)
          .hint("L: set the clock to this time")
          .action("midnight  00:00", set_hour<0>)
          .hint("L: set the clock to this time")
          .end_group();
    }).hint("the game's clock: see it, set it, freeze it");
  });
}

bool TimeOfDayFeature::remote_time(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "freeze")) {
    frozen = !frozen;
    out.cat(frozen ? "time frozen\n" : "time unfrozen\n");
    return true;
  }
  if (auto secs = parse_u64(args, 10); secs.has_value() && *secs < 86400u) {
    if (!set_seconds(static_cast<f32>(*secs)))
      return app::reply_err(out, "time failed");
    out.cat("time ok\n");
    return true;
  }
  out.cat("err: time <seconds 0..86399|freeze>\n");
  return true;
}

std::span<const app::FeatureVerb> TimeOfDayFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "time", &TimeOfDayFeature::remote_time, "time <seconds>|freeze",
          "Sets the time of day, in seconds since midnight (0 to 86399); `freeze` stops the "
          "clock or lets it run again.")};
  return kVerbs;
}

}  // namespace gz::features
