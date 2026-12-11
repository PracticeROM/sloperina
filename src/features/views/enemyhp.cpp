#include "features/views/enemyhp.hpp"

#include <array>
#include <cmath>

#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/containers.hpp"
#include "features/link/age.hpp"
#include "game/actors.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "platform/time.hpp"
#include "render/cpu_ui.hpp"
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
constinit usize g_n_near = 0;  // this frame's, in g_near

// Last frame's enemies and their life, for the log of hits.
struct Seen {
  uptr actor = 0;
  i32 life = 0;
};
constinit std::array<Seen, kMaxEnemies> g_seen{};
constinit usize g_n_seen = 0;

// Logs each drop in life since last frame (the log file only), then remembers this frame's enemies.
void log_hits(usize n) noexcept {
  for (usize i = 0; i < n; ++i) {
    const game::ActorInfo& a = g_near[i].info;
    for (usize j = 0; j < g_n_seen; ++j)
      if (g_seen[j].actor == a.ptr && a.hp < g_seen[j].life)
        platform::log_printf("enemy hp: %#lx %d -> %d of %d", static_cast<unsigned long>(a.ptr),
                             static_cast<int>(g_seen[j].life), static_cast<int>(a.hp),
                             static_cast<int>(a.max_hp));
  }
  g_n_seen = 0;
  for (usize i = 0; i < n; ++i)
    g_seen[g_n_seen++] = {g_near[i].info.ptr, g_near[i].info.hp};
}

// What a walk found, for the summary in the log, and the enemies it left out (the first few).
enum class Skip : u8 { Life, State, Max, Far, Unfightable };
constexpr std::array<const char*, 5> kSkipNames = {
    {"no life", "not running", "no max life", "too far", "can't be killed"}};
constexpr std::array<const char*, 5> kLifeNames = {
    {"ok", "no components", "no life component", "life unreadable", "no life values"}};

struct Skipped {
  uptr actor = 0;
  FixedString<64> name{};
  Skip why = Skip::Life;
  game::LifeRead life_read = game::LifeRead::Ok;
  i32 life = 0, max = 0;
  u32 state = 0;
  f32 distance = 0.0f;
};

struct WalkCounts {
  int entries = 0, actors = 0, with_life = 0, enemies = 0;
  std::array<Skipped, 8> skipped{};
  usize n_skipped = 0;
};

void note_skipped(WalkCounts& c, const game::ActorInfo& a, Skip why, f32 dist_sq) noexcept {
  if (c.n_skipped >= c.skipped.size())
    return;
  c.skipped[c.n_skipped++] = {a.ptr, a.name, why, a.life_read, a.has_life ? a.hp : 0, a.has_life ? a.max_hp : 0,
                              a.state, std::sqrt(dist_sq)};
}

constexpr int kReportFrames = 300;  // a summary in the log this often while enemy health is on
constinit int g_report_wait = 0;

void report(const WalkCounts& c, usize n, uptr link) noexcept {
  if (g_report_wait-- > 0)
    return;
  g_report_wait = kReportFrames;
  platform::log_printf("actors: %d entries, %d actors, %d with life, %d enemies within %.0f m (%d kept)", c.entries,
                       c.actors, c.with_life, c.enemies, 30.0, static_cast<int>(n));
  for (usize i = 0; i < n && i < 8; ++i) {
    const game::ActorInfo& e = g_near[i].info;
    platform::log_printf("actors: %s life %d/%d at %.2f, %.2f, %.2f (state %u)", e.name.c_str(),
                         static_cast<int>(e.hp), static_cast<int>(e.max_hp), static_cast<double>(e.pos.x),
                         static_cast<double>(e.pos.y), static_cast<double>(e.pos.z), static_cast<unsigned>(e.state));
  }
  // the enemies left out, and why: a boss without a bar shows here
  for (usize i = 0; i < c.n_skipped; ++i) {
    const Skipped& k = c.skipped[i];
    platform::log_printf("actors: skipped %s: %s (life %s %d/%d, state %u, %.1f m from Link)", k.name.c_str(),
                         kSkipNames[static_cast<usize>(k.why)], kLifeNames[static_cast<usize>(k.life_read)],
                         static_cast<int>(k.life), static_cast<int>(k.max), static_cast<unsigned>(k.state),
                         static_cast<double>(k.distance));
  }
  game::ActorInfo l{};
  if (link && game::actor_read(link, l) && l.has_life)
    if (const auto h = game::link_health())
      platform::log_printf("actors: Link's life %d/%d (link.c: %d/%d)", static_cast<int>(l.hp),
                           static_cast<int>(l.max_hp), static_cast<int>(h->cur.read().value_or(0)),
                           static_cast<int>(h->max.read().value_or(0)));
}

}  // namespace

constinit EnemyHpFeature g_enemyhp{};

