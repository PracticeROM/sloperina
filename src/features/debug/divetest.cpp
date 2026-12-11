#include "features/debug/divetest.hpp"

#include <array>
#include <span>

#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "core/math.hpp"
#include "features/debug/freecam.hpp"
#include "features/debug/placer.hpp"
#include "features/link/levitate.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "platform/time.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr u32 kLinkVelocity = 0x388;  // Link's actor: velocity x, y, z (units/s), as the y speed watch

struct Drop {
  f32 height;  // units above the surface
  f32 speed;   // units/s the way he faces
};
// Doubling, then closer steps where his fall stops speeding up.
constexpr std::array<Drop, 14> kHeightDrops{{{1, 0}, {2, 0}, {4, 0}, {8, 0}, {16, 0}, {32, 0},
                                             {48, 0}, {64, 0}, {80, 0}, {96, 0}, {112, 0},
                                             {128, 0}, {160, 0}, {192, 0}}};
// Below his top falling speed and at it; a jump attack's is about 6.8.
constexpr std::array<Drop, 8> kMovingDrops{{{16, 0},
                                            {16, 3.4f},
                                            {16, 6.8f},
                                            {16, 13.6f},
                                            {96, 0},
                                            {96, 3.4f},
                                            {96, 6.8f},
                                            {96, 13.6f}}};
constexpr int kRuns = 2;

constexpr f32 kStillSeconds = 1.5f;  // Link this still at the surface, to measure it
constexpr f32 kStillSpread = 0.35f;  // ... his height within this (he bobs)
constexpr f32 kFallTimeout = 15.0f;  // seconds: he didn't reach the water (landed on something?)
constexpr f32 kBottomSeconds = 1.5f; // no deeper for this long: that was the deepest
constexpr f32 kRise = 0.5f;          // ... or he's come this far back up from it
constexpr f32 kUnderTimeout = 20.0f;

std::span<const Drop> drops(int test) noexcept {
  return test == DiveTestFeature::kMoving ? std::span<const Drop>(kMovingDrops)
                                          : std::span<const Drop>(kHeightDrops);
}

// His vertical speed and his speed across.
bool speeds(f32& vy, f32& vh) noexcept {
  const auto& env = game::active_env();
  const uptr link = game::link_actor();
  const auto v = link && env ? env.read_opt<Vec3>(link + kLinkVelocity) : std::nullopt;
  if (!v)
    return false;
  vy = v->y;
  vh = fast_sqrtf(v->x * v->x + v->z * v->z);
  return true;
}

}  // namespace

constinit DiveTestFeature g_divetest{};

f32 DiveTestFeature::seconds_since(u64 t) const noexcept {
  const u64 freq = platform::tick_frequency();
  return freq ? static_cast<f32>(platform::monotonic_ticks() - t) / static_cast<f32>(freq) : 0.0f;
}

void DiveTestFeature::stop(const char* why) noexcept {
  state_ = State::Off;
  render::post_noticef("dive test: %s", why);
}

void DiveTestFeature::toggle(int which) noexcept {
  if (state_ != State::Off) {
    stop("stopped");
    return;
  }
  test_ = which >= 0 && which < kTests ? which : kHeights;
  state_ = State::Find;
  step_ = 0;
  render::post_notice("dive test: close the menu with Link swimming at the surface");
}

void DiveTestFeature::start_surface() noexcept {
  state_ = State::Surface;
  since_ = platform::monotonic_ticks();
  still_min_ = 1e30f;
  still_max_ = -1e30f;
  still_sum_ = 0.0;
  still_n_ = 0;
}

void DiveTestFeature::drop() noexcept {
  const Drop& d = drops(test_)[static_cast<usize>(step_ / kRuns)];
  // The drop's speed the way he faces (a little, to keep him facing it, when it has none).
  const f32 speed = d.speed > 0.0f ? d.speed : 0.06f;
  if (!levitate_feature().record_move(ax_, surface_ + d.height, az_, static_cast<f32>(fx_ * speed),
                                      static_cast<f32>(fz_ * speed), 2)) {
    stop("couldn't move Link (his record was lost); start it again");
    return;
  }
  render::post_noticef("dive test: drop %d of %d (%.0f up, %.1f u/s)", step_ + 1,
                       static_cast<int>(drops(test_).size()) * kRuns, static_cast<double>(d.height),
                       static_cast<double>(d.speed));
  state_ = State::Fall;
  since_ = platform::monotonic_ticks();
  last_vy_ = 0.0f;
  last_vh_ = d.speed;
}

void DiveTestFeature::next_drop() noexcept {
  if (++step_ >= static_cast<int>(drops(test_).size()) * kRuns) {
    stop("done");
    return;
  }
  drop();
}

