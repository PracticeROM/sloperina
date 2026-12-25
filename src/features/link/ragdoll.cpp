#include "features/link/ragdoll.hpp"

#include <array>
#include <cstdio>

#include "app/binds.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "features/debug/freecam.hpp"
#include "features/debug/placer.hpp"
#include "features/link/levitate.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "game/phive.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"
#include "render/ui_frame.hpp"

// Link's scheduler picks his reaction from his hit component H (the base component): with H's
// kBaseHitF4 at 0 and the hit's level at 3 or 4 it asks main+0x82AD00, which answers HugeHit for level
// 4. So a forced hit sets the level to 4 for a frame or so: the game then runs its own HugeHit reaction
// and the level goes back as soon as the reaction is on. When the game won't take a hit (a map's arrival, an
// event, a void-out...) nothing happens.
//
// C, Link's ragdoll controller, is found from his physics controller holder by a game function
// (ragdoll_controller). While its reaction is non-zero a reaction is on.
//
// Momentum: the ragdoll's start launches it with the reaction's throw alone, so a fall or a jump Link
// was in is lost. His controller body's velocity is sampled every frame the hit is pending, and on the
// frame the reaction comes on its vertical part is added to every bone's body in the ragdoll's list.
namespace gz::features {

namespace off = game::off;

namespace {

constexpr usize kCSize = 0x230;
constexpr usize kPSize = 0x1C40;
constexpr usize kHSize = 0x1D20;
constexpr u8 kHugeHitLevel = 4;
constexpr i32 kForceFrames = 5;  // the game took it within 1 frame every time it could
constexpr f32 kCarryMin = 1.0f;  // |vy| below this (units/s) isn't momentum worth keeping
constexpr u32 kMaxBones = 64;
constexpr i32 kTraceFrames = 40;
constexpr u32 kRecFrom = 0xE0;
constexpr u32 kRecTo = 0x300;
constexpr u32 kMaxHolderEntries = 64;

// H around a real hit, logged to compare with a forced one (not in the feature: it would sit in .data).
struct RagdollStore {
  std::array<u8, kRecTo - kRecFrom> prev;
  std::array<u8, kRecTo - kRecFrom> cur;
};
constinit RagdollStore g_store{};

bool writable(const game::GameEnv& env, uptr p, usize size) noexcept {
  return p && (p & 7u) == 0 && env.mem->is_mapped(p, size, platform::MemPerm::ReadWrite);
}

// Link, his player component and his ragdoll controller.
bool find(RagdollFeature::Held& out) noexcept {
  const auto& env = game::active_env();
  if (!env)
    return false;
  const uptr actor = game::link_actor();
  const uptr components = env.read_ptr(actor, off::kActorComponents);
  const uptr player = components ? env.read_ptr(components, off::kCompPlayer) : 0;
  const uptr holder = env.follow(components, {off::kCompPhysics, off::kPhysCtrl, off::kPhysCtrlHolder}).value_or(0);
  // the lookup walks the holder's list
  const auto count = env.read_opt(holder, off::kHolderCount);
  if (!writable(env, player, kPSize) || !writable(env, holder, 0x60) || !count.has_value() ||
      *count > kMaxHolderEntries) {
    return false;
  }
  const uptr entries = env.read_ptr(holder, off::kHolderEntries);
  if (*count && (!entries || !env.mem->is_mapped(entries, *count * sizeof(uptr), platform::MemPerm::Read)))
    return false;
  for (u32 i = 0; i < *count; ++i) {
    const uptr entry = env.read_ptr(entries + i * sizeof(uptr));
    if (!entry || !env.mem->is_mapped(entry, 8, platform::MemPerm::Read) || !env.read_ptr(entry))
      return false;
  }
  const uptr controller = game::call_game<uptr(uptr)>(env.main_base, env.build->ragdoll_controller, holder);
  if (!writable(env, controller, kCSize))
    return false;
  out = RagdollFeature::Held{actor, player, controller};
  return true;
}

uptr hit_component(const game::GameEnv& env, uptr actor) noexcept {
  const uptr h = env.follow(actor, {off::kActorComponents, off::kCompBase}).value_or(0);
  return writable(env, h, kHSize) ? h : 0;
}

void log_hex(const char* what, const std::array<u8, kRecTo - kRecFrom>& b) noexcept {
  for (u32 o = 0; o < b.size(); o += 16) {
    const u8* p = b.data() + o;
    platform::log_printf(
        "ragdoll: %s +%03x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x %02x%02x%02x%02x", what,
        static_cast<unsigned>(kRecFrom + o), p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9],
        p[10], p[11], p[12], p[13], p[14], p[15]);
  }
}

const char* ground_text(bool on_ground) noexcept { return on_ground ? "on ground" : "in air"; }

void on_menu_set(bool on) noexcept { (void)g_ragdoll.set(on); }

}  // namespace

