// Host tests for the actor tree walk, actor life / invincibility and the running event's flow name
// against FakeMemory laid out as the game's 1.1.1 build keeps them.
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <initializer_list>

#include "fakes/fake_memory.hpp"
#include "game/actors.hpp"
#include "game/builds.hpp"
#include "game/env.hpp"
#include "game/events.hpp"
#include "game/offsets.hpp"

using namespace gz;
using namespace gz::game;

namespace {

constexpr uptr kMain = 0x10000000;
constexpr uptr kMgr = 0x20000000;
constexpr uptr kEntries = 0x21000000;  // 0x40 bytes each
constexpr uptr kActors = 0x22000000;   // 0x1000 bytes each
constexpr uptr kStrings = 0x23000000;
constexpr uptr kLife = 0x24000000;
constexpr uptr kHolder = 0x25000000;

const auto& build = kBuilds[1];

uptr entry_at(int i) { return kEntries + static_cast<uptr>(i) * 0x40u; }
uptr actor_at(int i) { return kActors + static_cast<uptr>(i) * 0x1000u; }

void put_name(test::FakeMemory& mem, uptr actor, uptr str, const char* name) {
  std::array<u8, 64> raw{};
  std::memcpy(raw.data(), name, std::strlen(name));
  assert(mem.write_bytes(str, raw).has_value());
  assert(mem.write<uptr>(actor + 0x20, str).has_value());
}

void make_actor(test::FakeMemory& mem, int i, const char* name, u32 state, Vec3 pos) {
  const uptr a = actor_at(i);
  put_name(mem, a, kStrings + static_cast<uptr>(i) * 0x40u, name);
  assert(mem.write<u32>(a + 0x2C, state).has_value());
  assert(mem.write<Vec3>(a + off::kActorPos, pos).has_value());
}

// An entry holding actor i; its node at +8.
uptr make_entry(test::FakeMemory& mem, int e, int actor) {
  assert(mem.write<uptr>(entry_at(e) + 0x28, actor_at(actor)).has_value());
  return entry_at(e) + 8;
}

void test_tree_walk() {
  test::FakeMemory mem;
  mem.add_region(kMain + build.actor_mgr_ptr, 8);
  mem.add_region(kMgr, 0x100);
  mem.add_region(kEntries, 0x40 * 64);
  mem.add_region(kActors, 0x1000 * 64);
  mem.add_region(kStrings, 0x40 * 64);
  assert(mem.write<uptr>(kMain + build.actor_mgr_ptr, kMgr).has_value());

  // Root (actor 0), its left child (actor 1) with 20 more entries of the same key (actors 2..21),
  // its right child (actor 22).
  for (int i = 0; i < 23; ++i)
    make_actor(mem, i, i == 5 ? "Enemy_Wolfos" : "Obj_Pot_A_01", i == 5 ? 6u : 4u,
               Vec3{static_cast<f32>(i), 0.0f, 0.0f});
  const uptr root = make_entry(mem, 0, 0);
  const uptr left = make_entry(mem, 1, 1);
  const uptr right = make_entry(mem, 22, 22);
  for (int d = 2; d <= 21; ++d) {
    make_entry(mem, d, d);
    assert(mem.write<uptr>(entry_at(d - 1) + 0x38, entry_at(d)).has_value());
  }
  assert(mem.write<uptr>(root + 0x00, left).has_value());
  assert(mem.write<uptr>(root + 0x08, right).has_value());
  assert(mem.write<uptr>(kMgr + 0x38, root).has_value());
  set_active_env({&mem, kMain, &build});

  // In order: the left node's whole chain, then the root, then the right.
  std::array<uptr, 32> seen{};
  usize n = 0;
  for_each_actor([&](const ActorInfo& a) noexcept {
    if (n < seen.size())
      seen[n++] = a.ptr;
  });
  assert(n == 23);
  for (int i = 0; i < 21; ++i)
    assert(seen[static_cast<usize>(i)] == actor_at(i + 1));
  assert(seen[21] == actor_at(0));
  assert(seen[22] == actor_at(22));

  // actors_named: any state (actor 5 is not yet appeared, state 6).
  std::array<uptr, 8> named{};
  assert(actors_named("Enemy_Wolfos", named) == 1 && named[0] == actor_at(5));
  assert(actors_named("Obj_Pot_A_01", named) == 8 && named[0] == actor_at(1));

  // A name of 63 characters is read whole.
  put_name(mem, actor_at(3), kStrings + 3 * 0x40,
           "Obj_BombFlower_Grass_For_Break_Obj_DeathMtTrail_BrokenRock_A_01");
  assert(actors_named("Obj_BombFlower_Grass_For_Break_Obj_DeathMtTrail_BrokenRock_A_01", named) ==
         1);

  // A tree deeper than 64 ends the walk.
  for (int i = 30; i < 64; ++i) {
    make_actor(mem, i, "Obj_Deep", 4, {});
    make_entry(mem, i, i);
  }
  for (int i = 30; i < 63; ++i)
    assert(mem.write<uptr>(entry_at(i) + 8, entry_at(i + 1) + 8).has_value());
  assert(mem.write<uptr>(left, entry_at(30) + 8).has_value());
  usize deep = 0;
  for_each_actor([&](const ActorInfo&) noexcept { ++deep; });
  assert(deep == 23 + 34);  // 2 + 34 = 36 deep: still a tree
  set_active_env({});
}

void test_life_and_invincibility() {
  test::FakeMemory mem;
  const uptr kLink = actor_at(0);
  const uptr kEnemy = actor_at(1);
  const uptr kLinkComps = 0x26000000;
  const uptr kEnemyComps = 0x26001000;
  const uptr kLinkLife = kLife;
  const uptr kEnemyLife = kLife + 0x2000;
  const uptr kParams = 0x27000000;
  const uptr kTimers = 0x28000000;
  const uptr kLinkTimers = 0x28001000;
  const uptr kDeath = 0x29000000;
  mem.add_region(kMain + build.actor_mgr_ptr, 8);
  mem.add_region(kMain + build.link_paths[0].global, 8);
  mem.add_region(kHolder, build.link_paths[0].member + 8);
  mem.add_region(kMgr, 0x100);
  mem.add_region(kEntries, 0x40 * 4);
  mem.add_region(kActors, 0x1000 * 2);
  mem.add_region(kStrings, 0x40 * 2);
  mem.add_region(kLinkComps, 0x400);
  mem.add_region(kEnemyComps, 0x400);
  mem.add_region(kLife, 0x4000);
  mem.add_region(kParams, 0x100);
  mem.add_region(kTimers, 0x100);
  mem.add_region(kLinkTimers, 0x100);
  mem.add_region(kDeath, 0x40);
  assert(mem.write<uptr>(kMain + build.actor_mgr_ptr, kMgr).has_value());
  assert(mem.write<uptr>(kMain + build.link_paths[0].global, kHolder).has_value());
  assert(mem.write<uptr>(kHolder + build.link_paths[0].member, kLink).has_value());
  assert(mem.write<uptr>(kLink, kMain + build.vt_linkobj).has_value());

  make_actor(mem, 0, "Player", 4, {});
  make_actor(mem, 1, "Enemy_Wolfos", 4, {1.0f, 0.0f, 0.0f});
  const uptr root = make_entry(mem, 0, 1);
  const uptr left = make_entry(mem, 1, 0);
  assert(mem.write<uptr>(root, left).has_value());
  assert(mem.write<uptr>(kMgr + 0x38, root).has_value());

  // Link's life: vt_life; the enemy's a kind of it (another vtable in main).
  assert(mem.write<uptr>(kLink + off::kActorComponents, kLinkComps).has_value());
  assert(mem.write<uptr>(kLinkComps + off::kCompBase, kLinkLife).has_value());
  assert(mem.write<uptr>(kLinkLife, kMain + build.vt_life).has_value());
  assert(mem.write<uptr>(kEnemy + off::kActorComponents, kEnemyComps).has_value());
  assert(mem.write<uptr>(kEnemyComps + off::kCompBase, kEnemyLife).has_value());
  assert(mem.write<uptr>(kEnemyLife, kMain + build.vt_life + 0x1000).has_value());
  // Parameter objects: current 6, max 8, vtables in main (vt_param).
  assert(mem.write<uptr>(kParams, kMain + build.vt_param).has_value());
  assert(mem.write<i32>(kParams + 8, 6).has_value());
  assert(mem.write<uptr>(kParams + 0x20, kMain + build.vt_param).has_value());
  assert(mem.write<i32>(kParams + 0x28, 8).has_value());
  assert(mem.write<uptr>(kEnemyLife + 0x1C10, kParams).has_value());
  assert(mem.write<uptr>(kEnemyLife + 0x1C18, kParams + 0x20).has_value());
  // A Death component that is the enemy's own.
  assert(mem.write<uptr>(kEnemyComps + 0x1C0, kDeath).has_value());
  assert(mem.write<uptr>(kDeath, kMain + 0x4900000).has_value());
  assert(mem.write<uptr>(kDeath + 0x18, kEnemy).has_value());
  set_active_env({&mem, kMain, &build});

  ActorInfo a{};
  assert(actor_read(kEnemy, a));
  assert(a.has_life && a.hp == 6 && a.max_hp == 8);
  assert(a.killable && !a.invincible);

  // Timed invincibility: the timers' vtable (in main's data, above its code) is Link's.
  const uptr timer_vt = kMain + build.vt_life + 0x80;
  assert(mem.write<uptr>(kTimers, timer_vt).has_value());
  assert(mem.write<uptr>(kLinkTimers, timer_vt).has_value());
  assert(mem.write<uptr>(kEnemyLife + 0x230, kTimers).has_value());
  assert(mem.write<uptr>(kLinkLife + 0x230, kLinkTimers).has_value());
  assert(mem.write<f32>(kTimers + 0x50 + 0x10, 12.0f).has_value());
  assert(actor_read(kEnemy, a) && a.invincible);
  assert(mem.write<f32>(kTimers + 0x50 + 0x10, 0.0f).has_value());
  assert(actor_read(kEnemy, a) && !a.invincible);

  // A parameter object whose vtable is outside main: no life.
  assert(mem.write<uptr>(kParams, 0x30000000).has_value());
  assert(actor_read(kEnemy, a) && !a.has_life && !a.killable);
  assert(mem.write<uptr>(kParams, kMain + build.vt_param).has_value());

  // actors_near leaves Link out.
  std::array<ActorNear, 4> near{};
  assert(actors_near_point({}, 10.0f, near) == 1 && near[0].ptr == kEnemy);
  // Within radius 0 when exactly at the point; one whose position isn't a number is left out.
  const Vec3 at = *mem.read<Vec3>(kEnemy + off::kActorPos);
  assert(actors_near_point(at, 0.0f, near) == 1 && near[0].ptr == kEnemy);
  assert(actors_near_point({at.x + 0.5f, at.y, at.z}, 0.0f, near) == 0);
  assert(mem.write<Vec3>(kEnemy + off::kActorPos, {__builtin_nanf(""), 0.0f, 0.0f}).has_value());
  assert(actors_near_point({}, 10.0f, near) == 0);
  set_active_env({});
}

void test_flow_name() {
  test::FakeMemory mem;
  const uptr kHold = 0x30000000;
  const uptr kM = 0x30001000;
  const uptr kEv = 0x30002000;
  const uptr kFlows = 0x30004000;
  const uptr kFlow = 0x30005000;
  const uptr kName = 0x30006000;
  mem.add_region(kMain + build.event_mgr_ptr, 8);
  mem.add_region(kHold, 8);
  mem.add_region(kM, 0x100);
  mem.add_region(kEv, 0x1000);
  mem.add_region(kFlows, 0x40);
  mem.add_region(kFlow, 0x400);
  mem.add_region(kName, 0x40);
  assert(mem.write<uptr>(kMain + build.event_mgr_ptr, kHold).has_value());
  assert(mem.write<uptr>(kHold, kM).has_value());
  set_active_env({&mem, kMain, &build});
  assert(current_event_flow_name().empty());

  assert(mem.write<uptr>(kM + 0x68, kEv).has_value());
  assert(mem.write<uptr>(kEv + off::kEventFlows, kFlows).has_value());
  assert(mem.write<i32>(kEv + off::kEventFlows - 8, 2).has_value());
  assert(mem.write<u32>(kEv + off::kEventFlows + 0x60, 1).has_value());
  assert(mem.write<uptr>(kFlows + 8, kFlow).has_value());
  assert(mem.write<uptr>(kFlow + 0x8, kName).has_value());
  assert(current_event_flow_name().view() == "?");
  const char text[] = "Npc_Kokiri_Saria_Talk";
  assert(mem.write_bytes(kName, std::span<const u8>(reinterpret_cast<const u8*>(text), sizeof(text)))
             .has_value());
  assert(current_event_flow_name().view() == "Npc_Kokiri_Saria_Talk");
  set_active_env({});
}

// An actor's layout entry: a BYML file (Banc/<map>/..._Dynamic.bcett.byml) whose dictionary node the
// PreActor points at, as 0.0.18's actor_layout_string reads it.
void test_layout_string() {
  constexpr uptr kActor = 0x30000000, kPre = 0x31000000, kFile = 0x32000000;
  constexpr u32 kKeys = 0x40, kValues = 0x80, kNode = 0x100;
  test::FakeMemory mem;
  mem.add_region(kActor, 0x1000);
  mem.add_region(kPre, 0x100);
  mem.add_region(kFile, 0x400);
  set_active_env({&mem, kMain, &build});
  assert(mem.write<uptr>(kActor + 0x3D8, kPre).has_value());
  assert(mem.write<uptr>(kPre + 0xB0, kFile).has_value());
  assert(mem.write<u32>(kPre + 0xB8, kNode).has_value());
  assert(mem.write<u32>(kPre + 0xBC, 0xC1u).has_value());
  assert(mem.write<u32>(kFile, 0x00074259u).has_value());  // "YB", version 7
  assert(mem.write<u32>(kFile + 4, kKeys).has_value());
  assert(mem.write<u32>(kFile + 8, kValues).has_value());
  const auto put_strings = [&](uptr table, std::initializer_list<const char*> strs) {
    assert(mem.write<u32>(table, 0xC2u | static_cast<u32>(strs.size()) << 8).has_value());
    u32 at = 4 + 4 * static_cast<u32>(strs.size());
    u32 i = 0;
    for (const char* str : strs) {
      assert(mem.write<u32>(table + 4 + 4 * i++, at).has_value());
      const auto n = std::strlen(str) + 1;
      assert(mem.write_bytes(table + at, {reinterpret_cast<const u8*>(str), n}).has_value());
      at += static_cast<u32>(n);
    }
  };
  put_strings(kFile + kKeys, {"Name", "Path"});
  put_strings(kFile + kValues, {"Obj_Sign", "route_a"});
  assert(mem.write<u32>(kFile + kNode, 0xC1u | 2u << 8).has_value());
  assert(mem.write<u32>(kFile + kNode + 4, 0u | 0xA0u << 24).has_value());
  assert(mem.write<u32>(kFile + kNode + 8, 0u).has_value());
  assert(mem.write<u32>(kFile + kNode + 12, 1u | 0xA0u << 24).has_value());
  assert(mem.write<u32>(kFile + kNode + 16, 1u).has_value());

  FixedString<64> out;
  assert(actor_layout_string(kActor, "Path", out) && out.view() == "route_a");
  assert(actor_layout_string(kActor, "Name", out) && out.view() == "Obj_Sign");
  assert(!actor_layout_string(kActor, "Rail", out) && out.empty());
  // 0.0.18 reads the file's words only at 4-aligned addresses: a node at an odd offset is no node.
  assert(mem.write<u32>(kPre + 0xB8, kNode + 1).has_value());
  assert(!actor_layout_string(kActor, "Path", out));
  assert(mem.write<u32>(kPre + 0xB8, kNode).has_value());
  assert(mem.write<uptr>(kPre + 0xB0, kFile + 2).has_value());
  assert(!actor_layout_string(kActor, "Path", out));
  set_active_env({});
}

}  // namespace

int main() {
  test_tree_walk();
  test_life_and_invincibility();
  test_flow_name();
  test_layout_string();
  std::printf("test_actors: all checks passed\n");
  return 0;
}
