#include "features/link/position.hpp"

#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>

#include "app/binds.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "features/debug/freecam.hpp"
#include "features/debug/placer.hpp"
#include "features/link/levitate.hpp"
#include "features/link/lock.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr i32 kSettleFrames = 20;
constexpr i32 kMaxWrites = 4;
constexpr i32 kRetryEvery = 3;
constexpr f64 kNear = 1.0;

void nudge_link_axis(int axis, f64 delta) noexcept {
  auto p = game::link_drawn_pos();
  if (!p.has_value())
    return;
  f64 c[3] = {p->x, p->y, p->z};
  c[axis] += delta;
  if (!g_position.goto_pos_quiet(c[0], c[1], c[2]))  // one still settling: this press is dropped
    return;
  platform::log_printf("link: %c %+.2f to %.2f", "xyz"[axis], delta, c[axis]);
}

}  // namespace

constinit PositionFeature g_position{};

// True when the current map can't be read, nothing says where the position was saved, or it's the same map.
bool PositionFeature::in_saved_map() const noexcept {
  const auto gd = game::active_gamedata();
  const auto m = gd.has_value() ? gd->get_str(game::field::kCurrentMap) : std::nullopt;
  return !m.has_value() || active_.map.empty() || m->view() == active_.map.view();
}

void PositionFeature::save_now() noexcept {
  auto p = game::link_drawn_pos();
  if (!p.has_value()) {
    platform::log_raw("save position: Link not found");
    render::post_notice("save position: Link not found");
    return;
  }
  slot_.x = p->x;
  slot_.y = p->y;
  slot_.z = p->z;
  slot_.fx = 0.0;
  slot_.fz = 0.0;
  if (auto f = game::link_facing(); f.has_value()) {
    slot_.fx = f->fx;
    slot_.fz = f->fz;
  }
  slot_.map.assign(game::current_map().view());
  saved_ = true;
  active_ = slot_;
  platform::log_raw("position saved");
  render::post_notice("position saved");
}

void PositionFeature::set_saved(f64 x, f64 y, f64 z, f64 facing_degrees) noexcept {
  const f64 rad = facing_degrees * (std::numbers::pi / 180.0);
  slot_.x = x;
  slot_.y = y;
  slot_.z = z;
  slot_.fx = sinf(static_cast<f32>(rad));
  slot_.fz = cosf(static_cast<f32>(rad));
  slot_.map.assign(game::current_map().view());
  saved_ = true;
  active_ = slot_;
  platform::log_printf("position set: %.3f %.3f %.3f facing %.1f in %s", x, y, z, facing_degrees,
                       slot_.map.c_str());
}

bool PositionFeature::goto_pos(f64 x, f64 y, f64 z) noexcept {
  if (pending_ || settle_ > 0) {
    render::post_notice("a position load is still under way");
    return false;
  }
  quiet_ = false;
  if (levitate_feature().record_status() != LinkRecordStatus::Ready) {
    render::post_notice("go to: Link not found");
    return false;
  }
  active_.x = x;
  active_.y = y;
  active_.z = z;
  active_.fx = 0.0;
  active_.fz = 0.0;
  active_.map.assign(game::current_map().view());
  pending_ = true;
  platform::log_printf("go to: %.3f %.3f %.3f in %s", x, y, z, active_.map.c_str());
  return true;
}

bool PositionFeature::goto_pos_quiet(f64 x, f64 y, f64 z) noexcept {
  if (pending_ || settle_ > 0)
    return false;
  const bool ok = goto_pos(x, y, z);
  quiet_ = ok;
  return ok;
}

bool PositionFeature::load_now() noexcept {
  if (!saved_) {
    render::post_notice("No position saved yet");
    return false;
  }
  active_ = slot_;
  if (!in_saved_map()) {
    platform::log_raw("position load: saved position is in another map");
    render::post_notice("the saved position is in another map");
    return false;
  }
  if (levitate_feature().record_status() != LinkRecordStatus::Ready) {
    platform::log_raw("position load: Link not found");
    render::post_notice("load position: Link not found");
    return false;
  }
  quiet_ = false;
  pending_ = true;
  render::post_notice("loading position");  // now, while the wheel's up; "position loaded" once he's there
  return true;
}

bool PositionFeature::write_saved() noexcept {
  ++writes_;
  return levitate_feature().record_move(active_.x, active_.y, active_.z, 0.0f, 0.0f,
                                        kSettleFrames + 2);
}

bool PositionFeature::link_there() const noexcept {
  auto d = game::link_drawn_pos();
  return d.has_value() && std::abs(d->x - active_.x) < kNear && std::abs(d->y - active_.y) < kNear &&
         std::abs(d->z - active_.z) < kNear;
}

void PositionFeature::face_saved() noexcept {
  if (active_.fx == 0.0 && active_.fz == 0.0)
    return;
  auto cur = game::link_facing();
  if (!cur.has_value())
    return;
  f64 turn = atan2f(static_cast<f32>(active_.fx), static_cast<f32>(active_.fz)) -
             atan2f(static_cast<f32>(cur->fx), static_cast<f32>(cur->fz));
  if (turn > std::numbers::pi)
    turn -= 2.0 * std::numbers::pi;
  else if (turn < -std::numbers::pi)
    turn += 2.0 * std::numbers::pi;
  (void)levitate_feature().record_turn(turn);
}