constinit RagdollFeature g_ragdoll{};

bool RagdollFeature::known() const noexcept {
  const auto& env = game::active_env();
  return env && env.build->ragdoll_controller != 0u;
}

// Each frame: when a reaction starts that we didn't ask for (a bomb...), log H then and the frame
// before; log every change of reaction and every map change with what the ragdoll is doing.
void RagdollFeature::record(const Held& l) noexcept {
  const auto& env = game::active_env();
  const uptr h = hit_component(env, l.actor);
  const u32 reaction = env.read_or(l.controller, off::kRagdollReaction);
  const bool on_ground = (env.read_or(l.player, off::kPlayerOnGround) & 1u) != 0;
  const auto gd = game::active_gamedata();
  const auto m = gd.has_value() ? gd->get_str(game::field::kCurrentMap) : std::nullopt;
  if (m.has_value() && m->view() != map_.view()) {
    platform::log_printf("ragdoll: map %s -> %s: reaction %u, state %u, %s, void-out %u",
                         map_.empty() ? "-" : map_.c_str(), m->c_str(), static_cast<unsigned>(reaction),
                         static_cast<unsigned>(env.read_or(l.controller, off::kRagdollState)), ground_text(on_ground),
                         static_cast<unsigned>(env.read_or(l.player, off::kPlayerVoidOut)));
    map_.assign(m->view());
  }
  if (rec_have_ && reaction != rec_reaction_ && !active_ && !forcing_) {
    platform::log_printf("ragdoll: reaction %u -> %u (%s, void-out %u)", static_cast<unsigned>(rec_reaction_),
                         static_cast<unsigned>(reaction), ground_text(on_ground),
                         static_cast<unsigned>(env.read_or(l.player, off::kPlayerVoidOut)));
  }
  if (!h || !env.mem->read_bytes(h + kRecFrom, g_store.cur).has_value()) {
    rec_have_ = false;
    return;
  }
  if (rec_have_ && !rec_reaction_ && reaction && !active_ && !forcing_) {
    platform::log_printf("ragdoll: a hit started reaction %u (state %u); H %#lx", static_cast<unsigned>(reaction),
                         static_cast<unsigned>(env.read_or(l.controller, off::kRagdollState)),
                         static_cast<unsigned long>(h));
    log_hex("before", g_store.prev);
    log_hex("now", g_store.cur);
  }
  g_store.prev = g_store.cur;
  rec_have_ = true;
  rec_reaction_ = reaction;
}

// Puts the hit's level back.
void RagdollFeature::unforce() noexcept {
  const auto& env = game::active_env();
  if (forced_hit_ && env && writable(env, forced_hit_, kHSize))
    env.write(forced_hit_, off::kBaseHitLevel, forced_old_);
  forcing_ = 0;
  forced_hit_ = 0;
}

bool RagdollFeature::force_hit() noexcept {
  const auto& env = game::active_env();
  Held l{};
  if (!find(l))
    return false;
  const uptr h = hit_component(env, l.actor);
  if (!h)
    return false;
  forced_hit_ = h;
  forced_old_ = env.read_or(h, off::kBaseHitLevel);
  env.write(h, off::kBaseHitLevel, kHugeHitLevel);
  forcing_ = kForceFrames;
  held_ = l;
  const auto v = game::cct_velocity(l.actor);
  have_pre_ = v.has_value();
  if (v.has_value())
    pre_velocity_ = *v;
  platform::log_printf(
      "ragdoll: forcing a huge hit (H %#lx, level was %u, F0 %u, F4 %u), velocity %s%.2f,%.2f,%.2f",
      static_cast<unsigned long>(h), static_cast<unsigned>(forced_old_),
      static_cast<unsigned>(env.read_or(h, off::kBaseHitF0)),
      static_cast<unsigned>(env.read_or(h, off::kBaseHitF4)), have_pre_ ? "" : "(unknown) ",
      static_cast<double>(pre_velocity_.x), static_cast<double>(pre_velocity_.y),
      static_cast<double>(pre_velocity_.z));
  return true;
}

