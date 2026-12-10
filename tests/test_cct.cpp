// Host unit tests for Layer 2 phive/CCT, pause_mgr and nav_state against FakeMemory.
#include <array>
#include <cassert>
#include <cstdio>

#include "core/string.hpp"
#include "fakes/fake_memory.hpp"
#include "game/builds.hpp"
#include "game/env.hpp"
#include "game/nav_state.hpp"
#include "game/pause_mgr.hpp"
#include "game/phive.hpp"

using namespace gz;
using namespace gz::game;

namespace {

test::FakeMemory* g_mem = nullptr;
int g_no_hit_calls = 0;
int g_set_pos_calls = 0;
int g_set_vel_calls = 0;
Vec3 g_last_pos{};
Vec3 g_last_vel{};

void mock_force_no_hit(uptr body, bool enable) noexcept {
  ++g_no_hit_calls;
  auto flags = g_mem->read<u64>(body + 0x70).value_or(0);
  if (enable)
    flags |= (1ull << 11);
  else
    flags &= ~(1ull << 11);
  (void)g_mem->write<u64>(body + 0x70, flags);
}

void mock_set_pos(uptr /*prop*/, const Vec3* pos) noexcept {
  ++g_set_pos_calls;
  g_last_pos = *pos;
}

void mock_set_vel(uptr body, const Vec3* vel) noexcept {
  ++g_set_vel_calls;
  g_last_vel = *vel;
  (void)g_mem->write<Vec3>(body + 0xE0, *vel);
}

void test_cct_and_phive() {
  test::FakeMemory mem;
  g_mem = &mem;
  const auto& build = kBuilds[1];
  const uptr kMain = 0x10000000;
  const uptr kHolder = 0x20000000;
  const uptr kActor = 0x20010000;
  const uptr kComps = 0x20020000;
  const uptr kPhys = 0x20030000;
  const uptr kP1 = 0x20040000;
  const uptr kP2 = 0x20050000;
  const uptr kProp = 0x20060000;
  const uptr kBody1 = 0x20070000;
  const uptr kBody2 = 0x20080000;
  const uptr kLists = 0x20090000;
  const uptr kEntries = 0x200A0000;
  const uptr kResults = 0x200B0000;
  const uptr kRes0 = 0x200C0000;
  const uptr kPlayer = 0x200D0000;
  const uptr kBase = 0x200E0000;

  mem.add_region(kMain + build.link_paths[0].global, 0x100);
  mem.add_region(kHolder, build.link_paths[0].member + 0x100);
  mem.add_region(kActor, 0x400);
  mem.add_region(kComps, 0x400);
  mem.add_region(kPhys, 0x100);
  mem.add_region(kP1, 0x100);
  mem.add_region(kP2, 0x100);
  mem.add_region(kProp, 0x100);
  mem.add_region(kBody1, 0x400);
  mem.add_region(kBody2, 0x400);
  mem.add_region(kLists, 0x100);
  mem.add_region(kEntries, 0x100);
  mem.add_region(kResults, 0x100);
  mem.add_region(kRes0, 0x100);
  mem.add_region(kPlayer, 0x1A00);
  mem.add_region(kBase, 0x1A00);

  // Wire Link actor & CCT pointer chain.
  assert(mem.write<uptr>(kMain + build.link_paths[0].global, kHolder).has_value());
  assert(mem.write<uptr>(kHolder + build.link_paths[0].member, kActor).has_value());
  assert(mem.write<uptr>(kActor, kMain + build.vt_linkobj).has_value());
  assert(mem.write<f32>(kActor + 0x320, 42.5f).has_value());
  assert(mem.write<uptr>(kActor + 0x270, kComps).has_value());
  assert(mem.write<uptr>(kComps + 0x50, kPhys).has_value());
  assert(mem.write<uptr>(kComps + 0x358, kPlayer).has_value());
  assert(mem.write<uptr>(kComps + 0x2B8, kBase).has_value());
  assert(mem.write<uptr>(kPlayer + 0x18, kActor).has_value());
  assert(mem.write<uptr>(kBase + 0x1340, kActor).has_value());

  assert(mem.write<uptr>(kPhys + 0x20, kP1).has_value());
  assert(mem.write<uptr>(kP1 + 0x10, kP2).has_value());
  assert(mem.write<uptr>(kP2 + 0x08, kProp).has_value());
  assert(mem.write<uptr>(kProp, kMain + build.vt_cct_property).has_value());
  assert(mem.write<uptr>(kProp + 0x20, kBody1).has_value());
  assert(mem.write<uptr>(kProp + 0x48, kResults).has_value());
  assert(mem.write<uptr>(kProp + 0x58, kLists).has_value());
  assert(mem.write<uptr>(kBody1, kMain + build.vt_cct_body).has_value());
  assert(mem.write<uptr>(kBody2, kMain + build.vt_cct_body).has_value());
  assert(mem.write<Vec3>(kBody1 + 0xE0, Vec3{1.0f, -9.8f, 2.0f}).has_value());

  // Attached-body list (2 stance bodies).
  assert(mem.write<u32>(kLists + 0x10, 2u).has_value());
  assert(mem.write<uptr>(kLists + 0x18, kEntries).has_value());
  assert(mem.write<uptr>(kEntries, kBody1).has_value());
  assert(mem.write<uptr>(kEntries + 8, kBody2).has_value());

  // Grounded state (slot 0 -> state 0 = supported).
  assert(mem.write<u32>(kResults + 0x58, 0u).has_value());
  assert(mem.write<uptr>(kResults + 0x40, kRes0).has_value());
  assert(mem.write<u32>(kRes0 + 0x10, 0u).has_value());

  const CctTestHooks hooks{
      .force_no_hit = &mock_force_no_hit,
      .set_position = &mock_set_pos,
      .set_velocity = &mock_set_vel,
      .set_rotation = nullptr,
  };
  cct_set_test_hooks(&hooks);
  cct_reset_state_for_test();
  set_active_env({&mem, kMain, &build});

  // Ground & velocity queries.
  auto on_g = cct_on_ground(kActor);
  assert(on_g.has_value() && *on_g);
  auto vel = cct_velocity(kActor);
  assert(vel.has_value() && vel->y < -9.0f);
  assert(cct_reset_vertical_velocity(kActor));
  assert(g_set_vel_calls == 1 && g_last_vel.y == 0.0f && g_last_vel.x == 1.0f);

  // Clear fall distance writes actor Y (42.5) into fall origins and zeros fall delta.
  assert(cct_clear_fall_distance(kActor));
  assert(mem.read<f32>(kPlayer + 0x18D4).value_or(0.0f) == 42.5f);
  assert(mem.read<f32>(kPlayer + 0x190C).value_or(1.0f) == 0.0f);
  assert(mem.read<f32>(kBase + 0x1898).value_or(0.0f) == 42.5f);

  // Noclip begin -> move -> stance body switch -> end restores both bodies.
  assert(!cct_noclip_active());
  assert(cct_noclip_begin());
  assert(cct_noclip_active());
  assert(g_no_hit_calls == 1);
  assert(cct_noclip_move(Vec3{10.0f, 20.0f, 30.0f}));
  assert(g_set_pos_calls == 1 && g_last_pos.y == 20.0f);

  // Simulate stance switch to kBody2.
  assert(mem.write<uptr>(kProp + 0x20, kBody2).has_value());
  assert(cct_noclip_move(Vec3{11.0f, 21.0f, 31.0f}));
  assert(g_no_hit_calls == 2);  // followed kBody2

  cct_noclip_end();
  assert(!cct_noclip_active());
  assert((mem.read<u64>(kBody1 + 0x70).value_or(0) & (1ull << 11)) == 0);
  assert((mem.read<u64>(kBody2 + 0x70).value_or(0) & (1ull << 11)) == 0);

  cct_set_test_hooks(nullptr);
  set_active_env({});
}

void test_pause_mgr() {
  test::FakeMemory mem;
  const auto& build = kBuilds[1];
  const uptr kMain = 0x10000000;
  const uptr kMgr = 0x30000000;
  const uptr kTable = 0x30010000;

  mem.add_region(kMain + build.pause_mgr_ptr, 0x100);
  mem.add_region(kMgr, 0x100);
  mem.add_region(kTable, 20 * 0x20);

  assert(mem.write<uptr>(kMain + build.pause_mgr_ptr, kMgr).has_value());
  assert(mem.write<u64>(kMgr, 20ull).has_value());
  assert(mem.write<uptr>(kMgr + 8, kTable).has_value());

  // Populate 20 strictly sorted IDs containing kPauseDebug and kPauseGame.
  std::array<u32, 20> ids{};
  for (usize i = 0; i < 20; ++i)
    ids[i] = static_cast<u32>(0x10000000u + i * 0x05000000u);
  ids[5] = kPauseDebug;  // 0x2D67E2DA
  ids[18] = kPauseGame;  // 0xBA597383
  ids[19] = 0xFBAD2D6Au;
  for (usize i = 0; i < 20; ++i) {
    const uptr e = kTable + i * 0x20;
    assert(mem.write<u32>(e + 0x08, ids[i]).has_value());
    assert(mem.write<u32>(e + 0x0C, 0x10u).has_value());
    assert(mem.write<u32>(e + 0x10, 0x20u).has_value());
    assert(mem.write<u32>(e + 0x14, 0x01u).has_value());
  }

  set_active_env({&mem, kMain, &build});
  assert(pause_id("0xBA597383") == kPauseGame);
  assert(pause_count(kPauseDebug).value_or(-1) == 0);
  assert(pause_freeze(true));
  assert(pause_count(kPauseDebug).value_or(-1) == 1);
  // Third mask word has 0x01 | 0x02 = 0x03 propagated to mgr+0x38.
  assert(mem.read<u32>(kMgr + 0x38).value_or(0) == 0x03u);
  assert(pause_freeze(false));
  assert(pause_count(kPauseDebug).value_or(-1) == 0);
  assert(mem.read<u32>(kMgr + 0x38).value_or(1) == 0u);
  set_active_env({});
}

}  // namespace

int main() {
  test_cct_and_phive();
  test_pause_mgr();
  std::printf("test_cct: all checks passed\n");
  return 0;
}