void PositionFeature::settle_done() noexcept {
  settle_ = 0;
  lock_feature().hold_set(false);
}

void PositionFeature::settle_step() noexcept {
  if (!in_saved_map() || levitate_feature().record_status() != LinkRecordStatus::Ready) {
    settle_done();
    return;
  }
  if (link_there()) {
    face_saved();
    if (!quiet_) {
      platform::log_raw("position loaded");
      render::post_notice("position loaded");
    }
    settle_done();
    return;
  }
  if (--settle_ == 0) {
    lock_feature().hold_set(false);
    levitate_feature().record_resync();
    if (!quiet_) {
      platform::log_raw("position load failed after retries");
      render::post_notice("load position didn't work, try again");
    }
    return;
  }
  if (writes_ < kMaxWrites && ((kSettleFrames - settle_) % kRetryEvery) == 0)
    (void)write_saved();
}

void PositionFeature::on_frame(bool menu_open) noexcept {
  // The actor placer and the free camera have the controller as the menu does.
  if (!menu_open && placer_feature().mode == PlacerMode::Off && !freecam_feature().enabled) {
    if (app::binds().triggered(app::Command::SavePos))
      save_now();
    else if (app::binds().triggered(app::Command::LoadPos))
      (void)load_now();
  }

  const u32 load_mask = app::binds().mask(app::Command::LoadPos);
  const bool load_held = (platform::npad_input().held() & load_mask) != 0;
  if (pending_ && levitate_feature().record_status() == LinkRecordStatus::Ready && !load_held) {
    pending_ = false;
    writes_ = 0;
    lock_feature().hold_set(true);
    if (write_saved()) {
      settle_ = kSettleFrames;
      platform::log_printf("position load: writing %.3f %.3f %.3f", active_.x, active_.y, active_.z);
    } else
      lock_feature().hold_set(false);
  } else if (settle_ > 0) {
    settle_step();
  }
}

void PositionFeature::on_menu(app::MenuBuilder& root) noexcept {
  static constinit i32 step_idx = 2;  // default 1m
  static constexpr std::array<std::string_view, 4> kStepLabels = {"0.01", "0.1", "1", "10"};
  static constexpr std::array<double, 4> kStepVals = {0.01, 0.1, 1.0, 10.0};

  auto add_axis = [](app::MenuBuilder& sub, std::string_view lbl, int axis, std::string_view hint) {
    sub.dynamic_value(
           lbl,
           [axis](StringSink& out) noexcept {
             if (auto p = game::link_drawn_pos(); p.has_value()) {
               out.append_fixed(axis == 0 ? p->x : (axis == 1 ? p->y : p->z), 2);
             } else {
               out.cat("-");
             }
           },
           true, {},
           [axis](int delta) noexcept {
             nudge_link_axis(axis,
                             static_cast<double>(delta) * kStepVals[static_cast<usize>(step_idx)]);
           })
        .hint(hint);
  };

  root.submenu("link", [&](app::MenuBuilder& link) {
    link.submenu("position", [&](app::MenuBuilder& sub) {
      add_axis(sub, "x", 0, "d-left/right: move link along x by the step (L held: ten steps)");
      add_axis(sub, "y", 1, "d-left/right: move link up or down by the step (L held: ten steps)");
      add_axis(sub, "z", 2, "d-left/right: move link along z by the step (L held: ten steps)");
      sub.choice("step (m)", step_idx, kStepLabels)
          .hint("how far each press of x, y or z moves link")
          .setting_toggle("lock X", lock_feature().lock_x)
          .hint("Hold Link's X (map North/South) where he is; off after a map change")
          .setting_toggle("lock Y", lock_feature().lock_y)
          .hint("Hold Link's Y (height) where he is; off after a map change")
          .setting_toggle("lock Z", lock_feature().lock_z)
          .hint("Hold Link's Z (map East/West) where he is; off after a map change")
          .action("save position ({bind_save_pos})", []() noexcept { g_position.save_now(); })
          .hint("L: remember where Link is and which way he faces")
          .action("load position ({bind_load_pos})",
                  []() noexcept { (void)g_position.load_now(); })
          .hint("L: put Link back there (same map only)");
    });
  });
}

bool PositionFeature::remote_place(std::string_view args, StringSink& out) noexcept {
  app::ArgReader in(args);
  const auto x = in.real();
  const auto y = in.real();
  const auto z = in.real();
  if (!x || !y || !z) {
    (void)app::reply_err(out, "place <x> <y> <z> [deg]");
    return true;
  }
  set_saved(*x, *y, *z, in.real().value_or(0.0));
  (void)load_now();
  out.cat("place ok\n");
  return true;
}

bool PositionFeature::remote_pos(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "save")) {
    save_now();
    out.cat(saved_ ? "pos saved\n" : "pos save failed\n");
    return true;
  }
  if (iequals(args, "load")) {
    out.cat(load_now() ? "pos loaded\n" : "pos load failed\n");
    return true;
  }
  out.cat("err: pos <save|load>\n");
  return true;
}

std::span<const app::FeatureVerb> PositionFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb("pos", &PositionFeature::remote_pos),
      app::feature_verb("place", &PositionFeature::remote_place)};
  return kVerbs;
}

}  // namespace gz::features
