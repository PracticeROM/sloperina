#include "features/saves/memfile_actors.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <string_view>

#include "core/binary.hpp"
#include "features/saves/memfile_actors_internal.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"

namespace gz::features {

namespace memfile_detail {

namespace {

constexpr u32 kActorName = 0x20u;
constexpr u32 kActorForcePos = 0x358u;
constexpr u32 kActorFlags = 0x4A8u;
constexpr u32 kActorHomeFlags = 0x519u;
constexpr u32 kPreActorInstanceId = 0x88u;
constexpr u32 kCompBsa = 0x188u;
constexpr u32 kCompModel = 0x260u;
constexpr u32 kCompLife = 0x2B8u;
constexpr u32 kLifeCur = 0x1C10u;
constexpr u32 kLifeMax = 0x1C18u;
constexpr u32 kParamVal = 0x08u;

// The NUL-ended name at `a` (up to 64 characters).
FixedString<65> guest_cstr(uptr a) noexcept {
  return game::read_guest_cstr<65>(mem(), a).value_or(FixedString<65>{});
}

bool call_force_set_pos(uptr phys, const f32* pos, const f32* rot) noexcept {
  if (g_hooks && g_hooks->force_set_pos)
    return g_hooks->force_set_pos(phys, pos, rot, true);
  return game::call_game<bool(uptr, const f32*, const f32*, bool)>(main_base(), build().actor_force_set_pos,
                                                                   phys, pos, rot, true);
}

int call_bsa_set_verb(uptr bsa, const void* req) noexcept {
  if (g_hooks && g_hooks->bsa_set_verb)
    return g_hooks->bsa_set_verb(bsa, req, true);
  return game::call_game<int(uptr, const void*, bool)>(main_base(), build().bsa_set_action_verb, bsa, req, true);
}

bool finite_vec3(const std::array<f32, 3>& v) noexcept {
  return std::ranges::all_of(v, [](f32 x) { return x > -100000.0f && x < 100000.0f; });
}

bool finite_mat33(const std::array<f32, 9>& m) noexcept {
  return std::ranges::all_of(m, [](f32 x) { return x > -10.0f && x < 10.0f; });
}

uptr actor_physics_comp(uptr actor) noexcept {
  const uptr phys = actor_comp(actor, kCompPhysics);
  return phys && mapped(phys, 0x40u) ? phys : 0;
}

uptr actor_home_pos_addr(uptr actor, bool write) noexcept {
  if (!mapped(actor + kActorHomePos, 12, write) || !mapped(actor + kActorHomeFlags, 1))
    return 0;
  uptr at = actor + kActorHomePos;
  if (rd<u8>(actor + kActorHomeFlags) & 2u) {
    const uptr phys = actor_physics_comp(actor);
    const uptr a = phys && mapped(phys + 0x20u, 8) ? ptr(phys + 0x20u) : 0;
    const uptr b = aligned_ok(a) && mapped(a + 0x180u, 8) ? ptr(a + 0x180u) : 0;
    if (aligned_ok(b) && mapped(b + 0x10u, 12, write))
      at = b + 0x10u;
  }
  return at;
}

}  // namespace

constinit const MemfileActorHooks* g_hooks = nullptr;

// --- game state & calls (hookable for host tests) ------------------------------------------------

uptr link_actor_now() noexcept { return (g_hooks && g_hooks->link_actor) ? g_hooks->link_actor() : game::link_actor(); }

bool map_loading() noexcept {
  if (g_hooks && g_hooks->map_loading)
    return g_hooks->map_loading();
  auto gd = game::active_gamedata();
  return gd ? gd->get_bool(game::field::kIsLoadingBanc.hash).value_or(false) : false;
}

bool game_paused() noexcept {
  if (g_hooks && g_hooks->game_paused)
    return g_hooks->game_paused();
  auto gd = game::active_gamedata();
  return gd ? gd->game_paused() : false;
}

void call_request_delete(uptr actor) noexcept {
  if (g_hooks && g_hooks->request_delete)
    g_hooks->request_delete(actor, 0);
  else
    game::call_game<void(uptr, u32)>(main_base(), build().actor_delete, actor, 0u);
}

// --- actor helpers -------------------------------------------------------------------------------

u32 fnv1a_str(std::string_view s) noexcept {
  u32 h = 2166136261u;
  for (usize i = 0; i < 64 && i < s.size() && s[i]; ++i)
    h = (h ^ static_cast<u8>(s[i])) * 16777619u;
  return h;
}

bool actor_preactor_id(uptr actor, u64& id_out) noexcept {
  if (!mapped(actor + kActorPreActor, 8))
    return false;
  const uptr pre = ptr(actor + kActorPreActor);
  if (!aligned_ok(pre) || !mapped(pre + kPreActorInstanceId, 8))
    return false;
  const u64 id = rd<u64>(pre + kPreActorInstanceId);
  if (!id || id == ~u64{0} || id == 0xFFFFFFFFull)
    return false;
  id_out = id;
  return true;
}

// The actor's name ([actor+0x20], readable for 16 bytes), or false.
bool actor_name(uptr actor, FixedString<65>& out) noexcept {
  const uptr name_p = ptr(actor + kActorName);
  if (!name_p || !mapped(name_p, 16))
    return false;
  out = guest_cstr(name_p);
  return true;
}

u32 actor_state(uptr actor) noexcept { return rd<u32>(actor + kActorState); }

// Addresses of the life component's current and maximum values (both param objects carry a vtable
// of main's).
bool actor_life_ptrs(uptr actor, uptr& cur_out, uptr& max_out, bool write) noexcept {
  if (!mapped(actor + kActorComponents, 8))
    return false;
  const uptr comps = ptr(actor + kActorComponents);
  if (!aligned_ok(comps) || !mapped(comps + kCompLife, 8))
    return false;
  const uptr life = ptr(comps + kCompLife);
  if (!aligned_ok(life) || !mapped(life, kLifeMax + 8u))
    return false;
  const uptr cur = ptr(life + kLifeCur);
  const uptr top = ptr(life + kLifeMax);
  if (!aligned_ok(cur) || !aligned_ok(top) || !mapped(cur, kParamVal + 4u, write) || !mapped(top, kParamVal + 4u))
    return false;
  const uptr vt_cur = ptr(cur), vt_top = ptr(top);
  const uptr mb = main_base();
  if (vt_cur < mb || vt_cur - mb >= kMainVtableMax || vt_top < mb || vt_top - mb >= kMainVtableMax)
    return false;
  cur_out = cur + kParamVal;
  max_out = top + kParamVal;
  return true;
}

uptr actor_comp(uptr actor, u32 off) noexcept {
  if (!actor || !mapped(actor + kActorComponents, 8))
    return 0;
  const uptr comps = ptr(actor + kActorComponents);
  if (!aligned_ok(comps) || !mapped(comps + off, 8))
    return 0;
  const uptr c = ptr(comps + off);
  return aligned_ok(c) ? c : 0;
}

bool read_home_pos(uptr actor, std::array<f32, 3>& out) noexcept {
  const uptr at = actor_home_pos_addr(actor, false);
  if (!at || !read_pod(mem(), at, out))
    return false;
  return finite_vec3(out);
}

bool write_home_pos(uptr actor, const std::array<f32, 3>& in) noexcept {
  if (!finite_vec3(in))
    return false;
  const uptr at = actor_home_pos_addr(actor, true);
  return at && write_pod(mem(), at, in);
}

uptr actor_bsa_comp(uptr actor) noexcept {
  const uptr bsa = actor_comp(actor, kCompBsa);
  return bsa && mapped(bsa, 0x200u) ? bsa : 0;
}

// Sends a 0x60-byte BSAComponent::setActionVerb request (FINDINGS 9.22). 0 on success (3 = slot busy).
int bsa_request_verb(uptr bsa, u32 verb, u32 slot, u16 flags) noexcept {
  if (!bsa || !game::active_env().valid() || !build().bsa_set_action_verb)
    return -1;
  // Clear slot->flags bit 1 ("already requested this frame") so a late request isn't dropped.
  if (slot <= 4u && mapped(bsa + kBsaActionSlots + static_cast<usize>(slot) * 8u, 8)) {
    const uptr slot_obj = ptr(bsa + kBsaActionSlots + static_cast<usize>(slot) * 8u);
    if (aligned_ok(slot_obj) && mapped(slot_obj + kBsaSlotFlags, 1, true))
      wr<u8>(slot_obj + kBsaSlotFlags, static_cast<u8>(rd<u8>(slot_obj + kBsaSlotFlags) & ~2u));
  }
  alignas(8) std::array<u8, 0x60> req{};
  const auto put32 = [&](usize off, u32 v) noexcept { store_le(req.data() + off, v); };
  put32(0x00, 0x7FC00000u);
  put32(0x0C, 0x7FC00000u);
  put32(0x18, 0x7FC00000u);
  put32(0x24, 4u);
  put32(0x28, 0x11Au);
  put32(0x2C, 0x7FC00000u);
  put32(0x30, 0x7FC00000u);
  put32(0x34, 0x10u);
  put32(0x48, slot);
  put32(0x4C, verb);
  store_le(req.data() + 0x50, flags);
  return call_bsa_set_verb(bsa, req.data());
}

uptr actor_model_comp(uptr actor, bool write) noexcept {
  const uptr model = actor_comp(actor, kCompModel);
  return model && mapped(model, 0x140u, write) ? model : 0;
}

f32 actor_model_alpha(uptr actor) noexcept {
  const uptr model = actor_model_comp(actor, false);
  return model ? rd<f32>(model + kModelAlpha) : 1.0f;
}

u32 actor_cur_verb(uptr actor) noexcept {
  const uptr bsa = actor_bsa_comp(actor);
  u32 v = 0;
  return bsa && rd32(bsa + kBsaCurVerb, v) ? v : 0u;
}

void actor_apply_transform(uptr actor, const std::array<f32, 3>& pos, const std::array<f32, 9>& rot) noexcept {
  if (!finite_vec3(pos))
    return;
  const bool ok_rot = finite_mat33(rot);
  bool phys_ok = false;
  const uptr phys = actor_physics_comp(actor);
  if (phys && build().actor_force_set_pos) {
    std::array<f32, 9> nan_rot{};
    nan_rot.fill(std::bit_cast<f32>(0x7FC00000u));
    phys_ok = call_force_set_pos(phys, pos.data(), ok_rot ? rot.data() : nan_rot.data());
  }
  if (!phys_ok) {
    if (mapped(actor + kActorForcePos, 12, true))
      (void)write_pod(mem(), actor + kActorForcePos, pos);
    if (mapped(actor + kActorFlags, 4, true))
      wr<u32>(actor + kActorFlags, rd<u32>(actor + kActorFlags) & ~0x8000u);
  }
  // forceSetPosAndRot only writes the physics body: LOD-paused distant actors would stay at their
  // old position, so the actor's own position and rotation are written too.
  if (mapped(actor + kActorPos, 12, true))
    (void)write_pod(mem(), actor + kActorPos, pos);
  if (ok_rot && mapped(actor + kActorRot, 36, true))
    (void)write_pod(mem(), actor + kActorRot, rot);
}

uptr actor_mgr() noexcept {
  const auto& env = game::active_env();
  if (!env.valid() || !env.build->actor_mgr_ptr)
    return 0;
  const uptr mgr = ptr(env.main_base + env.build->actor_mgr_ptr);
  return aligned_ok(mgr) && mapped(mgr + kAmgrTreeRoot, 8) ? mgr : 0;
}

}  // namespace memfile_detail

using namespace memfile_detail;

void memfile_set_actor_hooks(const MemfileActorHooks* hooks) noexcept { g_hooks = hooks; }

}  // namespace gz::features