void DiveTestFeature::on_frame(bool menu_open) noexcept {
  // It waits while the menu, the placer or the free camera has the controls.
  const bool controls_taken =
      menu_open || placer_feature().mode != PlacerMode::Off || freecam_feature().enabled;
  if (state_ == State::Off || controls_taken)
    return;
  Vec3 pos{};
  f32 vy = 0.0f, vh = 0.0f;
  if (state_ != State::Find) {
    const auto p = game::link_drawn_pos();
    if (!p || !speeds(vy, vh))
      return;
    pos = *p;
  }
  const auto across = [&]() noexcept {
    const f64 dx = pos.x - ax_, dz = pos.z - az_;
    return fast_sqrtf(static_cast<f32>(dx * dx + dz * dz));
  };
  switch (state_) {
    case State::Find:
      if (levitate_feature().record_status() == LinkRecordStatus::Ready)
        start_surface();
      break;
    case State::Surface:  // Link still at the surface: its height there
      still_min_ = pos.y < still_min_ ? pos.y : still_min_;
      still_max_ = pos.y > still_max_ ? pos.y : still_max_;
      if (still_max_ - still_min_ > kStillSpread) {  // he's moving: again
        start_surface();
        break;
      }
      still_sum_ += pos.y;
      ++still_n_;
      if (seconds_since(since_) >= kStillSeconds && still_n_ > 0) {
        surface_ = still_sum_ / still_n_;
        ax_ = pos.x;
        az_ = pos.z;
        if (const auto f = game::link_facing()) {
          fx_ = f->fx;
          fz_ = f->fz;
        } else {
          fx_ = 0.0;
          fz_ = 1.0;
        }
        platform::log_printf(
            "dive test: %s test; surface at y %.2f (x %.2f, z %.2f; bobbing %.2f; facing %.2f, %.2f)",
            test_ == kMoving ? "moving" : "heights", surface_, ax_, az_,
            static_cast<double>(still_max_ - still_min_), fx_, fz_);
        drop();
      }
      break;
    case State::Fall:
      if (pos.y <= surface_ && seconds_since(since_) > 0.05f) {  // going in
        entry_vy_ = last_vy_;
        entry_vh_ = last_vh_;
        fall_s_ = seconds_since(since_);
        deepest_y_ = pos.y;
        deepest_s_ = 0.0f;
        peak_down_ = vy < 0.0f ? -vy : 0.0f;
        deepest_far_ = across();
        state_ = State::Under;
        since_ = platform::monotonic_ticks();
      } else if (seconds_since(since_) > kFallTimeout) {
        const Drop& d = drops(test_)[static_cast<usize>(step_ / kRuns)];
        platform::log_printf("dive test: %.0f up, %.1f u/s: didn't reach the water (landed at y %.2f?)",
                             static_cast<double>(d.height), static_cast<double>(d.speed),
                             static_cast<double>(pos.y));
        next_drop();
        return;
      }
      break;
    case State::Under: {
      const f32 t = seconds_since(since_);
      if (pos.y < deepest_y_) {
        deepest_y_ = pos.y;
        deepest_s_ = t;
        deepest_far_ = across();
      }
      if (-vy > peak_down_)
        peak_down_ = -vy;
      if (pos.y > deepest_y_ + kRise || t - deepest_s_ > kBottomSeconds || t > kUnderTimeout) {
        const Drop& d = drops(test_)[static_cast<usize>(step_ / kRuns)];
        platform::log_printf(
            "dive test: %.0f up, %.1f u/s (run %d): fell %.2f s, in at %.2f down %.2f across, deepest "
            "%.2f below after %.2f s (fastest down %.2f; %.1f across from the drop)",
            static_cast<double>(d.height), static_cast<double>(d.speed), step_ % kRuns + 1,
            static_cast<double>(fall_s_), static_cast<double>(entry_vy_),
            static_cast<double>(entry_vh_), surface_ - deepest_y_, static_cast<double>(deepest_s_),
            static_cast<double>(peak_down_), static_cast<double>(deepest_far_));
        render::post_noticef("dive test: %.0f up, %.1f u/s: %.2f deep", static_cast<double>(d.height),
                             static_cast<double>(d.speed), surface_ - deepest_y_);
        next_drop();
        return;
      }
      break;
    }
    default:
      break;
  }
  last_vy_ = vy;
  last_vh_ = vh;
}

void DiveTestFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("tests", [this](app::MenuBuilder& t) {
      // It waits while the menu is open: closed once it runs.
      const auto act = [this](int which) noexcept {
        toggle(which);
        if (running())
          app::menu_system().set_open(false);
      };
      t.heading("dive tests")
          .action("from heights", [act]() noexcept { act(kHeights); })
          .hint("Link swimming at the surface: drops him 1 to 192 up, twice each, and logs how deep he goes (L again: stop)")
          .log_label("dive test from heights")
          .action("while moving", [act]() noexcept { act(kMoving); })
          .hint("as from heights, from 16 and 96 up, moving 0 to 13.6 u/s the way he faces (face open water)")
          .log_label("dive test while moving")
          .end_group();
    });
  });
}

}  // namespace gz::features
