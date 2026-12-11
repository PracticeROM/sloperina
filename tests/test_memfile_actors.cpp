// Host tests for the memfile actor engine: scene actors, the held actor and Cucco drown/fade state.
// Guest memory is host memory here: each test registers the host buffers it builds as mapped
// regions, so the actor tree and its components are laid out exactly as the game lays them out.
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

#include "features/saves/memfile.hpp"
#include "features/saves/memfile_actors.hpp"
#include "game/builds.hpp"
#include "game/env.hpp"
#include "platform/memory.hpp"

using namespace gz;
using namespace gz::features;

namespace {

class HostMemory final : public platform::IMemory {
 public:
  void add(const void* p, usize n, bool write = true) { regions_.push_back({reinterpret_cast<uptr>(p), n, write}); }
  void clear() { regions_.clear(); }
  void begin_frame() noexcept override {}
  bool is_mapped(uptr addr, usize size, platform::MemPerms perm) noexcept override {
    const bool want_w = (perm.raw() & static_cast<u32>(platform::MemPerm::Write)) != 0;
    return find(addr, size, want_w);
  }
  Result<void, platform::MemError> read_bytes(uptr addr, std::span<u8> out) noexcept override {
    if (!find(addr, out.size(), false))
      return Err(platform::MemError::Unmapped);
    std::memcpy(out.data(), reinterpret_cast<const void*>(addr), out.size());
    return {};
  }
  Result<void, platform::MemError> write_bytes(uptr addr, std::span<const u8> in) noexcept override {
    if (!find(addr, in.size(), true))
      return Err(platform::MemError::Unmapped);
    std::memcpy(reinterpret_cast<void*>(addr), in.data(), in.size());
    return {};
  }

