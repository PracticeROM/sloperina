#pragma once

#include <array>
#include <cstring>
#include <string_view>

#include "core/string.hpp"
#include "core/types.hpp"
#include "features/saves/memfile.hpp"
#include "features/saves/memfile_actors.hpp"
#include "game/cucco.hpp"
#include "game/env.hpp"
#include "game/offsets.hpp"
#include "platform/memory.hpp"

// What the files of the memfile actor code share: the game's layout, guest memory access, and each
// file's helpers the others call. memfile.hpp declares what the rest of the memfile code calls.
//   memfile_actor_helpers.cpp  game state and calls (hookable for host tests), reading an actor
//   memfile_blackboard.cpp     blackboards
//   memfile_actors.cpp         the scene's actors, the jobs that follow a load
//   memfile_cucco.cpp          Cuccos: their drowning and fade
//   memfile_held.cpp           the actor Link holds
namespace gz::features::memfile_detail {

using game::is_cucco_name;
using platform::MemPerm;

inline constexpr usize kBbTablesN = 5;
inline constexpr usize kBbStructLen = 0x5A0u;

// Actor manager tree & actor fields (same in 1.0.0 and 1.1.1).
inline constexpr u32 kAmgrTreeRoot = 0x38u;
inline constexpr u32 kAnodeLeft = 0x00u;
inline constexpr u32 kAnodeRight = 0x08u;
inline constexpr u32 kAentryNode = 0x08u;
inline constexpr u32 kAentryActor = 0x28u;
inline constexpr u32 kAentryNext = 0x38u;
inline constexpr u32 kAentrySize = 0x40u;
inline constexpr u32 kActorState = 0x2Cu;
inline constexpr u32 kActorComponents = game::off::kActorComponents;
inline constexpr u32 kActorPos = game::off::kActorPos;
inline constexpr u32 kActorRot = game::off::kActorRot;
inline constexpr u32 kActorPreActor = 0x3D8u;
inline constexpr u32 kActorHomePos = game::off::kActorHomePos;
inline constexpr u32 kCompPhysics = 0x50u;
inline constexpr u32 kCompPlayer = game::off::kCompPlayer;
inline constexpr u32 kBsaCurVerb = 0x54u;
inline constexpr u32 kBsaActionSlots = 0x1C0u;
inline constexpr u32 kBsaSlotFlags = 0x7Cu;
inline constexpr u32 kModelAlpha = 0x80u;
inline constexpr i32 kTreeMaxDepth = 64;
inline constexpr i32 kTreeMaxVisits = 4096;
inline constexpr uptr kMainVtableMax = 0x6000000u;

// --- guest memory --------------------------------------------------------------------------------

inline platform::IMemory& mem() noexcept { return *game::active_env().mem; }
inline uptr main_base() noexcept { return game::active_env().main_base; }
inline const game::BuildOffsets& build() noexcept { return *game::active_env().build; }

inline bool mapped(uptr a, usize n, bool write = false) noexcept {
  return a >= 0x1000u && mem().is_mapped(a, n, write ? MemPerm::ReadWrite : MemPerm::Read);
}
// The pointer at `a` (8-aligned and readable), else 0.
inline uptr ptr(uptr a) noexcept {
  if ((a & 7u) || !mapped(a, 8))
    return 0;
  return mem().read_ptr(a).value_or(0);
}
inline bool rd32(uptr a, u32& out) noexcept {
  if ((a & 3u) || !mapped(a, 4))
    return false;
  auto v = mem().read<u32>(a);
  if (!v)
    return false;
  out = *v;
  return true;
}
template <typename T>
T rd(uptr a) noexcept {
  return mem().read<T>(a).value_or(T{});
}
template <typename T>
void wr(uptr a, const T& v) noexcept {
  (void)mem().write<T>(a, v);
}
inline bool aligned_ok(uptr p) noexcept { return p && !(p & 7u); }

inline bool bytes_equal_guest(uptr a, const void* b, usize n) noexcept {
  std::array<u8, 96> buf{};
  if (n > buf.size() || !mem().read_bytes(a, {buf.data(), n}))
    return false;
  return std::memcmp(buf.data(), b, n) == 0;
}

// --- memfile_actor_helpers.cpp -------------------------------------------------------------------

extern constinit const MemfileActorHooks* g_hooks;

uptr link_actor_now() noexcept;
bool map_loading() noexcept;
bool game_paused() noexcept;
void call_request_delete(uptr actor) noexcept;

u32 fnv1a_str(std::string_view s) noexcept;
bool actor_preactor_id(uptr actor, u64& id_out) noexcept;
// The actor's name ([actor+0x20], readable for 16 bytes), or false.
bool actor_name(uptr actor, FixedString<65>& out) noexcept;
u32 actor_state(uptr actor) noexcept;
// Addresses of the life component's current and maximum values (both param objects carry a vtable
// of main's).
bool actor_life_ptrs(uptr actor, uptr& cur_out, uptr& max_out, bool write) noexcept;
uptr actor_comp(uptr actor, u32 off) noexcept;
bool read_home_pos(uptr actor, std::array<f32, 3>& out) noexcept;
bool write_home_pos(uptr actor, const std::array<f32, 3>& in) noexcept;
uptr actor_bsa_comp(uptr actor) noexcept;
// Sends a 0x60-byte BSAComponent::setActionVerb request (FINDINGS 9.22). 0 on success (3 = slot busy).
int bsa_request_verb(uptr bsa, u32 verb, u32 slot, u16 flags) noexcept;
uptr actor_model_comp(uptr actor, bool write) noexcept;
f32 actor_model_alpha(uptr actor) noexcept;
u32 actor_cur_verb(uptr actor) noexcept;
void actor_apply_transform(uptr actor, const std::array<f32, 3>& pos, const std::array<f32, 9>& rot) noexcept;
uptr actor_mgr() noexcept;

// In-order walk of ActorMgr's tree; each node's entry (node - 0x08) and its duplicate chain
// (entry + 0x38) hold an actor at entry + 0x28.
template <typename Fn>
void walk_actor_tree(Fn&& fn) noexcept {
  const uptr mgr = actor_mgr();
  if (!mgr)
    return;
  std::array<uptr, kTreeMaxDepth> stack{};
  i32 depth = 0, visits = 0;
  uptr node = ptr(mgr + kAmgrTreeRoot);
  while ((node || depth) && visits < kTreeMaxVisits) {
    while (node && depth < kTreeMaxDepth) {
      if ((node & 7u) || !mapped(node, 16))
        return;
      stack[static_cast<usize>(depth++)] = node;
      node = ptr(node + kAnodeLeft);
    }
    if (node)
      return;
    node = stack[static_cast<usize>(--depth)];
    for (uptr entry = node - kAentryNode; entry && visits < kTreeMaxVisits; entry = ptr(entry + kAentryNext)) {
      visits++;
      if ((entry & 7u) || !mapped(entry, kAentrySize))
        break;
      const uptr actor = ptr(entry + kAentryActor);
      if (aligned_ok(actor) && mapped(actor, kActorPreActor + 8u))
        fn(actor);
    }
    node = ptr(node + kAnodeRight);
  }
}

// --- memfile_blackboard.cpp ----------------------------------------------------------------------

uptr actor_ai_blackboard(uptr actor) noexcept;
// Actor Blackboard [[comps + 0x00] + 0x10]: used by BSA-only actors such as Cuccos.
uptr actor_own_blackboard(uptr actor) noexcept;
uptr actor_blackboard(uptr actor) noexcept;
bool bb_read_s32(uptr bb, const char* name, i32& out) noexcept;
bool bb_write_s32(uptr bb, const char* name, i32 val) noexcept;
bool bb_read_bool(uptr bb, const char* name, u8& out) noexcept;
bool bb_write_bool(uptr bb, const char* name, u8 val) noexcept;

// --- memfile_cucco.cpp ---------------------------------------------------------------------------

// A Cucco's home, drowning, fade and water contact into `out`; false when there is nothing to keep.
bool capture_cucco_state(uptr actor, u64 instance_id, u32 name_hash, MemfileCucco& out) noexcept;
// Puts a scene Cucco's saved state back (its drowning as a job), and watches it when it is near Link.
void restore_scene_cucco(const MemfileSlot& st, uptr actor, u64 id, u32 nhash) noexcept;
// The held Cucco's saved state, except its drowning: that is queued once it is bound.
void apply_held_cucco_state(uptr target, const MemfileHeld& h) noexcept;
// Takes the Cucco back into its saved drowning stage over the next frames.
void queue_drown_job(uptr actor, const MemfileCucco& c, i32 delay) noexcept;
void clear_cucco_jobs() noexcept;
void step_drown_jobs() noexcept;
void step_cucco_watches() noexcept;

// --- memfile_held.cpp ----------------------------------------------------------------------------

void clear_held_jobs() noexcept;
void forget_spawned_held_actors() noexcept;
// Writes the held actor's blackboard again for a few frames after the bind.
void step_held_bb_reapply() noexcept;
void step_held_watch(uptr link) noexcept;

}  // namespace gz::features::memfile_detail
