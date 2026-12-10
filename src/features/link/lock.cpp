#include "features/link/lock.hpp"

#include <array>

#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"

namespace gz::features {

namespace {
}  // namespace

constinit LockFeature g_lock{};

bool LockFeature::available() const noexcept {
  const auto env = game::active_env();
  return env.valid() && env.build->lock_slot != 0;
}

void LockFeature::sync_slot() noexcept {
  const auto env = game::active_env();
  if (!env.valid() || !env.build->lock_slot)
    return;
  (void)env.main_ptr<u64>(env.build->lock_slot).write(compute_mask());
}

void LockFeature::hold_set(bool on) noexcept {
  hold_ = on;
  sync_slot();
}

void LockFeature::on_frame(bool /*menu_open*/) noexcept {
  // Release manual axis locks on map change.
  if (const auto cur_map = game::current_map(); !cur_map.empty()) {
    if (!last_map_.empty() && last_map_.view() != cur_map.view()) {
      lock_x = false;
      lock_y = false;
      lock_z = false;
    }
    last_map_ = cur_map;
  }
  sync_slot();
}

void LockFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("link", [&](app::MenuBuilder& link) {
    link.submenu("scene interaction", [&](app::MenuBuilder& sub) {
      sub.setting_toggle("no void outs", no_void_outs)
          .hint("the game never voids link out: he keeps falling instead");
    });
  });
}

void LockFeature::on_settings(app::SettingsVisitor& v) noexcept {
  v.visit("no_void_outs", no_void_outs);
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
  static constexpr std::array kVerbs{app::feature_verb("lock", &LockFeature::remote_lock)};
  return kVerbs;
}

}  // namespace gz::features