 private:
  struct Region {
    uptr base;
    usize size;
    bool write;
  };
  bool find(uptr addr, usize size, bool write) const noexcept {
    if (addr < 0x1000u || addr + size < addr)
      return false;
    for (const auto& r : regions_)
      if (addr >= r.base && addr + size <= r.base + r.size && (!write || r.write))
        return true;
    return false;
  }
  std::vector<Region> regions_;
};

// Same offsets as the code under test (the game's own, 1.0.0 and 1.1.1).
constexpr u32 A_NAME = 0x20, A_STATE = 0x2C, A_COMPONENTS = 0x270, A_POS = 0x31C, A_ROT = 0x328;
constexpr u32 A_FORCE_POS = 0x358, A_PREACTOR = 0x3D8, A_FLAGS = 0x4A8, A_HOME_POS = 0x2EC;
constexpr u32 PREACTOR_INSTANCE_ID = 0x88, AENTRY_NODE = 0x08, AENTRY_ACTOR = 0x28, AENTRY_NEXT = 0x38;
constexpr u32 ANODE_LEFT = 0x00, ANODE_RIGHT = 0x08, AMGR_TREE_ROOT = 0x38;
constexpr u32 ACOMP_VIS = 0x10, ACOMP_PHYSICS = 0x50, ACOMP_BSA = 0x188, ACOMP_MODEL = 0x260;
constexpr u32 ACOMP_LIFE = 0x2B8, ACOMP_LIFTABLE = 0x2C0, ACOMP_LIFTER = 0x2C8, PLAYER_COMPONENT = 0x358;
constexpr u32 ALIFE_CUR = 0x1C10, ALIFE_MAX = 0x1C18, APARAM_VAL = 0x08;
constexpr u32 LIFTER_TARGET_LINK = 0x1B0, LIFTER_STATE = 0x2B0, PLAYER_LIFT_FLAGS = 0xE40;
constexpr u32 BSA_CUR_VERB = 0x54, BSA_ACTION_HOLDER = 0x1B0, BSA_ACTION_SLOTS = 0x1C0, BSA_SLOT_FLAGS = 0x7C;
constexpr u32 MODEL_ALPHA = 0x80, MODEL_FADE_STEP = 0x11C, MODEL_FADE_FLAGS = 0x128, MODEL_FADE_ACTIVE = 0x134;
constexpr u32 VIS_FADE_FLAGS = 0xB0, BB_STRUCT_LEN = 0x5A0;
constexpr u32 ACTION_VERB_LIFT = 0x2B, ACTION_VERB_DROWN = 0x9D;
constexpr u16 NODE_IN_WATER = 35, NODE_LOOK = 125, NODE_JUMP = 77, NODE_JUMP_AIR = 119, NODE_SINK = 14,
              NODE_FADE_IN = 18;

HostMemory g_mem;
const game::BuildOffsets& kBuild = game::kBuilds[1];
alignas(8) uptr g_amgr_slot = 0;  // main + actor_mgr_ptr
uptr g_main = 0;
uptr g_link = 0;

template <typename T>
void put(void* base, usize off, const T& v) {
  std::memcpy(static_cast<u8*>(base) + off, &v, sizeof(T));
}
template <typename T>
T get(const void* base, usize off) {
  T v{};
  std::memcpy(&v, static_cast<const u8*>(base) + off, sizeof(T));
  return v;
}
void put_ptr(void* base, usize off, const void* p) { put<uptr>(base, off, reinterpret_cast<uptr>(p)); }

// --- fakes for the game's functions ---------------------------------------------------------

struct Calls {
  int force_pos = 0, del = 0, bsa = 0, link_set = 0, link_dtor = 0, force_lift = 0, lift_anim = 0, drop = 0;
  int ai_update = 0, spawn = 0;
  uptr last_bsa_target = 0, last_link_set_actor = 0, last_lift_target = 0, last_lift_anim_actor = 0;
  uptr last_ai_target = 0;
  u32 last_bsa_slot = 0, last_bsa_verb = 0;
  u16 last_bsa_flags = 0;
  char last_spawn_name[64]{};
  uptr spawn_result = 0;
  int spawn_wait = 0;
  // InterruptSeq simulation (the held drowning Cucco)
  uptr intseq_bsa = 0, intseq_winfo = 0;
  bool saw_in_water = false, saw_vflag_cleared = false;
};
Calls g_calls;

struct SimActor {
  alignas(8) u8 actor[0x540]{};
  alignas(8) u8 comps[0x400]{};
  alignas(8) u8 phys[0x40]{};
  alignas(8) u8 life[0x1C20]{};
  alignas(8) u8 param_cur[0x10]{};
  alignas(8) u8 param_max[0x10]{};
  alignas(8) u8 preactor[0xA0]{};
  alignas(8) u8 entry[0x40]{};
  char name[64]{};
  int force_pos_calls = 0;
  int delete_calls = 0;
};
std::array<SimActor, 12> g_sim{};

bool fake_force_set_pos(uptr phys, const f32* pos, const f32* rot, bool immediate) noexcept {
  assert(immediate);
  for (auto& a : g_sim) {
    if (reinterpret_cast<uptr>(a.phys) == phys) {
      a.force_pos_calls++;
      std::memcpy(a.actor + A_POS, pos, 12);
      if (get<u32>(rot, 0) != 0x7FC00000u)
        std::memcpy(a.actor + A_ROT, rot, 36);
      g_calls.force_pos++;
      return true;
    }
  }
  return false;
}

void fake_request_delete(uptr actor, u32 reason) noexcept {
  assert(reason == 0);
  g_calls.del++;
  for (auto& a : g_sim) {
    if (reinterpret_cast<uptr>(a.actor) == actor) {
      a.delete_calls++;
      put<u32>(a.actor, A_STATE, 9u);
      return;
    }
  }
}

int fake_bsa_set_verb(uptr bsa, const void* req, bool) noexcept {
  g_calls.bsa++;
  g_calls.last_bsa_target = bsa;
  g_calls.last_bsa_slot = get<u32>(req, 0x48);
  g_calls.last_bsa_verb = get<u32>(req, 0x4C);
  g_calls.last_bsa_flags = get<u16>(req, 0x50);
  auto* b = reinterpret_cast<u8*>(bsa);
  if (g_calls.last_bsa_slot <= 4u) {
    const uptr slot_obj = get<uptr>(b, BSA_ACTION_SLOTS + g_calls.last_bsa_slot * 8u);
    if (slot_obj && (reinterpret_cast<u8*>(slot_obj)[BSA_SLOT_FLAGS] & 2u))
      return 3;  // the game's per-frame "slot busy"
  }
  if (g_calls.last_bsa_slot == 0)
    put<u32>(b, BSA_CUR_VERB, g_calls.last_bsa_verb);
  return 0;
}

void fake_ai_update(uptr ctrl, f32, f32) noexcept {
  g_calls.ai_update++;
  g_calls.last_ai_target = ctrl;
  if (!g_calls.intseq_winfo || !g_calls.intseq_bsa)
    return;
  const auto* wi = reinterpret_cast<const u8*>(g_calls.intseq_winfo);
  if ((get<u16>(wi, 0x1D0) & 1u) && (wi[0x190] & 1u) && get<f32>(wi, 0x120) > 50.0f) {
    g_calls.saw_in_water = true;
    auto* bsa = reinterpret_cast<u8*>(g_calls.intseq_bsa);
    auto* slot0 = reinterpret_cast<u8*>(get<uptr>(bsa, BSA_ACTION_SLOTS));
    assert(slot0 && !(slot0[BSA_SLOT_FLAGS] & 2u));
    const u32 cur = get<u32>(slot0, 0x4C);
    if (cur < 282u && !(bsa[0x4B0u + cur * 16u + 9u] & 8u))
      g_calls.saw_vflag_cleared = true;
    put<u32>(slot0, 0x28, 0x11Au);
    put<u32>(slot0, 0x4C, ACTION_VERB_DROWN);
  }
}

void fake_link_set(void* link, uptr actor, u16) noexcept {
  g_calls.link_set++;
  g_calls.last_link_set_actor = actor;
  auto* w = static_cast<u64*>(link);
  w[1] = actor;
  w[2] = 1u;
}

bool fake_force_lift(uptr lifter, void* link, const char* const* key, bool) noexcept {
  assert(key && *key && (*key)[0] == '\0');
  g_calls.force_lift++;
  const uptr actor = static_cast<const u64*>(link)[1];
  g_calls.last_lift_target = actor;
  put<u32>(reinterpret_cast<void*>(lifter), LIFTER_STATE, 3u);
  return actor != 0;
}

void fake_lift_anim(uptr, void* link) noexcept {
  g_calls.lift_anim++;
  g_calls.last_lift_anim_actor = static_cast<const u64*>(link)[1];
}

void fake_link_dtor(void*) noexcept { g_calls.link_dtor++; }

bool fake_lifter_drop(uptr lifter, int, f32, f32) noexcept {
  g_calls.drop++;
  put<u32>(reinterpret_cast<void*>(lifter), LIFTER_STATE, 0u);
  return true;
}

u16 g_spawn_handle_state = 0;
bool fake_spawn(std::string_view name, Vec3, f32, uptr& handle) noexcept {
  g_calls.spawn++;
  std::snprintf(g_calls.last_spawn_name, sizeof(g_calls.last_spawn_name), "%.*s", static_cast<int>(name.size()),
                name.data());
  if (!g_calls.spawn_result) {
    handle = 0;
    return false;
  }
  handle = reinterpret_cast<uptr>(&g_spawn_handle_state);
  return true;
}

game::SpawnPollResult fake_spawn_poll(uptr& handle, uptr& out) noexcept {
  out = 0;
  if (!handle)
    return game::SpawnPollResult::Failed;
  if (g_calls.spawn_wait > 0) {
    g_calls.spawn_wait--;
    return game::SpawnPollResult::Waiting;
  }
  out = g_calls.spawn_result;
  handle = 0;
  return out ? game::SpawnPollResult::Made : game::SpawnPollResult::Failed;
}

void fake_spawn_cancel(uptr& handle) noexcept { handle = 0; }

uptr hook_link() noexcept { return g_link; }
bool hook_false() noexcept { return false; }

constexpr MemfileActorHooks kHooks{
    .link_actor = hook_link,
    .map_loading = hook_false,
    .game_paused = hook_false,
    .request_delete = fake_request_delete,
    .force_set_pos = fake_force_set_pos,
    .bsa_set_verb = fake_bsa_set_verb,
    .ai_ctrl_update = fake_ai_update,
    .link_set = fake_link_set,
    .force_lift = fake_force_lift,
    .lift_anim = fake_lift_anim,
    .link_dtor = fake_link_dtor,
    .lifter_drop = fake_lifter_drop,
    .spawn = fake_spawn,
    .spawn_poll = fake_spawn_poll,
    .spawn_cancel = fake_spawn_cancel,
};

void init_env() {
  g_mem.clear();
  g_calls = Calls{};
  g_link = 0;
  g_amgr_slot = 0;
  g_main = reinterpret_cast<uptr>(&g_amgr_slot) - kBuild.actor_mgr_ptr;
  g_mem.add(&g_amgr_slot, sizeof(g_amgr_slot));
  game::set_active_env(game::GameEnv{&g_mem, g_main, &kBuild});
  memfile_set_actor_hooks(&kHooks);
  memfile_feature().set_actors_enabled(true);
  clear_post_load_jobs();
  for (usize i = 0; i < kMemfileSlots; ++i)
    memfile_feature().clear_slot(i);
}

void setup_sim_actor(SimActor& a, const char* name, u64 id, u32 state, const std::array<f32, 3>& pos,
                     const std::array<f32, 9>& rot, bool has_phys, bool has_life, i32 hp, i32 max_hp) {
  a = SimActor{};
  std::snprintf(a.name, sizeof(a.name), "%s", name);
  put_ptr(a.actor, A_NAME, a.name);
  put<u32>(a.actor, A_STATE, state);
  std::memcpy(a.actor + A_POS, pos.data(), 12);
  std::memcpy(a.actor + A_ROT, rot.data(), 36);
  put<u32>(a.actor, A_FLAGS, 0x8000u);
  put_ptr(a.actor, A_COMPONENTS, a.comps);
  if (has_phys)
    put_ptr(a.comps, ACOMP_PHYSICS, a.phys);
  if (has_life) {
    const uptr vt = g_main + 0x1000u;
    put<uptr>(a.param_cur, 0, vt);
    put<i32>(a.param_cur, APARAM_VAL, hp);
    put<uptr>(a.param_max, 0, vt);
    put<i32>(a.param_max, APARAM_VAL, max_hp);
    put_ptr(a.life, ALIFE_CUR, a.param_cur);
    put_ptr(a.life, ALIFE_MAX, a.param_max);
    put_ptr(a.comps, ACOMP_LIFE, a.life);
  }
  if (id) {
    put<u64>(a.preactor, PREACTOR_INSTANCE_ID, id);
    put_ptr(a.actor, A_PREACTOR, a.preactor);
  }
  put_ptr(a.entry, AENTRY_ACTOR, a.actor);
  g_mem.add(&a, sizeof(a));
}

void link_tree_node(SimActor* parent, SimActor* left, SimActor* right, SimActor* next) {
  put<uptr>(parent->entry, AENTRY_NODE + ANODE_LEFT, left ? reinterpret_cast<uptr>(left->entry + AENTRY_NODE) : 0);
  put<uptr>(parent->entry, AENTRY_NODE + ANODE_RIGHT, right ? reinterpret_cast<uptr>(right->entry + AENTRY_NODE) : 0);
  put<uptr>(parent->entry, AENTRY_NEXT, next ? reinterpret_cast<uptr>(next->entry) : 0);
}

void set_root(u8* amgr, SimActor& root) { put<uptr>(amgr, AMGR_TREE_ROOT, reinterpret_cast<uptr>(root.entry + AENTRY_NODE)); }

void run_actor_passes(const MemfileSlot& st) {
  for (int f = 1; f <= 4; ++f)
    restore_actors_pass(st, 1, f == 1, f == 4);
}

// --- scene actors ---------------------------------------------------------------------------

void test_scene_actors() {
  init_env();
  alignas(8) static u8 amgr[0x50];
  std::memset(amgr, 0, sizeof(amgr));
  g_mem.add(amgr, sizeof(amgr));
  g_amgr_slot = reinterpret_cast<uptr>(amgr);

  const std::array<f32, 9> rot_a = {0, 0, 1, 0, 1, 0, -1, 0, 0};
  const std::array<f32, 9> rot_b = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  const std::array<f32, 3> pos_npc = {12.5f, 3.0f, -4.5f}, pos_enemy = {20.0f, 1.0f, 8.0f},
                           pos_pot = {5.0f, 2.0f, 3.0f}, pos_dying = {15.0f, 1.0f, 5.0f},
                           pos_static = {0, 0, 0}, pos_dyn = {1, 1, 1}, pos_killed_near = {18.0f, 2.0f, 10.0f},
                           pos_killed_far = {200.0f, 2.0f, 200.0f};
  auto& s = g_sim;
  // Saved: Npc, Wolfos (5/18), pot (no physics), dying Stalfos (state 8). Ignored: a wall (no life),
  // no ID, ID ~0, and two actors sharing one ID (both poisoned).
  setup_sim_actor(s[0], "Npc_Kokiri_Mido", 0x1001, 4, pos_npc, rot_a, true, false, 0, 0);
  setup_sim_actor(s[1], "Enemy_Wolfos", 0x1002, 4, pos_enemy, rot_a, true, true, 5, 18);
  setup_sim_actor(s[2], "Obj_Pot", 0x1003, 4, pos_pot, rot_a, false, true, 1, 1);
  setup_sim_actor(s[3], "Enemy_Stalfos", 0x1004, 8, pos_dying, rot_b, true, true, 0, 18);
  setup_sim_actor(s[4], "DgnObj_Wall", 0x1005, 4, pos_static, rot_b, true, false, 0, 0);
  setup_sim_actor(s[5], "Enemy_Dynamic", 0, 4, pos_dyn, rot_b, true, true, 4, 4);
  setup_sim_actor(s[8], "Enemy_Sentinel", ~u64{0}, 4, pos_dyn, rot_b, true, true, 4, 4);
  setup_sim_actor(s[9], "Enemy_DupA", 0x9999, 4, pos_npc, rot_a, true, true, 4, 4);
  setup_sim_actor(s[10], "FldObj_DupB", 0x9999, 4, pos_static, rot_b, false, false, 0, 0);
  // root=1, left=0 (duplicate chain 2->8->9->10), right=3 (left=4, right=5)
  link_tree_node(&s[0], nullptr, nullptr, &s[2]);
  link_tree_node(&s[2], nullptr, nullptr, &s[8]);
  link_tree_node(&s[8], nullptr, nullptr, &s[9]);
  link_tree_node(&s[9], nullptr, nullptr, &s[10]);
  link_tree_node(&s[10], nullptr, nullptr, nullptr);
  link_tree_node(&s[4], nullptr, nullptr, nullptr);
  link_tree_node(&s[5], nullptr, nullptr, nullptr);
  link_tree_node(&s[3], &s[4], &s[5], nullptr);
  link_tree_node(&s[1], &s[0], &s[3], nullptr);
  set_root(amgr, s[1]);

  MemfileSlot& st = memfile_feature().slot_mut(1);
  st.clear();
  st.occupied = true;
  st.have_pos = true;
  st.x = 10.0;
  st.y = 2.0;
  st.z = 3.0;
  assert(capture_actors(st, memfile_feature().pool()));
  assert(st.have_actors && !st.actors_truncated);
  assert(st.actor_count == 4);
  const auto* acts = st.actors.as<MemfileActor>();
  bool saw_dead = false;
  for (u32 i = 0; i < st.actor_count; ++i) {
    assert(acts[i].instance_id != 0x9999 && acts[i].instance_id != 0x1005);
    if (acts[i].instance_id == 0x1004)
      saw_dead = (acts[i].flags & kActorFDead) && acts[i].state == 8;
  }
  assert(saw_dead);

  // As after ResetGimmick: back at default places, full HP, alive; two enemies killed before the
  // save (one near, one far); a door sharing Mido's ID under another name.
  const std::array<f32, 3> def_pos = {0, 0, 0};
  setup_sim_actor(s[0], "Npc_Kokiri_Mido", 0x1001, 4, def_pos, rot_b, true, false, 0, 0);
  setup_sim_actor(s[1], "Enemy_Wolfos", 0x1002, 4, def_pos, rot_b, true, true, 18, 18);
  setup_sim_actor(s[2], "Obj_Pot", 0x1003, 4, def_pos, rot_b, false, true, 1, 1);
  setup_sim_actor(s[3], "Enemy_Stalfos", 0x1004, 4, def_pos, rot_b, true, true, 18, 18);
  setup_sim_actor(s[6], "Enemy_KeeseNear", 0x1006, 4, pos_killed_near, rot_b, true, true, 2, 2);
  setup_sim_actor(s[7], "Enemy_KeeseFar", 0x1007, 4, pos_killed_far, rot_b, true, true, 2, 2);
  setup_sim_actor(s[11], "DgnObj_Door", 0x1001, 4, def_pos, rot_b, true, false, 0, 0);
  link_tree_node(&s[0], nullptr, nullptr, &s[2]);
  link_tree_node(&s[2], nullptr, nullptr, &s[11]);
  link_tree_node(&s[11], nullptr, nullptr, nullptr);
  link_tree_node(&s[6], nullptr, nullptr, nullptr);
  link_tree_node(&s[7], nullptr, nullptr, nullptr);
  link_tree_node(&s[3], &s[6], &s[7], nullptr);
  link_tree_node(&s[1], &s[0], &s[3], nullptr);
  set_root(amgr, s[1]);

  run_actor_passes(st);
  // Moved through the physics setter once (later passes see the transform match).
  assert(s[0].force_pos_calls == 1);
  assert(std::memcmp(s[0].actor + A_POS, pos_npc.data(), 12) == 0);
  assert(std::memcmp(s[0].actor + A_ROT, rot_a.data(), 36) == 0);
  // The door with Mido's ID but another name is left alone.
  assert(s[11].force_pos_calls == 0 && std::memcmp(s[11].actor + A_POS, def_pos.data(), 12) == 0);
  // Wolfos moved, HP 18 -> 5.
  assert(s[1].force_pos_calls == 1 && std::memcmp(s[1].actor + A_POS, pos_enemy.data(), 12) == 0);
  assert(get<i32>(s[1].param_cur, APARAM_VAL) == 5);
  // The pot (no physics): force position, flag 0x8000 cleared, position and rotation written.
  assert(s[2].force_pos_calls == 0);
  assert(std::memcmp(s[2].actor + A_FORCE_POS, pos_pot.data(), 12) == 0);
  assert(std::memcmp(s[2].actor + A_POS, pos_pot.data(), 12) == 0);
  assert((get<u32>(s[2].actor, A_FLAGS) & 0x8000u) == 0);
  // The dying Stalfos deleted, the near missing Keese deleted, the far one not.
  assert(s[3].delete_calls == 1 && s[6].delete_calls == 1 && s[7].delete_calls == 0);

  // With "restore actors" off nothing is touched.
  memfile_feature().set_actors_enabled(false);
  setup_sim_actor(s[1], "Enemy_Wolfos", 0x1002, 4, def_pos, rot_b, true, true, 18, 18);
  link_tree_node(&s[1], nullptr, nullptr, nullptr);
  set_root(amgr, s[1]);
  run_actor_passes(st);
  assert(s[1].force_pos_calls == 0 && get<i32>(s[1].param_cur, APARAM_VAL) == 18);
  memfile_feature().set_actors_enabled(true);

  // A full list: priority-2 actors replace priority-1 ones, and the list says it was cut.
  init_env();
  g_mem.add(amgr, sizeof(amgr));
  g_amgr_slot = reinterpret_cast<uptr>(amgr);
  static std::vector<SimActor> many(kMemfileActorsMax + 1);
  for (usize i = 0; i < many.size(); ++i) {
    const bool enemy = i == many.size() - 1;
    setup_sim_actor(many[i], enemy ? "Enemy_Last" : "Animal_Dog", 0x5000 + i, 4, pos_static, rot_b, false, false,
                    0, 0);
  }
  for (usize i = 0; i < many.size(); ++i)
    link_tree_node(&many[i], nullptr, nullptr, i + 1 < many.size() ? &many[i + 1] : nullptr);
  set_root(amgr, many[0]);
  st.clear();
  assert(capture_actors(st, memfile_feature().pool()));
  assert(st.actors_truncated && st.actor_count == kMemfileActorsMax);
  assert(st.actors.as<MemfileActor>()[0].instance_id == 0x5000 + kMemfileActorsMax);
  st.clear();
  std::puts("PASS: scene actors: tree walk with duplicate chain, priorities, duplicate IDs, transform, HP, "
            "dead/missing delete, toggle, full list");
}

// --- the held actor -------------------------------------------------------------------------

struct LinkSim {
  alignas(8) u8 act[0x400]{};
  alignas(8) u8 comps[0x400]{};
  alignas(8) u8 player[0x1A00]{};
  alignas(8) u8 base[0x1A00]{};
  alignas(8) u8 lifter[0x300]{};
  alignas(8) u8 bsa[0x240]{};
  alignas(8) u8 handle_ent[0x60]{};
};

void setup_link(LinkSim& l, const void* held, u32 lstate) {
  l = LinkSim{};
  put_ptr(l.act, A_COMPONENTS, l.comps);
  put_ptr(l.comps, 0x2B8, l.base);
  put_ptr(l.comps, PLAYER_COMPONENT, l.player);
  put_ptr(l.player, 0x18, l.act);
  put_ptr(l.base, 0x1340, l.act);
  put_ptr(l.comps, ACOMP_LIFTER, l.lifter);
  put_ptr(l.comps, ACOMP_BSA, l.bsa);
  const u32 gen = 7;
  put_ptr(l.handle_ent, 0x40, held);
  put<u32>(l.handle_ent, 0x48, gen);
  put_ptr(l.lifter, LIFTER_TARGET_LINK + 8, l.handle_ent);
  put<u32>(l.lifter, LIFTER_TARGET_LINK + 0x10, gen);
  put<u32>(l.lifter, LIFTER_STATE, lstate);
  g_mem.add(&l, sizeof(l));
  g_link = reinterpret_cast<uptr>(l.act);
}

// Runs the held phase the way the load does, one call a frame, with the post-load jobs.
int run_held(const MemfileSlot& st, usize idx, int max_frames = 200) {
  begin_held_restore();
  for (int f = 1; f <= max_frames; ++f) {
    step_post_load_jobs();
    if (step_held_restore(st, idx, f))
      return f;
  }
  return -1;
}

void test_held_actor_and_cucco_state() {
  init_env();
  static LinkSim link;
  alignas(8) static u8 amgr[0x80], ent_cucco[0x40], pre_cucco[0x100];
  alignas(8) static u8 cucco[0x540], cucco_comps[0x400], cucco_bb_comp[0x20], cucco_bb[BB_STRUCT_LEN];
  alignas(8) static u8 cucco_liftable[0x300];
  static const char cucco_name[64] = "Animal_Cucco";
  static const char* vec_names[2] = {"LandingPos", "WarpPos"};
  static const char* s32_names[1] = {"HitCount"};
  static const char* bool_names[1] = {"IsSafeLandedFromDrown"};
  static f32 bb_vecs[6] = {10.0f, 20.0f, 30.0f, 111.0f, 222.0f, 333.0f};
  static i32 bb_s32[1] = {2};
  static u8 bb_bools[1] = {1};
  std::memset(amgr, 0, sizeof(amgr));
  std::memset(cucco, 0, sizeof(cucco));

  put<u32>(cucco_bb, 0x098, 1);
  put_ptr(cucco_bb, 0x0A0, s32_names);
  put<u32>(cucco_bb, 0x0A8, 1);
  put_ptr(cucco_bb, 0x0B0, bb_s32);
  put<u32>(cucco_bb, 0x188, 1);
  put_ptr(cucco_bb, 0x190, bool_names);
  put<u32>(cucco_bb, 0x198, 1);
  put_ptr(cucco_bb, 0x1A0, bb_bools);
  put<u32>(cucco_bb, 0x200, 2);
  put_ptr(cucco_bb, 0x208, vec_names);
  put<u32>(cucco_bb, 0x210, 2);
  put_ptr(cucco_bb, 0x218, bb_vecs);
  put_ptr(cucco_bb_comp, 0x10, cucco_bb);
  put_ptr(cucco_comps, 0x00, cucco_bb_comp);
  put_ptr(cucco_comps, ACOMP_LIFTABLE, cucco_liftable);
  const u64 cucco_id = 0x55AA123456789001ull;
  put<u64>(pre_cucco, PREACTOR_INSTANCE_ID, cucco_id);
  put_ptr(cucco, A_NAME, cucco_name);
  put_ptr(cucco, 0x260, cucco_name);  // pack name
  put<u32>(cucco, A_STATE, 4);
  put_ptr(cucco, A_COMPONENTS, cucco_comps);
  put_ptr(cucco, A_PREACTOR, pre_cucco);
  const std::array<f32, 3> cpos = {10.0f, 3.5f, 30.0f}, chome = {4.0f, 5.0f, 6.0f};
  const std::array<f32, 9> crot = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::memcpy(cucco + A_POS, cpos.data(), 12);
  std::memcpy(cucco + A_ROT, crot.data(), 36);
  std::memcpy(cucco + A_HOME_POS, chome.data(), 12);
  put_ptr(ent_cucco, AENTRY_ACTOR, cucco);
  put<uptr>(amgr, AMGR_TREE_ROOT, reinterpret_cast<uptr>(ent_cucco + AENTRY_NODE));
  g_amgr_slot = reinterpret_cast<uptr>(amgr);
  setup_link(link, cucco, 3);
  for (auto [p, n] : {std::pair<const void*, usize>{amgr, sizeof(amgr)}, {ent_cucco, sizeof(ent_cucco)},
                      {pre_cucco, sizeof(pre_cucco)}, {cucco, sizeof(cucco)}, {cucco_comps, sizeof(cucco_comps)},
                      {cucco_bb_comp, sizeof(cucco_bb_comp)}, {cucco_bb, sizeof(cucco_bb)},
                      {cucco_liftable, sizeof(cucco_liftable)}, {cucco_name, sizeof(cucco_name)},
                      {vec_names, sizeof(vec_names)}, {s32_names, sizeof(s32_names)},
                      {bool_names, sizeof(bool_names)}, {bb_vecs, sizeof(bb_vecs)}, {bb_s32, sizeof(bb_s32)},
                      {bb_bools, sizeof(bb_bools)}})
    g_mem.add(p, n);
  for (const char* n : {"LandingPos", "WarpPos", "HitCount", "IsSafeLandedFromDrown"})
    g_mem.add(n, std::strlen(n) + 1, false);

  MemfileSlot& st = memfile_feature().slot_mut(1);
  st.clear();
  st.occupied = true;
  assert(capture_held_actor(st, memfile_feature().pool()));
  assert(st.held.valid && st.held.instance_id == cucco_id);
  assert(std::string_view(st.held.pack_name.data()) == "Animal_Cucco");
  assert(st.held.actor_bb && st.held.actor_bb.size() > 0);
  assert(st.held.flags & kHeldFCucco);
  assert((st.held.cucco.flags & kCuccoFHome) && st.held.cucco.home_pos == chome);

  // Clobber WarpPos, HitCount, the bool and home; Link still holds the Cucco.
  bb_vecs[3] = bb_vecs[4] = bb_vecs[5] = 0.0f;
  bb_s32[0] = 0;
  bb_bools[0] = 0;
  std::memset(cucco + A_HOME_POS, 0, 12);
  put<u32>(link.player, PLAYER_LIFT_FLAGS, 0);
  assert(held_restore_possible(st));
  begin_held_restore();
  bool clobbered = false;
  int done = -1;
  for (int f = 1; f <= 60 && done < 0; ++f) {
    step_post_load_jobs();
    if (step_held_restore(st, 1, f))
      done = f;
    // InterruptStruggle overwrites WarpPos the frame after the bind: the re-apply puts it back.
    if (!clobbered && g_calls.force_lift == 1) {
      bb_vecs[3] = -99.0f;
      clobbered = true;
    }
  }
  for (int f = 0; f < 4; ++f)
    step_post_load_jobs();
  assert(done > 0 && clobbered);
  assert(g_calls.drop == 1);
  assert(g_calls.link_set == 1 && g_calls.last_link_set_actor == reinterpret_cast<uptr>(cucco));
  assert(g_calls.force_lift == 1 && g_calls.last_lift_target == reinterpret_cast<uptr>(cucco));
  assert(g_calls.lift_anim == 1 && g_calls.last_lift_anim_actor == reinterpret_cast<uptr>(cucco));
  assert(g_calls.link_dtor == 1);
  assert(get<u32>(link.player, PLAYER_LIFT_FLAGS) & 2u);
  assert(g_calls.bsa >= 1 && g_calls.last_bsa_target == reinterpret_cast<uptr>(link.bsa) &&
         g_calls.last_bsa_verb == ACTION_VERB_LIFT && g_calls.last_bsa_slot == 1u && g_calls.last_bsa_flags == 0x101u);
  assert(bb_vecs[3] == 111.0f && bb_vecs[4] == 222.0f && bb_vecs[5] == 333.0f);
  assert(bb_s32[0] == 2 && bb_bools[0] == 1);
  assert(std::memcmp(cucco + A_HOME_POS, chome.data(), 12) == 0);

  // A pot with no PreActor: not found, so spawned at Link's saved place and bound.
  alignas(8) static u8 pot[0x540], pot_comps[0x300], pot_liftable[0x300];
  static const char pot_name[64] = "Obj_Pot_A_01";
  std::memset(pot, 0, sizeof(pot));
  put_ptr(pot, A_NAME, pot_name);
  put_ptr(pot, 0x260, pot_name);
  put<u32>(pot, A_STATE, 4);
  put_ptr(pot_comps, ACOMP_LIFTABLE, pot_liftable);
  put_ptr(pot, A_COMPONENTS, pot_comps);
  std::memcpy(pot + A_ROT, crot.data(), 36);
  g_mem.add(pot, sizeof(pot));
  g_mem.add(pot_comps, sizeof(pot_comps));
  g_mem.add(pot_liftable, sizeof(pot_liftable));
  g_mem.add(pot_name, sizeof(pot_name), false);
  put_ptr(link.handle_ent, 0x40, pot);
  put<u32>(link.lifter, LIFTER_STATE, 3);
  MemfileSlot& st2 = memfile_feature().slot_mut(2);
  st2.clear();
  st2.occupied = true;
  assert(capture_held_actor(st2, memfile_feature().pool()));
  assert(st2.held.valid && st2.held.instance_id == 0 && std::string_view(st2.held.pack_name.data()) == "Obj_Pot_A_01");
  g_calls.spawn_result = reinterpret_cast<uptr>(pot);
  g_calls.spawn_wait = 2;
  g_calls.force_lift = 0;
  assert(run_held(st2, 2) > 0);
  assert(g_calls.spawn == 1 && std::string_view(g_calls.last_spawn_name) == "Obj_Pot_A_01");
  assert(g_calls.force_lift == 1 && g_calls.last_lift_target == reinterpret_cast<uptr>(pot));

  clear_post_load_jobs();
  st.clear();
  st2.clear();
  std::puts("PASS: held actor capture/restore (Banc Cucco + WarpPos + non-Banc pot spawn fallback)");
}

// --- Cucco drown, fade and respawn ------------------------------------------------------------

struct CuccoSim {
  alignas(8) u8 actor[0x540]{};
  alignas(8) u8 comps[0x400]{};
  alignas(8) u8 bb_c[0x20]{};
  alignas(8) u8 bb[BB_STRUCT_LEN]{};
  alignas(8) u8 bsa[0x4000]{};
  alignas(8) u8 hold[0xA0]{};
  alignas(8) u8 ctrl[0x220]{};
  alignas(8) u8 ctrl_bb[BB_STRUCT_LEN]{};
  alignas(8) u8 unit[0xA0]{};
  alignas(8) u8 model[0x150]{};
  alignas(8) u8 vis[0xC0]{};
  alignas(8) u8 slot0[0x80]{};
  alignas(8) u8 nodes[6][0x60]{};
  alignas(8) u8 entry[0x40]{};
  alignas(8) u8 pre[0x100]{};
  uptr units[3]{};
  uptr node_ptrs[140]{};
  u32 bmp[5]{};
  f32 warp[3]{};
  i32 lwc[1]{};
  u8 fw[1]{};
  u8 safe[1]{};
};

alignas(8) u8 g_aib[0x100];
alignas(8) u8 g_def[0x20];
uptr g_defs[1];
const char* g_warp_names[1] = {"WarpPos"};
const char* g_s32_names[1] = {"LandingWaterCount"};
const char* g_ctrl_bool_names[1] = {"IsForceWarp"};
const char* g_own_bool_names[1] = {"IsSafeLandedFromDrown"};
constexpr std::array<u16, 6> kIdx = {NODE_IN_WATER, NODE_LOOK, NODE_JUMP, NODE_JUMP_AIR, NODE_SINK, NODE_FADE_IN};

void setup_shared_aib() {
  std::memset(g_aib, 0, sizeof(g_aib));
  std::memcpy(g_aib, "AIB ", 4);
  put<u32>(g_aib, 0x24, 0x80u);
  std::strcpy(reinterpret_cast<char*>(g_aib + 0x80), "Kokko.action.interruptdrown.module");
  std::memset(g_def, 0, sizeof(g_def));
  put_ptr(g_def, 0x10, g_aib);
  g_defs[0] = reinterpret_cast<uptr>(g_def);
  g_mem.add(g_aib, sizeof(g_aib), false);
  g_mem.add(g_def, sizeof(g_def), false);
  g_mem.add(g_defs, sizeof(g_defs), false);
  g_mem.add(g_warp_names, sizeof(g_warp_names), false);
  g_mem.add(g_s32_names, sizeof(g_s32_names), false);
  g_mem.add(g_ctrl_bool_names, sizeof(g_ctrl_bool_names), false);
  g_mem.add(g_own_bool_names, sizeof(g_own_bool_names), false);
  for (const char* n : {"WarpPos", "LandingWaterCount", "IsForceWarp", "IsSafeLandedFromDrown"})
    g_mem.add(n, std::strlen(n) + 1, false);
}

void setup_cucco(CuccoSim& c, const char* name, u64 id) {
  c = CuccoSim{};
  put<u64>(c.pre, PREACTOR_INSTANCE_ID, id);
  put<u32>(c.bb, 0x200, 1);
  put_ptr(c.bb, 0x208, g_warp_names);
  put<u32>(c.bb, 0x210, 1);
  put_ptr(c.bb, 0x218, c.warp);
  put<u32>(c.bb, 0x188, 1);
  put_ptr(c.bb, 0x190, g_own_bool_names);
  put<u32>(c.bb, 0x198, 1);
  put_ptr(c.bb, 0x1A0, c.safe);
  put_ptr(c.bb_c, 0x10, c.bb);
  put_ptr(c.comps, 0x00, c.bb_c);
  put_ptr(c.comps, ACOMP_VIS, c.vis);
  put_ptr(c.comps, ACOMP_BSA, c.bsa);
  put_ptr(c.comps, ACOMP_MODEL, c.model);
  put_ptr(c.actor, A_NAME, name);
  put<u32>(c.actor, A_STATE, 4);
  put_ptr(c.actor, A_COMPONENTS, c.comps);
  put_ptr(c.actor, A_PREACTOR, c.pre);
  const std::array<f32, 9> rot = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  std::memcpy(c.actor + A_ROT, rot.data(), 36);
  put_ptr(c.bsa, BSA_ACTION_HOLDER, c.hold);
  put_ptr(c.bsa, BSA_ACTION_SLOTS, c.slot0);
  put<u32>(c.slot0, 0x28, 0x11Au);
  put_ptr(c.hold, 0x80, c.ctrl);
  put_ptr(c.ctrl, 0x1F0, c.actor);
  put<u32>(c.ctrl, 0x168, 1);
  put_ptr(c.ctrl, 0x170, g_defs);
  c.units[0] = reinterpret_cast<uptr>(c.unit);
  put<u32>(c.ctrl, 0x18, 1);
  put_ptr(c.ctrl, 0x20, c.units);
  put_ptr(c.unit, 0x10, g_def);
  put_ptr(c.unit, 0x20, c.ctrl_bb);
  put<u32>(c.unit, 0x60, 140);
  put_ptr(c.unit, 0x68, c.node_ptrs);
  put<u32>(c.unit, 0x80, 140);
  put_ptr(c.unit, 0x88, c.bmp);
  std::memset(c.bmp, 0xFF, sizeof(c.bmp));
  put<u32>(c.ctrl_bb, 0x098, 1);
  put_ptr(c.ctrl_bb, 0x0A0, g_s32_names);
  put<u32>(c.ctrl_bb, 0x0A8, 1);
  put_ptr(c.ctrl_bb, 0x0B0, c.lwc);
  put<u32>(c.ctrl_bb, 0x188, 1);
  put_ptr(c.ctrl_bb, 0x190, g_ctrl_bool_names);
  put<u32>(c.ctrl_bb, 0x198, 1);
  put_ptr(c.ctrl_bb, 0x1A0, c.fw);
  const uptr vt_fc = g_main + *kBuild.frame_counter_node_vtable;
  for (usize i = 0; i < kIdx.size(); ++i) {
    put<uptr>(c.nodes[i], 0, vt_fc);
    put_ptr(c.nodes[i], 8, c.unit);
    put<u16>(c.nodes[i], 0x1C, kIdx[i]);
    c.node_ptrs[kIdx[i]] = reinterpret_cast<uptr>(c.nodes[i]);
  }
  put_ptr(c.entry, AENTRY_ACTOR, c.actor);
  g_mem.add(&c, sizeof(c));
  g_mem.add(name, 64, false);
}

usize node_slot(u16 idx) {
  for (usize i = 0; i < kIdx.size(); ++i)
    if (kIdx[i] == idx)
      return i;
  assert(false);
  return 0;
}
void node_on(CuccoSim& c, u16 idx, f32 v) {
  c.bmp[idx >> 5] &= ~(1u << (idx & 31));
  put<u32>(c.nodes[node_slot(idx)], 0x18, 2u);
  put<f32>(c.nodes[node_slot(idx)], 0x20, v);
}
void node_off(CuccoSim& c, u16 idx) { c.bmp[idx >> 5] |= 1u << (idx & 31); }
bool is_on(const CuccoSim& c, u16 idx) { return !(c.bmp[idx >> 5] & (1u << (idx & 31))); }
f32 node_val(const CuccoSim& c, u16 idx) { return get<f32>(c.nodes[node_slot(idx)], 0x20); }

void reset_drown(CuccoSim& c) {
  put<u32>(c.bsa, BSA_CUR_VERB, 0);
  std::memset(c.bmp, 0xFF, sizeof(c.bmp));
  for (auto& n : c.nodes) {
    put<u32>(n, 0x18, 0u);
    put<f32>(n, 0x20, 0.0f);
  }
}

void test_cucco_drown_fade_respawn_timers() {
  init_env();
  setup_shared_aib();
  static const char cname[64] = "Animal_Cucco";
  static CuccoSim c1, c2;
  alignas(8) static u8 amgr[0x80];
  std::memset(amgr, 0, sizeof(amgr));
  g_mem.add(amgr, sizeof(amgr));
  g_amgr_slot = reinterpret_cast<uptr>(amgr);
  setup_cucco(c1, cname, 0xC0CC000000000001ull);
  setup_cucco(c2, cname, 0xC0CC000000000002ull);
  alignas(8) static u8 link_stub[0x10];
  g_link = reinterpret_cast<uptr>(link_stub);  // post-load jobs stop while there is no Link

  // C1: sinking and fading out (SINK at 22.5, alpha 0.35, WarpPos 123,45,-67).
  c1.warp[0] = 123.0f;
  c1.warp[1] = 45.0f;
  c1.warp[2] = -67.0f;
  c1.lwc[0] = 3;
  const std::array<f32, 3> c1_home = {1.0f, 2.0f, 3.0f};
  std::memcpy(c1.actor + A_HOME_POS, c1_home.data(), 12);
  put<f32>(c1.model, MODEL_ALPHA, 0.35f);
  put<f32>(c1.model, MODEL_FADE_STEP, 1.0f / 6.0f);
  put<u32>(c1.model, MODEL_FADE_FLAGS, 0xC8u);
  c1.model[MODEL_FADE_ACTIVE] = 1;
  c1.vis[VIS_FADE_FLAGS] = 0x14;
  put<u32>(c1.bsa, BSA_CUR_VERB, ACTION_VERB_DROWN);
  node_on(c1, NODE_SINK, 22.5f);
  // C2: mid-jump (JUMP 48.0, JUMP_AIR 4.5, LandingWaterCount 2). No model.
  put<uptr>(c2.comps, ACOMP_MODEL, 0);
  put<uptr>(c2.comps, ACOMP_VIS, 0);
  c2.lwc[0] = 2;
  put<u32>(c2.bsa, BSA_CUR_VERB, ACTION_VERB_DROWN);
  node_on(c2, NODE_JUMP, 48.0f);
  node_on(c2, NODE_JUMP_AIR, 4.5f);
  put_ptr(c1.entry, AENTRY_NODE + ANODE_RIGHT, c2.entry + AENTRY_NODE);
  put<uptr>(amgr, AMGR_TREE_ROOT, reinterpret_cast<uptr>(c1.entry + AENTRY_NODE));

  MemfileSlot& st = memfile_feature().slot_mut(1);
  st.clear();
  st.occupied = true;
  assert(capture_actors(st, memfile_feature().pool()));
  assert(st.cucco_count == 2);
  const auto* cc = st.cuccos.as<MemfileCucco>();
  assert(cc[0].active_node == NODE_SINK && cc[0].counter_val == 22.5f && (cc[0].flags & kCuccoFFade) &&
         (cc[0].flags & kCuccoFHome) && cc[0].landing_water_count == 3);
  assert(cc[1].active_node == NODE_JUMP && cc[1].counter_val == 48.0f && cc[1].air_val == 4.5f &&
         cc[1].landing_water_count == 2);

  // Fresh, not drowning, before the load.
  reset_drown(c1);
  reset_drown(c2);
  put<f32>(c1.model, MODEL_ALPHA, 1.0f);
  put<u32>(c1.model, MODEL_FADE_FLAGS, 0u);
  c1.model[MODEL_FADE_ACTIVE] = 0;
  c1.vis[VIS_FADE_FLAGS] = 0x04;
  c1.warp[0] = c1.warp[1] = c1.warp[2] = 0.0f;
  c1.lwc[0] = c2.lwc[0] = 0;
  c1.fw[0] = c2.fw[0] = 0;
  std::memset(c1.actor + A_HOME_POS, 0, 12);

  for (int f = 1; f <= 40; ++f) {
    if (f <= 4)
      restore_actors_pass(st, 1, f == 1, f == 4);
    step_post_load_jobs();
    // C1 enters InterruptDrown; IsForceWarp takes it straight to SINK.
    if (get<u32>(c1.bsa, BSA_CUR_VERB) == ACTION_VERB_DROWN && !is_on(c1, NODE_SINK))
      node_on(c1, NODE_SINK, 0.0f);
    // C2 goes 35 -> 125 -> 77 + 119 as the job fast-forwards each counter.
    if (get<u32>(c2.bsa, BSA_CUR_VERB) == ACTION_VERB_DROWN) {
      const bool on35 = is_on(c2, NODE_IN_WATER), on125 = is_on(c2, NODE_LOOK), on77 = is_on(c2, NODE_JUMP);
      if (!on35 && !on125 && !on77) {
        node_on(c2, NODE_IN_WATER, 0.0f);
      } else if (on35 && node_val(c2, NODE_IN_WATER) >= 30.0f) {
        node_off(c2, NODE_IN_WATER);
        node_on(c2, NODE_LOOK, 0.0f);
      } else if (on125 && node_val(c2, NODE_LOOK) >= 120.0f) {
        node_off(c2, NODE_LOOK);
        node_on(c2, NODE_JUMP, 0.0f);
        node_on(c2, NODE_JUMP_AIR, 0.0f);
      }
    }
  }
  // C1: WarpPos (blackboard) and home back, respawn timer and fade back.
  assert(c1.warp[0] == 123.0f && c1.warp[1] == 45.0f && c1.warp[2] == -67.0f);
  assert(std::memcmp(c1.actor + A_HOME_POS, c1_home.data(), 12) == 0);
  assert(c1.fw[0] == 1 && c1.lwc[0] == 4);
  assert(node_val(c1, NODE_SINK) == 22.5f);
  assert(get<f32>(c1.model, MODEL_ALPHA) == 0.35f);
  assert(std::fabs(get<f32>(c1.model, MODEL_FADE_STEP) - 1.0f / 6.0f) < 1e-5f);
  assert((get<u32>(c1.model, MODEL_FADE_FLAGS) & 0xC8u) == 0xC8u);
  assert(c1.model[MODEL_FADE_ACTIVE] == 1 && c1.vis[VIS_FADE_FLAGS] == 0x14);
  // C2: fast-forwarded to the jump with its counters and LandingWaterCount.
  assert(c2.lwc[0] == 2);
  assert(node_val(c2, NODE_JUMP) == 48.0f && node_val(c2, NODE_JUMP_AIR) == 4.5f);
  // The drown requests went through setActionVerb (no InterruptSeq here) with flags 0x501.
  assert(g_calls.last_bsa_verb == ACTION_VERB_DROWN && g_calls.last_bsa_flags == 0x501u);

  clear_post_load_jobs();
  st.clear();
  std::puts("PASS: Cucco respawn pos (WarpPos/home), respawn timer, fade timer, drown timer");
}

// The held Cucco drowning mid-jump: no drown before the bind, then InterruptSeq with the water
// contact armed, IsSafeLandedFromDrown = 1, the saved counters; a state-6 Banc Cucco is woken, not cloned.
void test_held_drowning_cucco_mid_jump() {
  init_env();
  setup_shared_aib();
  static const char cname[64] = "Animal_Cucco";
  static CuccoSim c;
  static LinkSim link;
  alignas(8) static u8 amgr[0x80], liftable[0x300], phys[0x40], p20[0x200], cct[0x20], c8[0x40], winfo[0x200];
  alignas(8) static u8 is_p1[0x10], is_p2[0x20], intseq_ctrl[0x200], intseq_unit[0x20], intseq_def[0x20];
  alignas(8) static u8 aib_intseq[0x100];
  std::memset(amgr, 0, sizeof(amgr));
  g_mem.add(amgr, sizeof(amgr));
  g_amgr_slot = reinterpret_cast<uptr>(amgr);
  setup_cucco(c, cname, 0xC0CC000000000077ull);
  put<uptr>(c.comps, ACOMP_MODEL, 0);
  put<uptr>(c.comps, ACOMP_VIS, 0);
  put_ptr(c.comps, ACOMP_LIFTABLE, liftable);
  put_ptr(c.comps, ACOMP_PHYSICS, phys);
  put_ptr(phys, 0x20, p20);
  put_ptr(p20, 0x10, cct);
  put_ptr(cct, 0x08, c8);
  put_ptr(c8, 0x38, winfo);
  // InterruptSeq controller: [[[bsa+0x3CD0]]+0x18], its root unit's AINB named "...interruptseq...".
  std::memset(aib_intseq, 0, sizeof(aib_intseq));
  std::memcpy(aib_intseq, "AIB ", 4);
  put<u32>(aib_intseq, 0x24, 0x80u);
  std::strcpy(reinterpret_cast<char*>(aib_intseq + 0x80), "Kokko.InterruptSeq.root");
  put_ptr(intseq_def, 0x10, aib_intseq);
  put_ptr(intseq_unit, 0x10, intseq_def);
  put_ptr(is_p2, 0, intseq_unit);  // [wrapper+0x20] -> unit pointer list
  put_ptr(intseq_ctrl, 0x20, is_p2);
  alignas(8) static u8 is_holder[0x20];
  put_ptr(is_holder, 0x18, intseq_ctrl);
  put_ptr(is_p1, 0, is_holder);
  put_ptr(c.bsa, 0x3CD0, is_p1);
  for (auto [p, n] : {std::pair<const void*, usize>{liftable, sizeof(liftable)}, {phys, sizeof(phys)},
                      {p20, sizeof(p20)}, {cct, sizeof(cct)}, {c8, sizeof(c8)}, {winfo, sizeof(winfo)},
                      {is_p1, sizeof(is_p1)}, {is_p2, sizeof(is_p2)}, {intseq_ctrl, sizeof(intseq_ctrl)},
                      {intseq_unit, sizeof(intseq_unit)}, {intseq_def, sizeof(intseq_def)},
                      {aib_intseq, sizeof(aib_intseq)}, {is_holder, sizeof(is_holder)}})
    g_mem.add(p, n);
  g_calls.intseq_bsa = reinterpret_cast<uptr>(c.bsa);
  g_calls.intseq_winfo = reinterpret_cast<uptr>(winfo);

  // At save: held, drowning at JUMP 42.0 (air 2.0), LandingWaterCount 1, in water.
  const u16 saved_1d0 = 1;
  const f32 saved_depth = 0.45f;
  put<u16>(winfo, 0x1D0, saved_1d0);
  winfo[0x190] = 1;
  put<f32>(winfo, 0x120, saved_depth);
  c.lwc[0] = 1;
  put<u32>(c.bsa, BSA_CUR_VERB, ACTION_VERB_DROWN);
  node_on(c, NODE_JUMP, 42.0f);
  node_on(c, NODE_JUMP_AIR, 2.0f);
  put_ptr(c.entry, AENTRY_ACTOR, c.actor);
  put<uptr>(amgr, AMGR_TREE_ROOT, reinterpret_cast<uptr>(c.entry + AENTRY_NODE));
  setup_link(link, c.actor, 3);

  MemfileSlot& st = memfile_feature().slot_mut(0);
  st.clear();
  st.occupied = true;
  assert(capture_actors(st, memfile_feature().pool()));
  assert(capture_held_actor(st, memfile_feature().pool()));
  assert(st.held.valid && (st.held.flags & kHeldFCucco));
  assert(st.held.cucco.active_node == NODE_JUMP && st.held.cucco.counter_val == 42.0f);
  assert(st.held.cucco.landing_water_count == 1);
  assert((st.held.cucco.flags & kCuccoFWater) && st.held.cucco.water_1d0 == saved_1d0 &&
         st.held.cucco.water_190 == 1u && st.held.cucco.water_depth == saved_depth);
  assert(!(st.held.cucco.flags & kCuccoFFade));

  // Before the load: not held, waiting (0x28), in state 6 (LOD), out of water.
  const u32 verb_wait = 0x28u;
  put<u32>(link.lifter, LIFTER_STATE, 0);
  put<u32>(c.bsa, BSA_CUR_VERB, verb_wait);
  put<u32>(c.slot0, 0x4C, verb_wait);
  c.slot0[BSA_SLOT_FLAGS] = 0x02u;
  c.bsa[0x4B0u + verb_wait * 16u + 9u] = 0x0Au;
  put<u16>(winfo, 0x1D0, 0x0040u);
  winfo[0x190] = 0x04u;
  put<f32>(winfo, 0x120, 0.0f);
  put<u32>(c.actor, A_STATE, 6);
  reset_drown(c);
  put<u32>(c.slot0, 0x4C, verb_wait);
  c.safe[0] = 1;
  c.lwc[0] = 0;
  c.fw[0] = 0;

  for (int f = 1; f <= 4; ++f) {
    restore_actors_pass(st, 0, f == 1, f == 4);
    step_post_load_jobs();
    assert(get<u32>(c.bsa, BSA_CUR_VERB) != ACTION_VERB_DROWN);
  }
  bool drown_entered = false, bound = false;
  int state6_wait = 0, done = -1;
  begin_held_restore();
  for (int f = 1; f <= 80; ++f) {
    put<u32>(c.bsa, BSA_CUR_VERB, get<u32>(c.slot0, 0x4C));  // the game's early-frame copy
    step_post_load_jobs();
    if (done < 0 && step_held_restore(st, 0, f))
      done = f;
    if (done < 0 && get<u32>(c.actor, A_STATE) == 6u && ++state6_wait >= 10)
      put<u32>(c.actor, A_STATE, 4u);
    if (!g_calls.force_lift)
      assert(get<u32>(c.bsa, BSA_CUR_VERB) != ACTION_VERB_DROWN);
    bound = bound || g_calls.force_lift > 0;
    if (get<u32>(c.slot0, 0x4C) == ACTION_VERB_DROWN && !drown_entered) {
      assert(g_calls.ai_update == 1 && g_calls.last_ai_target == reinterpret_cast<uptr>(intseq_ctrl));
      assert(g_calls.saw_in_water && g_calls.saw_vflag_cleared);
      // The water contact is the saved one again, not the 100.0 used to trigger.
      assert(get<u16>(winfo, 0x1D0) == saved_1d0 && winfo[0x190] == 1u && get<f32>(winfo, 0x120) == saved_depth);
      assert(c.bsa[0x4B0u + verb_wait * 16u + 9u] == 0x0Au);
      drown_entered = true;
      c.fw[0] = c.safe[0] ? 0 : 1;  // the module's Enter
      c.safe[0] = 0;
      assert(c.fw[0] == 0);
      node_on(c, NODE_IN_WATER, 0.0f);
    } else if (drown_entered) {
      if (is_on(c, NODE_IN_WATER) && node_val(c, NODE_IN_WATER) >= 30.0f) {
        node_off(c, NODE_IN_WATER);
        node_on(c, NODE_LOOK, 0.0f);
      } else if (is_on(c, NODE_LOOK) && node_val(c, NODE_LOOK) >= 120.0f) {
        node_off(c, NODE_LOOK);
        node_on(c, NODE_JUMP, 0.0f);
        node_on(c, NODE_JUMP_AIR, 0.0f);
      }
    }
  }
  assert(done > 0 && bound && drown_entered);
  assert(g_calls.spawn == 0 && g_calls.last_lift_target == reinterpret_cast<uptr>(c.actor));
  assert(get<u32>(c.bsa, BSA_CUR_VERB) == ACTION_VERB_DROWN);
  assert(c.lwc[0] == 1);
  assert(node_val(c, NODE_JUMP) == 42.0f);
  assert(node_val(c, NODE_JUMP_AIR) == 2.0f);

  clear_post_load_jobs();
  st.clear();
  std::puts("PASS: held drowning Cucco mid-jump (InterruptSeq trigger + IsSafeLandedFromDrown=1 + LWC)");
}

}  // namespace

int main() {
  test_scene_actors();
  test_held_actor_and_cucco_state();
  test_cucco_drown_fade_respawn_timers();
  test_held_drowning_cucco_mid_jump();
  for (usize i = 0; i < kMemfileSlots; ++i)
    memfile_feature().clear_slot(i);
  std::printf("test_memfile_actors: all checks passed\n");
  return 0;
}