bool RagdollFeature::set(bool on) noexcept {
  if (on == active())
    return true;
  if (!on) {
    if (forcing_) {  // not taken yet: take the hit back
      unforce();
      held_ = {};
      return true;
    }
    // Ending the controller's reaction under HugeHit left Link frozen until a timeout (~15 s): like a
    // bomb's, it ends by itself.
    render::post_notice("the ragdoll ends by itself");
    return false;
  }
  if (!known()) {
    render::post_notice("ragdoll isn't known for this game version");
    return false;
  }
  if (!force_hit()) {
    render::post_notice("ragdoll: link not found");
    return false;
  }
  return true;
}

// The frame the reaction came on: add the vertical velocity Link had to the ragdoll's bones; then trace.
void RagdollFeature::carry_momentum(const Held& l, u32 reaction) noexcept {
  if (!carry_ && !trace_)
    return;
  const auto& env = game::active_env();
  std::array<uptr, kMaxBones> bodies{};
  u32 n = 0;
  if (const uptr r = env.read_ptr(l.controller, off::kRagdollList); writable(env, r, off::kRagdollBones.end())) {
    const u32 count = env.read_or(r, off::kRagdollBoneCount);
    const uptr bones = env.read_ptr(r, off::kRagdollBones);
    if (count && count <= kMaxBones && bones &&
        env.mem->is_mapped(bones, count * off::kRagdollBoneSize, platform::MemPerm::Read)) {
      for (u32 i = 0; i < count; ++i)
        bodies[i] = env.read_ptr(bones + i * off::kRagdollBoneSize, off::kRagdollBoneBody);
      n = count;
    }
  }
  std::array<char, 64> did{};
  if (carry_) {
    carry_ = 0;
    if (have_pre_ && (pre_velocity_.y < -kCarryMin || pre_velocity_.y > kCarryMin)) {
      u32 added = 0;
      i32 first = -1;
      Vec3 before{};
      for (u32 i = 0; i < n; ++i) {
        if (bodies[i] && game::cct_body_add_vertical_velocity(bodies[i], pre_velocity_.y, first < 0 ? &before : nullptr)) {
          ++added;
          if (first < 0)
            first = static_cast<i32>(i);
        }
      }
      if (added) {
        std::snprintf(did.data(), did.size(), " -> %+.2f added to %u/%u bones (bone %d vy was %.2f)", static_cast<double>(pre_velocity_.y),
                   added, n, first, static_cast<double>(before.y));
      } else {
        const uptr vt = n && bodies[0] ? env.read_ptr(bodies[0]) : 0;
        std::snprintf(did.data(), did.size(), " -> no bone body to add to (%u bones, vt %#lx)", n,
                   static_cast<unsigned long>(vt ? vt - env.main_base : 0));
      }
    }
    have_pre_ = false;
  }
  if (trace_) {
    --trace_;
    const auto v = game::cct_velocity(l.actor);
    const auto drawn = game::link_drawn_pos();
    const auto bone = n && bodies[0] ? game::cct_body_velocity(bodies[0]) : std::nullopt;
    const Vec3 vv = v.value_or(Vec3{});
    platform::log_printf("ragdoll: f%d reaction %u state %u vel %s%.2f,%.2f,%.2f bone0 vy %s%.2f drawn y %s%.3f%s",
                         kTraceFrames - trace_ - 1, static_cast<unsigned>(reaction),
                         static_cast<unsigned>(env.read_or(l.controller, off::kRagdollState)), v ? "" : "? ",
                         static_cast<double>(vv.x), static_cast<double>(vv.y), static_cast<double>(vv.z),
                         bone ? "" : "? ", static_cast<double>(bone.value_or(Vec3{}).y), drawn ? "" : "? ",
                         static_cast<double>(drawn.value_or(Vec3{}).y), did.data());
  }
}

