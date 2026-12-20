#include <algorithm>
#include <array>
#include <cstring>
#include <span>
#include <string_view>

#include "features/saves/memfile_actors_internal.hpp"
#include "platform/log.hpp"

namespace gz::features {

namespace memfile_detail {

namespace {


bool starts_with(std::string_view s, std::string_view prefix) noexcept { return s.starts_with(prefix); }

constexpr f32 kActorDeadRadius = 30.0f;
constexpr u32 kSeenIdsMax = 1024u;

i32 actor_track_priority(std::string_view name, bool has_life, u32 state) noexcept {
  if (starts_with(name, "Enemy_") || starts_with(name, "Npc_"))
    return 2;
  if (starts_with(name, "Animal_") || starts_with(name, "Horse") || starts_with(name, "Epona") ||
      starts_with(name, "Cucco"))
    return 1;
  if ((starts_with(name, "Obj_") || starts_with(name, "DgnObj_") || starts_with(name, "Gimmick_")) &&
      (has_life || state >= 7u))
    return 1;
  return 0;
}

// The player camera's actor: the camera holder's followed actor when it has a valid camera
// component, else Link.
uptr camera_actor() noexcept {
  const auto& env = game::active_env();
  if (!env.valid())
    return 0;
  const auto camera_ok = [&](uptr actor) noexcept -> bool {
    if (!aligned_ok(actor) || !mapped(actor + kActorComponents, 8))
      return false;
    const uptr comps = ptr(actor + kActorComponents);
    if (!aligned_ok(comps) || !mapped(comps + game::off::kPlayerCameraComponent, 8))
      return false;
    const uptr camera_c = ptr(comps + game::off::kPlayerCameraComponent);
    const usize state_span = game::off::kPlayerCameraState + 0x914u;
    const usize need = state_span > 0x2F0u ? state_span : 0x2F0u;
    if (!aligned_ok(camera_c) || !mapped(camera_c, need, true))
      return false;
    const uptr vt = ptr(camera_c);
    return vt >= env.main_base && vt - env.main_base < kMainVtableMax;
  };
  if (env.build->player_camera_holder) {
    const uptr slot_p = ptr(env.main_base + env.build->player_camera_holder);
    const uptr holder = slot_p && mapped(slot_p, 8) ? ptr(slot_p) : 0;
    const uptr holder_actor = holder ? memfile_handle_actor(mem(), holder + 0x38u) : 0;
    if (camera_ok(holder_actor))
      return holder_actor;
  }
  const uptr link = link_actor_now();
  return camera_ok(link) ? link : 0;
}

// Capture: every tracked actor once; IDs seen twice are poisoned.
struct CaptureCtx {
  MemfileSlot* st = nullptr;
  std::span<MemfileActor> actors{};
  std::span<MemfileCucco> cuccos{};
  std::span<u8> bb_pool{};
  u32 actor_count = 0;
  u32 cucco_count = 0;
  u32 bb_at = 0;
  uptr link = 0, cam_actor = 0;
  std::array<u8, kMemfileActorsMax> prio{};
  std::array<u64, kSeenIdsMax> seen_id{};
  std::array<u8, kSeenIdsMax> seen_dup{};
  u32 seen_count = 0, dup_count = 0;
};

constinit CaptureCtx g_cap{};

bool mark_id_unique(CaptureCtx& c, u64 id) noexcept {
  for (u32 i = 0; i < c.seen_count; ++i) {
    if (c.seen_id[i] != id)
      continue;
    if (!c.seen_dup[i]) {
      c.seen_dup[i] = 1;
      c.dup_count++;
      // Drop an entry already captured with this colliding ID.
      for (u32 k = 0; k < c.actor_count; ++k) {
        if (c.actors[k].instance_id == id) {
          const u32 last = --c.actor_count;
          c.actors[k] = c.actors[last];
          c.prio[k] = c.prio[last];
          break;
        }
      }
    }
    return false;
  }
  if (c.seen_count < kSeenIdsMax) {
    c.seen_id[c.seen_count] = id;
    c.seen_dup[c.seen_count] = 0;
    c.seen_count++;
  }
  return true;
}

void capture_actor_cb(CaptureCtx& c, uptr actor) noexcept {
  if (actor == c.link || actor == c.cam_actor)
    return;
  u64 id = 0;
  if (!actor_preactor_id(actor, id) || !mark_id_unique(c, id))
    return;
  FixedString<65> name{};
  if (!actor_name(actor, name))
    return;
  const u32 state = actor_state(actor);
  uptr cur_hp = 0, max_hp = 0;
  const bool has_life = actor_life_ptrs(actor, cur_hp, max_hp, false);
  const i32 prio = actor_track_priority(name.view(), has_life, state);
  if (!prio)
    return;

  u32 dst_idx = c.actor_count;
  if (dst_idx >= kMemfileActorsMax) {
    c.st->actors_truncated = true;
    if (prio < 2)
      return;
    u32 victim = kMemfileActorsMax;
    for (u32 i = 0; i < kMemfileActorsMax; ++i) {
      if (c.prio[i] < 2) {
        victim = i;
        break;
      }
    }
    if (victim >= kMemfileActorsMax)
      return;
    dst_idx = victim;
  } else {
    c.actor_count++;
  }

  MemfileActor& e = c.actors[dst_idx];
  e = MemfileActor{};
  e.instance_id = id;
  e.name_hash = fnv1a_str(name.view());
  (void)read_pod(mem(), actor + kActorPos, e.pos);
  (void)read_pod(mem(), actor + kActorRot, e.rot);
  e.state = static_cast<u8>(std::min(state, 255u));
  e.flags = static_cast<u8>((has_life ? kActorFLife : 0) | (state >= 7u ? kActorFDead : 0) |
                            (starts_with(name.view(), "Enemy_") ? kActorFEnemy : 0));
  if (has_life) {
    e.life = rd<i32>(cur_hp);
    e.max_life = rd<i32>(max_hp);
  }
  if (state < 7u && !c.bb_pool.empty()) {
    const uptr bb = actor_blackboard(actor);
    u32 got = 0;
    if (bb && c.bb_at < kMemfileBbPoolMax && capture_bb_blob(bb, c.bb_pool.subspan(c.bb_at), got)) {
      e.bb_off = c.bb_at;
      e.bb_len = got;
      c.bb_at += got;
      e.flags |= kActorFBb;
    }
  }
  if (state < 7u && is_cucco_name(name.view()) && c.cucco_count < kMemfileCuccosMax) {
    MemfileCucco cs{};
    if (capture_cucco_state(actor, id, e.name_hash, cs))
      c.cuccos[c.cucco_count++] = cs;
  }
  c.prio[dst_idx] = static_cast<u8>(prio);
}

bool transform_differs(uptr actor, const std::array<f32, 3>& pos, const std::array<f32, 9>& rot) noexcept {
  std::array<f32, 3> cp{};
  std::array<f32, 9> cr{};
  (void)read_pod(mem(), actor + kActorPos, cp);
  (void)read_pod(mem(), actor + kActorRot, cr);
  for (usize i = 0; i < 3; ++i) {
    const f32 d = cp[i] - pos[i];
    if (d > 0.01f || d < -0.01f)
      return true;
  }
  for (usize i = 0; i < 9; ++i) {
    const f32 d = cr[i] - rot[i];
    if (d > 0.001f || d < -0.001f)
      return true;
  }
  return false;
}

bool restore_actor_bb(const MemfileSlot& st, const MemfileActor& e, uptr actor) noexcept {
  if (!(e.flags & kActorFBb) || !st.actor_bb || e.bb_len < kBbTablesN * sizeof(u16) ||
      e.bb_off > st.actor_bb.size() || e.bb_len > st.actor_bb.size() - e.bb_off)
    return false;
  return restore_bb_blob(actor_blackboard(actor), {st.actor_bb.data() + e.bb_off, e.bb_len});
}

struct RestoreTotals {
  u32 moved = 0, hp = 0, bb = 0, dead = 0, missing = 0;
};

constinit RestoreTotals g_rest_tot{};
constinit std::array<u8, kMemfileActorsMax> g_actor_bb_done{};

void restore_actor_cb(const MemfileSlot& st, uptr actor, uptr link, uptr cam_actor,
                      std::array<u8, kMemfileActorsMax>& used, RestoreTotals& t) noexcept {
  if (actor == link || actor == cam_actor)
    return;
  u64 id = 0;
  if (!actor_preactor_id(actor, id))
    return;
  FixedString<65> name{};
  if (!actor_name(actor, name))
    return;
  const u32 state = actor_state(actor);
  const u32 nhash = fnv1a_str(name.view());
  const auto* saved = st.actors ? st.actors.as<MemfileActor>() : nullptr;

  i32 match_idx = -1;
  for (u32 i = 0; saved && i < st.actor_count; ++i) {
    if (saved[i].instance_id == id && (!saved[i].name_hash || saved[i].name_hash == nhash)) {
      match_idx = static_cast<i32>(i);
      break;
    }
  }

  if (match_idx >= 0) {
    if (used[static_cast<usize>(match_idx)])
      return;  // one live actor per saved entry
    uptr cur_hp = 0, max_hp = 0;
    const bool has_life = actor_life_ptrs(actor, cur_hp, max_hp, false);
    if (!actor_track_priority(name.view(), has_life, state))
      return;
    used[static_cast<usize>(match_idx)] = 1;
    const MemfileActor& match = saved[match_idx];
    if (match.flags & kActorFDead) {
      if (state < 7u && build().actor_delete) {
        call_request_delete(actor);
        t.dead++;
      }
      return;
    }
    if (state >= 7u)
      return;
    if (transform_differs(actor, match.pos, match.rot)) {
      actor_apply_transform(actor, match.pos, match.rot);
      t.moved++;
    }
    if ((match.flags & kActorFLife) && actor_life_ptrs(actor, cur_hp, max_hp, true)) {
      i32 want = std::max(match.life, 0);
      const i32 top = rd<i32>(max_hp);
      if (top > 0 && want > top)
        want = top;
      if (rd<i32>(cur_hp) != want) {
        wr<i32>(cur_hp, want);
        t.hp++;
      }
    }
    if (!g_actor_bb_done[static_cast<usize>(match_idx)] && restore_actor_bb(st, match, actor)) {
      g_actor_bb_done[static_cast<usize>(match_idx)] = 1;
      t.bb++;
    }
    if (is_cucco_name(name.view()))
      restore_scene_cucco(st, actor, id, nhash);
    return;
  }

  // Not saved: a nearby running enemy wasn't there at save time (dead then), unless the list was cut.
  if (st.actors_truncated || !st.have_pos || !build().actor_delete)
    return;
  if (state < 4u || state > 6u || !starts_with(name.view(), "Enemy_"))
    return;
  std::array<f32, 3> pos{};
  (void)read_pod(mem(), actor + kActorPos, pos);
  const f32 dx = pos[0] - static_cast<f32>(st.x), dy = pos[1] - static_cast<f32>(st.y),
            dz = pos[2] - static_cast<f32>(st.z);
  if (dx * dx + dy * dy + dz * dz <= kActorDeadRadius * kActorDeadRadius) {
    call_request_delete(actor);
    t.missing++;
  }
}

}  // namespace

}  // namespace memfile_detail

using namespace memfile_detail;

// --- scene actors --------------------------------------------------------------------------------

// The capture's three arrays come from the game scratch, each 16-aligned: all must fit, or a save in a
// scene with cuccos would index an empty span.
static_assert(kMemfileBbPoolMax + 15 + sizeof(MemfileActor) * kMemfileActorsMax + 15 +
                  sizeof(MemfileCucco) * kMemfileCuccosMax <=
              kGameScratchBytes);

bool capture_actors(MemfileSlot& slot, MemfilePool& pool) noexcept {
  if (!game::active_env().valid() || !actor_mgr())
    return true;
  auto scratch = game_scratch();
  g_cap.st = &slot;
  g_cap.actor_count = g_cap.cucco_count = g_cap.bb_at = 0;
  g_cap.seen_count = g_cap.dup_count = 0;
  g_cap.bb_pool = scratch.array<u8>(kMemfileBbPoolMax);
  g_cap.actors = scratch.array<MemfileActor>(kMemfileActorsMax);
  g_cap.cuccos = scratch.array<MemfileCucco>(kMemfileCuccosMax);
  g_cap.link = link_actor_now();
  g_cap.cam_actor = camera_actor();
  walk_actor_tree([](uptr actor) noexcept { capture_actor_cb(g_cap, actor); });
  if (g_cap.dup_count)
    platform::log_printf("memfiles: skipped %u colliding actor ID(s) during capture",
                         static_cast<unsigned>(g_cap.dup_count));
  const u32 bb_used = g_cap.bb_at;
  if (g_cap.actor_count) {
    slot.actors = MemfileBuf::alloc_array<MemfileActor>(pool, g_cap.actor_count);
    if (!slot.actors) {
      platform::log_printf("memfile save: out of pool memory for %u actors (%u bytes, %u KiB free)",
                           static_cast<unsigned>(g_cap.actor_count),
                           static_cast<unsigned>(g_cap.actor_count * sizeof(MemfileActor)),
                           static_cast<unsigned>(pool.free_bytes() >> 10));
      slot.actor_count = 0;
      return false;
    }
    std::memcpy(slot.actors.data(), g_cap.actors.data(), g_cap.actor_count * sizeof(MemfileActor));
    slot.actor_count = g_cap.actor_count;
  }
  if (bb_used) {
    slot.actor_bb = MemfileBuf::alloc(pool, bb_used);
    if (!slot.actor_bb) {
      platform::log_printf("memfile save: out of pool memory for actor blackboard (%u bytes, %u KiB free)",
                           static_cast<unsigned>(bb_used), static_cast<unsigned>(pool.free_bytes() >> 10));
      return false;
    }
    std::memcpy(slot.actor_bb.data(), g_cap.bb_pool.data(), bb_used);
  }
  if (g_cap.cucco_count) {
    slot.cuccos = MemfileBuf::alloc_array<MemfileCucco>(pool, g_cap.cucco_count);
    if (!slot.cuccos) {
      platform::log_printf("memfile save: out of pool memory for %u cuccos (%u bytes, %u KiB free)",
                           static_cast<unsigned>(g_cap.cucco_count),
                           static_cast<unsigned>(g_cap.cucco_count * sizeof(MemfileCucco)),
                           static_cast<unsigned>(pool.free_bytes() >> 10));
      return false;
    }
    std::memcpy(slot.cuccos.data(), g_cap.cuccos.data(), g_cap.cucco_count * sizeof(MemfileCucco));
    slot.cucco_count = g_cap.cucco_count;
  }
  slot.have_actors = true;
  return true;
}

void restore_actors_pass(const MemfileSlot& slot, usize slot_idx, bool first, bool last) noexcept {
  if (!slot.have_actors || !game::active_env().valid())
    return;
  if (first) {
    g_rest_tot = RestoreTotals{};
    g_actor_bb_done = {};
  }
  const uptr cam_actor = camera_actor();
  const uptr link = link_actor_now();
  std::array<u8, kMemfileActorsMax> used{};
  RestoreTotals t{};
  walk_actor_tree([&](uptr actor) noexcept { restore_actor_cb(slot, actor, link, cam_actor, used, t); });
  g_rest_tot.moved += t.moved;
  g_rest_tot.hp += t.hp;
  g_rest_tot.bb += t.bb;
  g_rest_tot.dead += t.dead;
  g_rest_tot.missing += t.missing;
  if (last) {
    platform::log_printf(
        "memfile %d load: actors restored (%u moved, %u hp, %u bb, %u dead, %u missing enemies removed)",
        static_cast<int>(slot_idx + 1), static_cast<unsigned>(g_rest_tot.moved), static_cast<unsigned>(g_rest_tot.hp),
        static_cast<unsigned>(g_rest_tot.bb), static_cast<unsigned>(g_rest_tot.dead),
        static_cast<unsigned>(g_rest_tot.missing));
  }
}

// --- the jobs that follow a load -----------------------------------------------------------------

void clear_post_load_jobs() noexcept {
  clear_cucco_jobs();
  clear_held_jobs();
}

void step_post_load_jobs() noexcept {
  if (!game::active_env().valid())
    return;
  const uptr link = link_actor_now();
  if (map_loading() || !link) {
    clear_post_load_jobs();
    forget_spawned_held_actors();
    return;
  }
  if (game_paused())
    return;
  step_held_bb_reapply();
  step_drown_jobs();
  step_held_watch(link);
  step_cucco_watches();
}

}  // namespace gz::features
