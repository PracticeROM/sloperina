#include "features/link/remake.hpp"

#include "core/state_machine.hpp"
#include "features/link/age.hpp"
#include "features/link/levitate.hpp"
#include "features/link/position.hpp"
#include "features/scene/warp.hpp"
#include "game/game_patch.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr u32 kStartMaxFrames = 1800;
constexpr u32 kSettleFrames = 30;
constexpr u32 kPutBackMaxFrames = 120;
constexpr u32 kPutBackRetry = 20;
constexpr f32 kPutBackNearSq = 0.3f * 0.3f;

}  // namespace

constinit RemakeFeature g_remake{};

bool RemakeFeature::start(int target_age) noexcept {
  if (pending()) {
    render::post_notice("link is being made again: wait for it");
    return false;
  }
  const int cur = age_feature().current();
  if (!game::link_actor() || cur < 0) {
    render::post_notice("can't make link again: no link here");
    return false;
  }
  target_age_ = (target_age == kAgeChild) ? kAgeChild : kAgeAdult;
  restore_clothes_ = (cur == target_age_);
  saved_tunic_.clear();
  saved_boots_.clear();
  if (auto gd = game::active_gamedata(); gd.has_value()) {
    if (auto t = gd->get_str(game::field::kEquipTunic); t.has_value())
      saved_tunic_.assign(t->view());
    if (auto b = gd->get_str(game::field::kEquipBoots); b.has_value())
      saved_boots_.assign(b->view());
  }
  if (auto p = game::link_drawn_pos(); p.has_value()) {
    spot_ = *p;
    have_spot_ = true;
  } else {
    have_spot_ = false;
  }
  state_ = Starting{game::frame_counter()};
  return true;
}

void RemakeFeature::start_load(int age, bool to_target) noexcept {
  if (!age_feature().reload_map_as(age)) {
    state_ = Idle{};  // reload_map_as said why
    return;
  }
  const u32 now = game::frame_counter();
  if (to_target)
    state_ = ToTarget{now, false, 0};
  else
    state_ = ThroughOther{now, false, 0};
}

void RemakeFeature::finish() noexcept {
  state_ = Idle{};
  render::post_notice("link made again");
}

void RemakeFeature::on_frame(bool /*menu_open*/) noexcept {
  if (!pending())
    return;
  const u32 now = game::frame_counter();

  auto handle_load_phase = [&](bool& lost, u32& found_frame, bool is_through_other) {
    if (warp_feature().abandoned()) {
      state_ = Idle{};
      render::post_notice("link wasn't made again: the map didn't reload");  // age's frame puts the age back
      return;
    }
    if (warp_feature().pending())
      return;
    if (levitate_feature().record_status() != LinkRecordStatus::Ready) {
      lost = true;
      found_frame = 0;
      return;
    }
    if (!lost)
      return;
    if (warp_feature().event_running()) {
      found_frame = 0;
      return;
    }
    if (!found_frame)
      found_frame = now;
    if (now - found_frame < kSettleFrames)
      return;

    if (is_through_other) {
      start_load(target_age_, true);
      return;
    }
    if (restore_clothes_) {
      if (auto gd = game::active_gamedata(); gd.has_value()) {
        (void)gd->set_str(game::field::kEquipTunic, saved_tunic_.view());
        (void)gd->set_str(game::field::kEquipBoots, saved_boots_.view());
      }
    }
    if (!have_spot_) {
      finish();
      return;
    }
    state_ = PutBack{now};
  };

  std::visit(
      Overloaded{
          [](Idle&) {},
          [&](Starting& st) {
            const int cur = age_feature().current();
            if (game::game_patch_searching() || warp_feature().pending() ||
                warp_feature().event_running() ||
                levitate_feature().record_status() != LinkRecordStatus::Ready || cur < 0) {
              if (now - st.start_frame > kStartMaxFrames) {
                state_ = Idle{};
                render::post_notice("link wasn't made again: the game stayed busy");
              }
              return;
            }
            if (cur != target_age_) {
              platform::log_printf("remake: one load, to %s", target_age_ == kAgeChild ? "child" : "adult");
              start_load(target_age_, true);
            } else {
              const int other = (target_age_ == kAgeChild) ? kAgeAdult : kAgeChild;
              platform::log_printf("remake: two loads, through %s", other == kAgeChild ? "child" : "adult");
              start_load(other, false);
            }
          },
          [&](ThroughOther& th) { handle_load_phase(th.lost, th.found_frame, true); },
          [&](ToTarget& tt) { handle_load_phase(tt.lost, tt.found_frame, false); },
          [&](PutBack& pb) {
            if (auto at = game::link_drawn_pos(); at.has_value()) {
              if (dist_sq_xz(*at, spot_) <= kPutBackNearSq && !position_feature().busy()) {
                finish();
                return;
              }
            }
            if (now - pb.start_frame >= kPutBackMaxFrames) {
              finish();
              return;
            }
            if ((now - pb.start_frame) % kPutBackRetry == 0 &&
                levitate_feature().record_status() == LinkRecordStatus::Ready) {
              (void)position_feature().goto_pos_quiet(spot_.x, spot_.y, spot_.z);
            }
          },
      },
      state_);
}

}  // namespace gz::features
