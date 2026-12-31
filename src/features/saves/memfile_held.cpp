#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

#include "core/math.hpp"
#include "features/saves/memfile_actors_internal.hpp"
#include "game/actors.hpp"
#include "platform/log.hpp"

namespace gz::features {

namespace memfile_detail {

namespace {

constexpr u32 kCompLiftable = 0x2C0u;
constexpr u32 kCompLifter = 0x2C8u;
constexpr u32 kLifterTargetLink = 0x1B0u;  // inner ActorLink in the lifter+0x1A8 holder
constexpr u32 kLifterState = 0x2B0u;
constexpr u32 kPlayerLiftFlags = 0xE40u;

constexpr i32 kHeldFindFrames = 45;
constexpr i32 kHeldSettleFrames = 2;
constexpr i32 kHeldSpawnTimeout = 120;
constexpr i32 kHeldReapplyBb = 4;
constexpr i32 kHeldWatchFrames = 120;
constexpr i32 kHeldSpawnedMax = 8;

constexpr u32 kActionVerbLift = 0x2Bu;

bool spawn_handle(std::string_view name, Vec3 pos, f32 yaw, uptr& handle) noexcept {
  if (g_hooks && g_hooks->spawn)
    return g_hooks->spawn(name, pos, yaw, handle);
  return game::actor_spawn_handle(name, pos, yaw, handle);
}

game::SpawnPollResult spawn_poll(uptr& handle, uptr& out) noexcept {
  if (g_hooks && g_hooks->spawn_poll)
    return g_hooks->spawn_poll(handle, out);
  return game::actor_spawn_poll(handle, out);
}

void spawn_cancel(uptr& handle) noexcept {
  if (g_hooks && g_hooks->spawn_cancel)
    g_hooks->spawn_cancel(handle);
  else
    game::actor_spawn_cancel(handle);
  handle = 0;
}

struct HeldPostLoad {
  uptr held_reapply_actor = 0;
  i32 held_reapply_frames = 0;
  i32 held_reapply_slot = 0;
  uptr held_watch_actor = 0;
  i32 held_watch_frames = 0;
  u32 held_watch_lstate = 0;
  u32 held_watch_astate = 0;
  u32 held_watch_verb = 0;
  uptr held_spawn_handle = 0;
  uptr held_target_actor = 0;
  i32 held_settle_frames = 0;
  bool held_spawn_tried = false;
  std::array<uptr, kHeldSpawnedMax> spawned_held_actors{};
  i32 spawned_held_count = 0;
};

constinit HeldPostLoad g_post{};

uptr link_lifter_comp(uptr link) noexcept {
  const uptr lifter = actor_comp(link, kCompLifter);
  return lifter && mapped(lifter, kLifterState + 4u) ? lifter : 0;
}

uptr actor_liftable_comp(uptr actor) noexcept {
  const uptr liftable = actor_comp(actor, kCompLiftable);
  return liftable && mapped(liftable, 0x280u) ? liftable : 0;
}

uptr lifter_held_actor(uptr lifter) noexcept {
  if (!lifter)
    return 0;
  u32 st = 0;
  if (!rd32(lifter + kLifterState, st) || (st & ~1u) != 2u)
    return 0;
  const uptr target = memfile_handle_actor(mem(), lifter + kLifterTargetLink);
  if (!aligned_ok(target) || !mapped(target, kActorPreActor + 8u))
    return 0;
  return actor_state(target) >= 7u ? 0 : target;
}

void record_spawned_held_actor(uptr actor) noexcept {
  if (!actor)
    return;
  for (i32 i = 0; i < g_post.spawned_held_count; ++i)
    if (g_post.spawned_held_actors[static_cast<usize>(i)] == actor)
      return;
  if (g_post.spawned_held_count < kHeldSpawnedMax)
    g_post.spawned_held_actors[static_cast<usize>(g_post.spawned_held_count++)] = actor;
  else
    g_post.spawned_held_actors[kHeldSpawnedMax - 1] = actor;
}

void apply_held_actor_state(uptr target, const MemfileHeld& h) noexcept {
  actor_apply_transform(target, h.pos, h.rot);
  if (h.flags & kHeldFLife) {
    uptr cur_hp = 0, max_hp = 0;
    if (actor_life_ptrs(target, cur_hp, max_hp, true)) {
      i32 want = std::max(h.life, 0);
      const i32 top = rd<i32>(max_hp);
      if (top > 0 && want > top)
        want = top;
      wr<i32>(cur_hp, want);
    }
  }
  if (h.actor_bb && h.actor_bb.size())
    (void)restore_bb_blob(actor_own_blackboard(target), h.actor_bb.span());
  if (h.ai_bb && h.ai_bb.size())
    (void)restore_bb_blob(actor_ai_blackboard(target), h.ai_bb.span());
  if (h.flags & kHeldFCucco)
    apply_held_cucco_state(target, h);
}

// Link's player component, when it and his base component point back at him.
uptr link_player_component(uptr link) noexcept {
  const uptr player = actor_comp(link, kCompPlayer);
  const uptr base = actor_comp(link, game::off::kCompBase);
  if (!player || !base || !mapped(player, 0x1914u, true) || !mapped(base, 0x18A4u, true) ||
      ptr(player + 0x18u) != link || ptr(base + 0x1340u) != link)
    return 0;
  return player;
}

bool bind_held_actor(uptr link, uptr target) noexcept {
  const auto& b = build();
  if (!b.actor_link_set || !b.lifter_force_lift || !b.player_lift_anim || !b.bsa_set_action_verb)
    return false;
  const uptr lifter = link_lifter_comp(link);
  if (!lifter)
    return false;
  const uptr mb = main_base();
  alignas(8) std::array<u64, 3> link_obj = {
      b.event_req_sub_vt ? mb + b.event_req_sub_vt + 0x10u : 0u,
      0u,
      0x1FFFFFFFFull,
  };
  if (g_hooks && g_hooks->link_set)
    g_hooks->link_set(link_obj.data(), target, 0);
  else
    game::call_game<void(void*, uptr, u16)>(mb, b.actor_link_set, link_obj.data(), target, u16{0});
  static constexpr char kEmptyKey[] = "";
  const char* key_ptr = kEmptyKey;
  const bool ok = (g_hooks && g_hooks->force_lift)
                      ? g_hooks->force_lift(lifter, link_obj.data(), &key_ptr, true)
                      : game::call_game<bool(uptr, void*, const char* const*, bool)>(
                            mb, b.lifter_force_lift, lifter, link_obj.data(), &key_ptr, true);
  int bsa_rc = -1;
  if (ok) {
    if (g_hooks && g_hooks->lift_anim)
      g_hooks->lift_anim(link, link_obj.data());
    else
      game::call_game<void(uptr, void*)>(mb, b.player_lift_anim, link, link_obj.data());
    const uptr player = link_player_component(link);
    if (player && mapped(player + kPlayerLiftFlags, 4, true))
      wr<u32>(player + kPlayerLiftFlags, rd<u32>(player + kPlayerLiftFlags) | 2u);
    if (const uptr link_bsa = actor_bsa_comp(link))
      bsa_rc = bsa_request_verb(link_bsa, kActionVerbLift, 1u, 0x101u);
  }
  u32 lst_after = 0;
  (void)rd32(lifter + kLifterState, lst_after);
  platform::log_printf("memfiles: bind_held_actor target=%#lx force_lift=%d state=%u bsa_lift_rc=%d",
                       static_cast<unsigned long>(target), ok ? 1 : 0, static_cast<unsigned>(lst_after), bsa_rc);
  if (b.event_req_sub_dtor) {
    if (g_hooks && g_hooks->link_dtor)
      g_hooks->link_dtor(link_obj.data());
    else
      game::call_game<void(void*)>(mb, b.event_req_sub_dtor, link_obj.data());
  }
  return ok;
}

}  // namespace

void clear_held_jobs() noexcept {
  g_post.held_reapply_actor = 0;
  g_post.held_reapply_frames = 0;
  g_post.held_watch_actor = 0;
  g_post.held_watch_frames = 0;
  g_post.held_target_actor = 0;
  g_post.held_settle_frames = 0;
  g_post.held_spawn_tried = false;
  if (g_post.held_spawn_handle)
    spawn_cancel(g_post.held_spawn_handle);
}

void forget_spawned_held_actors() noexcept { g_post.spawned_held_count = 0; }

void step_held_bb_reapply() noexcept {
  if (g_post.held_reapply_frames > 0 && g_post.held_reapply_actor) {
    g_post.held_reapply_frames--;
    const uptr a = g_post.held_reapply_actor;
    if (g_post.held_reapply_slot >= 0 && g_post.held_reapply_slot < static_cast<i32>(kMemfileSlots) &&
        mapped(a, kActorPreActor + 8u) && actor_state(a) < 7u) {
      const MemfileHeld& h = memfile_feature().slot(static_cast<usize>(g_post.held_reapply_slot)).held;
      if (h.valid && h.actor_bb && h.actor_bb.size())
        (void)restore_bb_blob(actor_own_blackboard(a), h.actor_bb.span());
    } else {
      g_post.held_reapply_frames = 0;
    }
    if (g_post.held_reapply_frames <= 0)
      g_post.held_reapply_actor = 0;
  }
}

void step_held_watch(uptr link) noexcept {
  if (g_post.held_watch_frames > 0 && g_post.held_watch_actor) {
    g_post.held_watch_frames--;
    const i32 f = kHeldWatchFrames - g_post.held_watch_frames;
    const uptr w = g_post.held_watch_actor;
    const uptr lifter = link_lifter_comp(link);
    u32 lst = 99u;
    if (lifter)
      (void)rd32(lifter + kLifterState, lst);
    const bool is_mapped = mapped(w, kActorPreActor + 8u);
    const u32 ast = is_mapped ? actor_state(w) : 99u;
    const u32 verb = is_mapped ? actor_cur_verb(w) : 0u;
    if (lst != g_post.held_watch_lstate || ast != g_post.held_watch_astate || verb != g_post.held_watch_verb) {
      std::array<f32, 3> p{};
      if (is_mapped && mapped(w + kActorPos, 12))
        (void)read_pod(mem(), w + kActorPos, p);
      const f32 alpha = is_mapped ? actor_model_alpha(w) : -1.0f;
      platform::log_printf(
          "memfiles: held +%df target=%#lx lifter_st=%u->%u astate=%u->%u verb=%#x->%#x alpha=%.2f pos=%.1f,%.1f,%.1f",
          f, static_cast<unsigned long>(w), static_cast<unsigned>(g_post.held_watch_lstate), static_cast<unsigned>(lst),
          static_cast<unsigned>(g_post.held_watch_astate), static_cast<unsigned>(ast),
          static_cast<unsigned>(g_post.held_watch_verb), static_cast<unsigned>(verb), static_cast<double>(alpha),
          static_cast<double>(p[0]), static_cast<double>(p[1]), static_cast<double>(p[2]));
      g_post.held_watch_lstate = lst;
      g_post.held_watch_astate = ast;
      g_post.held_watch_verb = verb;
    }
    if (!is_mapped || ast >= 7u || g_post.held_watch_frames <= 0)
      g_post.held_watch_actor = 0;
  }
}

}  // namespace memfile_detail

using namespace memfile_detail;

bool capture_held_actor(MemfileSlot& slot, MemfilePool& pool) noexcept {
  if (!game::active_env().valid())
    return true;
  const uptr link = link_actor_now();
  const uptr target = lifter_held_actor(link_lifter_comp(link));
  if (!target || target == link)
    return true;
  FixedString<65> name{};
  if (!actor_name(target, name))
    return true;
  FixedString<64> pack{};
  const std::string_view pack_name =
      game::actor_pack_name(target, pack) && !pack.empty() ? pack.view() : name.view();

  MemfileHeld& h = slot.held;
  h.clear();
  h.valid = true;
  (void)actor_preactor_id(target, h.instance_id);
  h.name_hash = fnv1a_str(name.view());
  const usize pn = std::min(pack_name.size(), kHeldNameLen - 1);
  std::memcpy(h.pack_name.data(), pack_name.data(), pn);
  h.pack_name[pn] = '\0';
  (void)read_pod(mem(), target + kActorPos, h.pos);
  (void)read_pod(mem(), target + kActorRot, h.rot);

  uptr cur_hp = 0, max_hp = 0;
  if (actor_life_ptrs(target, cur_hp, max_hp, false)) {
    h.flags |= kHeldFLife;
    h.life = rd<i32>(cur_hp);
    h.max_life = rd<i32>(max_hp);
  }

  const auto keep_bb = [&](uptr bb, MemfileBuf& dst) noexcept {
    auto scratch = game_scratch();
    const auto bb_scratch = scratch.array<u8>(kHeldBbMax);
    u32 len = 0;
    if (!capture_bb_blob(bb, bb_scratch, len) || !len)
      return true;
    dst = MemfileBuf::alloc(pool, len);
    if (!dst)
      return false;
    std::memcpy(dst.data(), bb_scratch.data(), len);
    return true;
  };
  if (!keep_bb(actor_own_blackboard(target), h.actor_bb) || !keep_bb(actor_ai_blackboard(target), h.ai_bb))
    return false;

  if (is_cucco_name(name.view()) || is_cucco_name(std::string_view(h.pack_name.data()))) {
    if (capture_cucco_state(target, h.instance_id, h.name_hash, h.cucco))
      h.flags |= kHeldFCucco;
  }
  return true;
}

bool held_restore_possible(const MemfileSlot& slot) noexcept {
  const auto& env = game::active_env();
  return slot.held.valid && env.valid() && env.build->actor_link_set && env.build->lifter_force_lift;
}

void begin_held_restore() noexcept {
  g_post.held_target_actor = 0;
  g_post.held_settle_frames = 0;
  g_post.held_spawn_tried = false;
  if (g_post.held_spawn_handle)
    spawn_cancel(g_post.held_spawn_handle);
}

bool step_held_restore(const MemfileSlot& st, usize slot_idx, i32 phase_frames) noexcept {
  const MemfileHeld& h = st.held;
  const uptr link = link_actor_now();
  if (!h.valid || !link || !game::active_env().valid())
    return true;
  const int n = static_cast<int>(slot_idx + 1);
  const char* pack = h.pack_name.data();
  if (st.have_pos && !memfile_link_at(st, 0))
    (void)memfile_move_link(st);

  const auto give_up = [&]() noexcept {
    memfile_restore_link_extra(st);
    return true;
  };

  if (!g_post.held_target_actor) {
    if (g_post.held_spawn_handle) {
      uptr spawned = 0;
      const auto sp = spawn_poll(g_post.held_spawn_handle, spawned);
      if (sp == game::SpawnPollResult::Made && spawned) {
        g_post.held_target_actor = spawned;
        record_spawned_held_actor(spawned);
      } else if (sp == game::SpawnPollResult::Failed || phase_frames > kHeldSpawnTimeout) {
        if (g_post.held_spawn_handle)
          spawn_cancel(g_post.held_spawn_handle);
        platform::log_printf("memfile %d load: held actor %s failed to spawn", n, pack);
        return give_up();
      } else {
        return false;
      }
    } else {
      if (h.instance_id) {
        // Any live Banc actor with the ID and name (state 5/6 included): wake or wait for the real
        // one rather than spawn a copy.
        uptr found = 0;
        walk_actor_tree([&](uptr actor) noexcept {
          if (found || actor == link)
            return;
          u64 id = 0;
          if (!actor_preactor_id(actor, id) || id != h.instance_id)
            return;
          FixedString<65> name{};
          if (!actor_name(actor, name))
            return;
          if (h.name_hash && fnv1a_str(name.view()) != h.name_hash)
            return;
          if (actor_state(actor) >= 7u)
            return;
          found = actor;
        });
        if (found)
          g_post.held_target_actor = found;
      }
      if (!g_post.held_target_actor) {
        if (h.instance_id && phase_frames < kHeldFindFrames)
          return false;
        if (!g_post.held_spawn_tried && pack[0]) {
          g_post.held_spawn_tried = true;
          delete_spawned_held_actors();
          const Vec3 spos{st.have_pos ? static_cast<f32>(st.x) : h.pos[0],
                          st.have_pos ? static_cast<f32>(st.y) : h.pos[1],
                          st.have_pos ? static_cast<f32>(st.z) : h.pos[2]};
          const f32 yaw = std::atan2(h.rot[2], h.rot[0]) * kRadToDeg;
          if (spawn_handle(std::string_view(pack), spos, yaw, g_post.held_spawn_handle))
            return false;
        }
        platform::log_printf("memfile %d load: held actor %s not found", n, pack);
        return give_up();
      }
    }
  }

  const uptr target = g_post.held_target_actor;
  if (!mapped(target, kActorPreActor + 8u))
    return give_up();
  const u32 tstate = actor_state(target);
  if (tstate >= 7u) {
    platform::log_printf("memfile %d load: held actor %s deleted before bind", n, pack);
    return give_up();
  }
  if ((tstate & ~1u) != 4u || !actor_liftable_comp(target)) {
    // Keep the Banc actor at Link while it wakes (state 6/init -> 4/5).
    actor_apply_transform(target, h.pos, h.rot);
    if (phase_frames > kHeldSpawnTimeout) {
      platform::log_printf("memfile %d load: held actor %s never became liftable (state=%u)", n, pack,
                           static_cast<unsigned>(tstate));
      return give_up();
    }
    return false;
  }

  const uptr lifter = link_lifter_comp(link);
  u32 lst = 0;
  if (lifter && rd32(lifter + kLifterState, lst) && lst != 0u) {
    drop_link_held_actor();
    if (phase_frames <= kHeldSpawnTimeout)
      return false;
  }

  if (g_post.held_settle_frames > 0) {
    g_post.held_settle_frames--;
    actor_apply_transform(target, h.pos, h.rot);
    if (g_post.held_settle_frames > 0)
      return false;
  } else if (mapped(target + kActorPos, 12)) {
    std::array<f32, 3> cur{};
    (void)read_pod(mem(), target + kActorPos, cur);
    const f32 dx = cur[0] - h.pos[0], dy = cur[1] - h.pos[1], dz = cur[2] - h.pos[2];
    if (dx * dx + dy * dy + dz * dz > 4.0f) {
      // A distant target (a grotto, an untracked pot): move it first, let LOD and physics wake.
      apply_held_actor_state(target, h);
      g_post.held_settle_frames = kHeldSettleFrames;
      return false;
    }
  }

  apply_held_actor_state(target, h);
  const bool bound = bind_held_actor(link, target);
  platform::log_printf("memfile %d load: held actor %s %#lx %s (astate=%u verb=%#x)", n, pack,
                       static_cast<unsigned long>(target), bound ? "bound" : "bind failed",
                       static_cast<unsigned>(tstate), static_cast<unsigned>(actor_cur_verb(target)));
  if (bound) {
    if (h.actor_bb && h.actor_bb.size()) {
      g_post.held_reapply_actor = target;
      g_post.held_reapply_frames = kHeldReapplyBb;
      g_post.held_reapply_slot = static_cast<i32>(slot_idx);
    }
    if ((h.flags & kHeldFCucco) && (h.cucco.flags & kCuccoFDrown))
      queue_drown_job(target, h.cucco, 0);
    g_post.held_watch_actor = target;
    g_post.held_watch_frames = kHeldWatchFrames;
    g_post.held_watch_lstate = 3u;
    if (lifter)
      (void)rd32(lifter + kLifterState, g_post.held_watch_lstate);
    g_post.held_watch_astate = tstate;
    g_post.held_watch_verb = actor_cur_verb(target);
  } else if ((h.flags & kHeldFCucco) && (h.cucco.flags & kCuccoFDrown)) {
    queue_drown_job(target, h.cucco, 0);
  }
  g_post.held_target_actor = 0;
  g_post.held_settle_frames = 0;
  memfile_restore_link_extra(st);
  return true;
}

void drop_link_held_actor() noexcept {
  const auto& env = game::active_env();
  if (!env.valid() || !env.build->lifter_drop)
    return;
  const uptr lifter = link_lifter_comp(link_actor_now());
  u32 lst = 0;
  if (lifter && rd32(lifter + kLifterState, lst) && (lst & ~1u) == 2u) {
    if (g_hooks && g_hooks->lifter_drop)
      (void)g_hooks->lifter_drop(lifter, 0, 1.0f, 0.0f);
    else
      (void)game::call_game<bool(uptr, int, f32, f32)>(env.main_base, env.build->lifter_drop, lifter, 0, 1.0f, 0.0f);
  }
}

void delete_spawned_held_actors() noexcept {
  const auto& env = game::active_env();
  if (!g_post.spawned_held_count || !env.valid() || !env.build->actor_delete)
    return;
  const uptr link = link_actor_now();
  u32 deleted = 0;
  walk_actor_tree([&](uptr actor) noexcept {
    if (actor == link)
      return;
    u64 id = 0;
    if (actor_preactor_id(actor, id))
      return;  // never a Banc actor, even at a reused address
    if (actor_state(actor) >= 7u)
      return;
    for (i32 i = 0; i < g_post.spawned_held_count; ++i) {
      auto& a = g_post.spawned_held_actors[static_cast<usize>(i)];
      if (a == actor) {
        call_request_delete(actor);
        a = 0;
        deleted++;
        break;
      }
    }
  });
  g_post.spawned_held_count = 0;
  if (deleted)
    platform::log_printf("memfiles: cleaned up %u previously spawned held actor(s)", static_cast<unsigned>(deleted));
}

}  // namespace gz::features
