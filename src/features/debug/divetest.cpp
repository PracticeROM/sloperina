#include "features/debug/divetest.hpp"

#include <array>

#include "app/ui/builder.hpp"
#include "features/link/position.hpp"
#include "game/link.hpp"
#include "game/phive.hpp"
#include "platform/log.hpp"

namespace gz::features {

namespace {

constexpr std::array<f32, 4> kDropHeights = {2.0f, 4.0f, 8.0f, 12.0f};

}  // namespace

constinit DiveTestFeature g_divetest{};

void DiveTestFeature::start_heights() noexcept {
  if (auto p = game::link_drawn_pos(); p.has_value()) {
    base_pos_ = *p;
    state_ = WaitSurface{.moving = false, .idx = 0, .still_frames = 0};
  }
}

void DiveTestFeature::start_moving() noexcept {
  if (auto p = game::link_drawn_pos(); p.has_value()) {
    base_pos_ = *p;
    state_ = WaitSurface{.moving = true, .idx = 0, .still_frames = 0};
  }
}

void DiveTestFeature::on_frame(bool /*menu_open*/) noexcept {
  std::visit(
      Overloaded{
          [](Idle&) {},
          [&](WaitSurface& ws) {
            if (++ws.still_frames < 15u)
              return;
            if (ws.idx >= kDropHeights.size()) {
              platform::log_printf("divetest: finished");
              state_ = Idle{};
              return;
            }
            const f32 h = kDropHeights[ws.idx];
            position_feature().goto_pos_quiet(base_pos_.x, base_pos_.y + h, base_pos_.z);
            Dropping d{};
            d.moving = ws.moving;
            d.idx = ws.idx;
            d.start_y = base_pos_.y + h;
            d.min_y = d.start_y;
            d.timeout.start(180);
            state_ = d;
          },
          [&](Dropping& d) {
            auto p = game::link_drawn_pos();
            const uptr link = game::link_actor();
            if (p.has_value() && p->y < d.min_y)
              d.min_y = p->y;
            if (link) {
              if (auto v = game::cct_velocity(link); v.has_value() && v->y < d.peak_vy)
                d.peak_vy = v->y;
            }
            if (d.timeout.tick()) {
              platform::log_printf("divetest[%u]: h=%.1f peak_vy=%.2f max_depth=%.2f", d.idx,
                                   static_cast<double>(kDropHeights[d.idx]),
                                   static_cast<double>(d.peak_vy),
                                   static_cast<double>(base_pos_.y - d.min_y));
              state_ = WaitSurface{.moving = d.moving, .idx = d.idx + 1u, .still_frames = 0};
            }
          },
      },
      state_);
}

void DiveTestFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("tests", [this](app::MenuBuilder& t) {
      t.heading("dive tests")
          .action("from heights", [this]() noexcept { start_heights(); })
          .hint("Link swimming at the surface: drops him 1 to 192 up, twice each, and logs how deep he goes (L again: stop)")
          .action("while moving", [this]() noexcept { start_moving(); })
          .hint("as from heights, from 16 and 96 up, moving 0 to 13.6 u/s the way he faces (face open water)")
          .end_group();
    });
  });
}

}  // namespace gz::features