namespace {

constexpr f32 kDrainWaitMs = 280.0f;
constexpr f32 kDrainMs = 420.0f;
constexpr f32 kForgetMs = 2000.0f;

f32 ms_since(u64 then, u64 now) noexcept {
  return static_cast<f32>(now - then) * 1000.0f / static_cast<f32>(platform::tick_frequency());
}

}  // namespace

// The share above the life still shown as lost: it stays for kDrainWaitMs after a hit, then drains
// over kDrainMs, easing out, in real time; a second hit drains on from where the first got to.
f32 EnemyHpFeature::drained(uptr actor, i32 life, i32 max_life, f32 share, u64 now) noexcept {
  TrackedEnemy* slot = nullptr;
  TrackedEnemy* free_slot = nullptr;
  for (auto& t : tracked_) {
    if (t.actor == actor && t.seen)
      slot = &t;
    else if (!free_slot && (!t.seen || ms_since(t.seen, now) > kForgetMs))
      free_slot = &t;
  }
  if (!slot) {
    if (!free_slot)
      return share;
    slot = free_slot;
    *slot = TrackedEnemy{.actor = actor, .life = life, .shown = share, .hit = 0, .seen = 0};
  }
  const auto eased = [&](f32 from, f32 to) noexcept {
    f32 t = (ms_since(slot->hit, now) - kDrainWaitMs) / kDrainMs;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    return from + (to - from) * (1.0f - (1.0f - t) * (1.0f - t));
  };
  if (life < slot->life) {
    f32 from = slot->shown;
    if (slot->hit) {
      const f32 prev = max_life > 0 ? static_cast<f32>(slot->life) / static_cast<f32>(max_life) : 0.0f;
      from = eased(from, prev);
    }
    slot->shown = from;
    slot->hit = now;
  } else if (life > slot->life) {
    slot->hit = 0;
  }
  slot->life = life;
  slot->seen = now;
  if (!slot->hit)
    return slot->shown = share;
  if ((ms_since(slot->hit, now) - kDrainWaitMs) / kDrainMs >= 1.0f) {
    slot->hit = 0;
    return slot->shown = share;
  }
  return eased(slot->shown, share);
}

// Each frame, the game paused too (as the C build's): this frame's enemies near Link, their hits
// in the log, and now and then a summary.
void EnemyHpFeature::on_frame(bool /*menu_open*/) noexcept {
  g_n_near = 0;
  if (!shown) {
    g_n_seen = 0;
    return;
  }

  const uptr link = game::link_actor();
  const auto link_pos = game::link_drawn_pos();
  if (!link_pos) {
    log_hits(0);
    return;
  }
  constexpr f32 kRangeSq = 30.0f * 30.0f;

  usize n_near = 0;
  WalkCounts counts{};
  counts.entries = static_cast<int>(game::for_each_actor([&](const game::ActorInfo& a) noexcept {
    ++counts.actors;
    if (a.ptr == link)
      return;
    const bool enemy = is_enemy_actor(a.name.view());
    const f32 dist_sq = (a.pos - *link_pos).len_sq();
    if (!a.has_life) {
      if (enemy)
        note_skipped(counts, a, Skip::Life, dist_sq);
      return;
    }
    ++counts.with_life;
    if (!enemy)
      return;
    if (!game::actor_alive(a) || a.max_hp <= 0) {
      note_skipped(counts, a, a.max_hp <= 0 ? Skip::Max : Skip::State, dist_sq);
      return;
    }
    if (dist_sq > kRangeSq) {
      note_skipped(counts, a, Skip::Far, dist_sq);
      return;
    }
    if (!a.killable) {  // its life is the default 100 and means nothing
      note_skipped(counts, a, Skip::Unfightable, dist_sq);
      return;
    }
    ++counts.enemies;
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
  }));
  report(counts, n_near, link);
  g_n_near = n_near;
  log_hits(n_near);
}

void EnemyHpFeature::on_overlay(render::Overlay3D& ov) noexcept {
  if (!shown)
    return;
  constexpr f32 kBarHeight = 1.8f;
  const usize n_near = g_n_near;
  const u64 now = platform::monotonic_ticks();
  for (usize n = 0; n < n_near; ++n) {
    const game::ActorInfo& a = g_near[n].info;
    if (a.hp <= 0)
      continue;
    const f32 frac = a.hp >= a.max_hp ? 1.0f : static_cast<f32>(a.hp) / static_cast<f32>(a.max_hp);

    const f32 trail_frac = drained(a.ptr, a.hp, a.max_hp, frac, now);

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
        .log_label("enemy health:")
        .setting_toggle("display through walls", xray)
        .indent(2)
        .hint("also the bars of enemies behind the scenery (the game's style)")
        .log_label("enemy health through walls:")
        .action("reload map",
                []() noexcept {
                  render::post_noticef("reload map (%s)",
                                       age_feature().wanted() == kAgeAdult ? "adult" : "child");
                  age_feature().reload_scene();
                  app::menu_system().set_open(false);  // so the reload can be watched
                })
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
