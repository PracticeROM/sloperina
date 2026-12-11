#include "features/views/enemyhp.hpp"

#include <array>

#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/containers.hpp"
#include "features/link/age.hpp"
#include "game/actors.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "render/overlay3d.hpp"
#include "render/scene_depth.hpp"

namespace gz::features {

namespace {

bool is_enemy_actor(std::string_view name) noexcept { return name.starts_with("Enemy_"); }

constexpr usize kMaxEnemies = 32;

struct NearEnemy {
  game::ActorInfo info{};
  f32 dist_sq = 0.0f;
};

constinit std::array<NearEnemy, kMaxEnemies> g_near{};

}  // namespace

constinit EnemyHpFeature g_enemyhp{};

void EnemyHpFeature::on_frame(bool /*menu_open*/) noexcept {
  for (auto& t : tracked_) {
    if (t.actor != 0 && ++t.stale > 120u)
      t = TrackedEnemy{};
  }
}

void EnemyHpFeature::on_overlay(render::Overlay3D& ov) noexcept {
  if (!shown)
    return;
  if (auto gd = game::active_gamedata();
      gd.has_value() && (gd->game_paused() || gd->game_menu_screen())) {
    return;
  }

  const uptr link = game::link_actor();
  const auto link_pos = game::link_drawn_pos();
  if (!link_pos)
    return;
  constexpr f32 kRangeSq = 30.0f * 30.0f;
  constexpr f32 kBarHeight = 1.8f;

  usize n_near = 0;
  game::for_each_actor([&](const game::ActorInfo& a) noexcept {
    if (a.ptr == link || !a.has_life || a.max_hp <= 0 || a.hp <= 0 || !game::actor_alive(a) ||
        !a.killable)
      return;
    if (!is_enemy_actor(a.name.view()))
      return;
    const f32 dist_sq = (a.pos - *link_pos).len_sq();
    if (dist_sq > kRangeSq)
      return;
    usize slot = n_near;
    if (n_near < kMaxEnemies) {
      ++n_near;
    } else {
      slot = 0;
      for (usize i = 1; i < n_near; ++i) {
        if (g_near[i].dist_sq > g_near[slot].dist_sq)
          slot = i;
      }
      if (g_near[slot].dist_sq <= dist_sq)
        return;
    }
    g_near[slot].info = a;
    g_near[slot].dist_sq = dist_sq;
  });

  for (usize n = 0; n < n_near; ++n) {
    const game::ActorInfo& a = g_near[n].info;
    const f32 frac = a.hp >= a.max_hp ? 1.0f : static_cast<f32>(a.hp) / static_cast<f32>(a.max_hp);

    // Find or allocate drain-trail tracker for this enemy.
    const auto find = [this](uptr actor) noexcept -> TrackedEnemy* {
      for (auto& t : tracked_) {
        if (t.actor == actor)
          return &t;
      }
      return nullptr;
    };
    TrackedEnemy* tr = find(a.ptr);
    if (!tr && (tr = find(0)) != nullptr) {
      tr->actor = a.ptr;
      tr->last_hp = a.hp;
      tr->trail_frac = frac;
      tr->stale = 0;
    }

    f32 trail_frac = frac;
    if (tr) {
      tr->stale = 0;
      if (a.hp < tr->last_hp)
        platform::log_printf("enemyhp: %s %d -> %d / %d", a.name.c_str(), tr->last_hp, a.hp,
                             a.max_hp);
      tr->last_hp = a.hp;
      if (tr->trail_frac > frac)
        tr->trail_frac -= (tr->trail_frac - frac) * 0.08f;
      else
        tr->trail_frac = frac;
      trail_frac = tr->trail_frac;
    }

    render::OverlayBar bar{};
    bar.id = a.ptr;
    bar.base_pos = a.pos;
    bar.world_pos = {a.pos.x, a.pos.y + kBarHeight, a.pos.z};
    bar.hp = a.hp;
    bar.max_hp = a.max_hp;
    bar.hp_frac = frac;
    bar.trail_frac = trail_frac;
    bar.probe_slot = xray ? -1 : static_cast<i32>(n);
    bar.xray = xray;
    bar.label.cat(a.hp, '/', a.max_hp);
    ov.bar(bar);
  }
}

void EnemyHpFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("scene", [this](app::MenuBuilder& v) {
    v.heading("enemies")
        .setting_toggle("display enemy health", shown)
        .hint("a bar and life/max over each enemy")
        .setting_toggle("display through walls", xray)
        .indent(2)
        .hint("also the bars of enemies behind the scenery (the game's style)")
        .action("reload map", []() noexcept { age_feature().reload_scene(); })
        .hint("L: reload this map (at the age set in the link menu)");
  });
}

void EnemyHpFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("enemy_health", shown);
  s.visit("enemy_health_xray", xray);
}

bool EnemyHpFeature::remote_enemyhp(std::string_view args, StringSink& out) noexcept {
  if (args == "xray") {
    xray = !xray;
    out.cat(xray ? "xray=on" : "xray=off");
  } else {
    (void)app::remote_toggle_flag("enemyhp", args, shown, out);
  }
  return true;
}

std::span<const app::FeatureVerb> EnemyHpFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("enemyhp", &EnemyHpFeature::remote_enemyhp)};
  return kVerbs;
}

}  // namespace gz::features
