#include <cassert>
#include <cstdio>

#include "core/string.hpp"
#include "fakes/fake_memory.hpp"
#include "game/builds.hpp"
#include "game/env.hpp"
#include "game/safety_mgr.hpp"

using namespace gz;
using namespace gz::game;

int main() {
  test::FakeMemory mem;
  const auto& build = kBuilds[1];  // 1.1.1
  const uptr kMain = 0x10000000;
  const uptr kSceneMgr = 0x20000000;
  const uptr kScene = 0x20008000;
  const uptr kCompArr = 0x20010000;
  const uptr kSafety = 0x20020000;

  // Missing regions -> clean nullopt.
  assert(!read_safety_state(mem, kMain, build).has_value());

  mem.add_region(kMain + build.scene_mgr_ptr, 0x100);
  mem.add_region(kSceneMgr, 0x240);
  mem.add_region(kScene, 0x100);
  mem.add_region(kCompArr, 0x400);
  mem.add_region(kSafety, 0x100);

  assert(mem.write<uptr>(kMain + build.scene_mgr_ptr, kSceneMgr).has_value());
  assert(mem.write<uptr>(kSceneMgr + 0x1F0, kScene).has_value());
  assert(mem.write<u32>(kScene + 0x50, 32u).has_value());
  assert(mem.write<uptr>(kScene + 0x58, kCompArr).has_value());
  assert(mem.write<uptr>(kCompArr + 28u * 8u, kSafety).has_value());
  assert(mem.write<uptr>(kSafety, kMain + build.vt_safety_mgr).has_value());
  const u16 raw_flags = static_cast<u16>(std::to_underlying(SafetyFlag::Active) |
                                         std::to_underlying(SafetyFlag::DisableSave) |
                                         std::to_underlying(SafetyFlag::DisableWarp));
  assert(mem.write<u32>(kSafety + 0x50, raw_flags).has_value());
  assert(mem.write<u32>(kSafety + 0x54, 0xFAE899F0u).has_value());  // MiniGame_TimeStop

  auto st = read_safety_state(mem, kMain, build);
  assert(st.has_value());
  assert(st->manager == kSafety);
  assert(st->name_hash == 0xFAE899F0u);
  assert(st->flags.has(SafetyFlag::Active));
  assert(st->flags.has(SafetyFlag::DisableSave));
  assert(st->flags.has(SafetyFlag::DisableWarp));
  assert(!st->flags.has(SafetyFlag::DisableTime));

  assert(safety_setting_name(st->name_hash) == "MiniGame_TimeStop");
  assert(safety_setting_name(0x12345678u).empty());

  FixedString<64> txt;
  auto sink = txt.sink();
  safety_flags_text(st->flags, sink);
  assert(txt.view() == "on save warp");

  txt.clear();
  auto sink2 = txt.sink();
  safety_flags_text(SafetyFlags{}, sink2);
  assert(txt.view() == "0");

  // Also test active_env() wrappers.
  set_active_env({&mem, kMain, &build});
  auto addrs = safety_addresses();
  assert(addrs.has_value());
  assert(addrs->flags_addr == kSafety + 0x50);
  assert(addrs->name_hash_addr == kSafety + 0x54);
  set_active_env({});

  std::printf("test_safety: all checks passed\n");
  return 0;
}
