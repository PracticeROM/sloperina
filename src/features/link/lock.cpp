#include "features/link/lock.hpp"

#include <array>

#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

constinit LockFeature g_lock{};

bool LockFeature::available() const noexcept {
  const auto env = game::active_env();
  return env.valid() && env.build->pair != nullptr && env.build->lock_slot != 0;
}

bool LockFeature::no_void_available() const noexcept {
  const auto env = game::active_env();
  return env.valid() && env.build->lock_slot != 0 && env.build->abyss_check != 0;
}

void LockFeature::sync_slot() noexcept {
  const auto env = game::active_env();
  if (!env.valid() || !env.build->lock_slot)
    return;
  (void)env.main_ptr<u64>(env.build->lock_slot).write(compute_mask());
}

void LockFeature::hold_set(bool on) noexcept {
  if (!available() || hold_ == on)
    return;
  hold_ = on;
  sync_slot();
}

// The menu's axis locks hold only in the map the first of them was set in.
void LockFeature::on_frame(bool /*menu_open*/) noexcept {
  const bool any_lock = lock_x || lock_y || lock_z;
  const auto gd = game::active_gamedata();
  const auto map = gd.has_value() ? gd->get_str(game::field::kCurrentMap) : std::nullopt;
  if (!any_lock) {
    lock_map_set_ = false;
  } else if (!lock_map_set_) {
    lock_map_ = map.value_or(FixedString<64>{});
    lock_map_set_ = true;
  } else if (map.has_value() && map->view() != lock_map_.view()) {
    lock_x = false;
    lock_y = false;
    lock_z = false;
    lock_map_set_ = false;
    render::post_notice("locks released: the map changed");
  }
  sync_slot();
}

void LockFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("link", [&](app::MenuBuilder& link) {
    link.submenu("scene interaction", [&](app::MenuBuilder& sub) {
      if (!no_void_available())
        return;
      sub.setting_toggle("no void outs", no_void_outs)
          .hint("the game never voids link out: he keeps falling instead")
          .log_label("no void outs:");
    });
  });
}

bool LockFeature::remote_lock(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "x")) lock_x = !lock_x;
  else if (iequals(args, "y")) lock_y = !lock_y;
  else if (iequals(args, "z")) lock_z = !lock_z;
  else if (iequals(args, "novoid")) no_void_outs = !no_void_outs;
  else if (iequals(args, "clear")) lock_x = lock_y = lock_z = false;
  else {
    out.cat("err: lock <x|y|z|novoid|clear>\n");
    return true;
  }
  sync_slot();
  out.cat("lock ok\n");
  return true;
}

std::span<const app::FeatureVerb> LockFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "lock", &LockFeature::remote_lock, "lock x|y|z|novoid|clear",
          "Flips the lock on one of Link's coordinates, or **no void outs**; `clear` lets go "
          "of the three coordinate locks.")};
  return kVerbs;
}

}  // namespace gz::features