void RagdollFeature::on_frame(bool menu_open) noexcept {
  // The actor placer's and the free camera's controller count as the menu's.
  const bool controls_taken = menu_open || placer_feature().mode != PlacerMode::Off || freecam_feature().enabled;
  if (!controls_taken && !levitate_feature().floating() && app::binds().triggered(app::Command::Ragdoll)) {
    (void)set(!active());
    return;
  }
  const auto& env = game::active_env();
  if (!env)
    return;
  Held l{};
  const bool found = known() && find(l);
  if (found)
    record(l);
  if (forcing_) {
    if (!found || l.actor != held_.actor || l.controller != held_.controller) {
      unforce();
      held_ = {};
      return;
    }
    const u32 reaction = env.read_or(l.controller, off::kRagdollReaction);
    if (!reaction) {  // not taken yet: still the velocity from before it
      if (const auto v = game::cct_velocity(l.actor); v.has_value()) {
        pre_velocity_ = *v;
        have_pre_ = true;
      }
    }
    if (reaction) {  // the game took it
      platform::log_printf("ragdoll: the game took the hit after %d frames (reaction %u, state %u)",
                           kForceFrames - forcing_ + 1, static_cast<unsigned>(reaction),
                           static_cast<unsigned>(env.read_or(l.controller, off::kRagdollState)));
      unforce();
      carry_ = 1;
      trace_ = kTraceFrames;
      last_reaction_ = reaction;
      last_state_ = env.read_or(l.controller, off::kRagdollState);
      last_ground_ = (env.read_or(l.player, off::kPlayerOnGround) & 1u) != 0;
      active_ = true;
    } else if (--forcing_ == 0) {
      have_pre_ = false;
      platform::log_printf("ragdoll: the game didn't take the hit");
      unforce();
      held_ = {};
      render::post_notice("can't knock Link over right now");
    }
    return;
  }
  if (!active_)
    return;
  if (!found || l.actor != held_.actor || l.controller != held_.controller) {
    platform::log_printf("ragdoll: link went away; let go");
    active_ = false;
    carry_ = trace_ = 0;
    held_ = {};
    return;
  }
  const u32 reaction = env.read_or(l.controller, off::kRagdollReaction);
  const u32 state = env.read_or(l.controller, off::kRagdollState);
  carry_momentum(l, reaction);
  if (reaction != last_reaction_ || state != last_state_) {
    platform::log_printf("ragdoll: reaction %u, state %u (%s, void-out %u)", static_cast<unsigned>(reaction),
                         static_cast<unsigned>(state),
                         ground_text((env.read_or(l.player, off::kPlayerOnGround) & 1u) != 0),
                         static_cast<unsigned>(env.read_or(l.player, off::kPlayerVoidOut)));
  }
  const bool ground = (env.read_or(l.player, off::kPlayerOnGround) & 1u) != 0;
  if (ground != last_ground_)
    platform::log_printf("ragdoll: %s", ground_text(ground));
  last_ground_ = ground;
  last_reaction_ = reaction;
  last_state_ = state;
  if (!reaction) {  // the game ended it itself
    platform::log_printf("ragdoll: the game ended it");
    render::post_notice("ragdoll ended");
    active_ = false;
    carry_ = trace_ = 0;
    held_ = {};
  }
}

void RagdollFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("link", [&](app::MenuBuilder& link) {
    link.submenu("actions", [&](app::MenuBuilder& sub) {
      sub.check("ragdoll ({ragdoll})", [this]() noexcept { return active(); }, on_menu_set)
          .hint("knock Link over, as a bomb does; he gets up by himself")
          .log_label("ragdoll:");
    });
  });
}

bool RagdollFeature::remote_ragdoll(std::string_view args, StringSink& out) noexcept {
  if (!args.empty())
    return app::reply_err(out, "ragdoll takes no arguments");
  out.cat(set(true) ? "ragdoll=ok\n" : "err: ragdoll not started\n");
  return true;
}

std::span<const app::FeatureVerb> RagdollFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("ragdoll", &RagdollFeature::remote_ragdoll)};
  return kVerbs;
}

}  // namespace gz::features
