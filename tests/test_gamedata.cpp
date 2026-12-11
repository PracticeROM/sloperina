#include <cassert>
#include <cstdio>

#include "fakes/fake_memory.hpp"
#include "game/builds.hpp"
#include "game/gamedata.hpp"
#include "game/patch_abi.hpp"

using namespace gz;
using namespace gz::game;

int main() {
  test::FakeMemory mem;
  // 1.0.0, reading Int values directly (the game's GetInt can't run on the host).
  BuildOffsets build = kBuilds[0];
  build.gd_getint = std::nullopt;
  const uptr kMain = 0x10000000;
  const uptr kMgrHolder = kMain + build.gd_mgr_ptr;
  const uptr kMgr = 0x20000000;
  const uptr kIntTable = 0x20010000;
  const uptr kIntObjs = 0x20020000;
  const uptr kStrTable = 0x20030000;
  const uptr kStrObjs = 0x20040000;
  const uptr kStrBuf = 0x20050000;

  mem.add_region(kMgrHolder, 0x100);
  mem.add_region(kMgr, 0x1000);
  mem.add_region(kIntTable, 0x1000);
  mem.add_region(kIntObjs, 0x1000);
  mem.add_region(kStrTable, 0x1000);
  mem.add_region(kStrObjs, 0x1000);
  mem.add_region(kStrBuf, 0x1000);

  // Wire GameDataMgr pointer chain.
  assert(mem.write<uptr>(kMgrHolder, kMgrHolder + 0x10).has_value());
  assert(mem.write<uptr>(kMgrHolder + 0x10, kMgr).has_value());

  // Set up Int type entry with 1 field (PlayerStatus.CurrentRupee) at index 2.
  const u32 table_size = 16;
  const GdTypeEntry int_type{
      .vtable = 0,
      .count = 4,
      .pad_0c = 0,
      .objects = kIntObjs,
      .table = kIntTable,
      .pad_20 = 0,
      .table_size = table_size,
  };
  assert(mem.write<GdTypeEntry>(kMgr + kGdIntType, int_type).has_value());
  const u32 slot = field::kRupees % table_size;
  assert(mem.write<u32>(kIntTable + slot * 8u, field::kRupees).has_value());
  assert(mem.write<u32>(kIntTable + slot * 8u + 4u, 2u).has_value());  // object index 2
  assert(mem.write<i32>(kIntObjs + 2u * 0x28u + 0x1Cu, 500).has_value());

  // Set up String64 type entry with kCurrentMap at index 1.
  const GdTypeEntry str_type{
      .vtable = 0,
      .count = 4,
      .pad_0c = 0,
      .objects = kStrObjs,
      .table = kStrTable,
      .pad_20 = 0,
      .table_size = table_size,
  };
  assert(mem.write<GdTypeEntry>(kMgr + kGdStringType, str_type).has_value());
  const u32 str_slot = field::kCurrentMap % table_size;
  assert(mem.write<u32>(kStrTable + str_slot * 8u, field::kCurrentMap).has_value());
  assert(mem.write<u32>(kStrTable + str_slot * 8u + 4u, 1u).has_value());
  assert(mem.write<uptr>(kStrObjs + 1u * kStrStride + kStrValue, kStrBuf).has_value());
  const char init_map[] = "KokiriForest";
  assert(mem.write_bytes(kStrBuf, {reinterpret_cast<const u8*>(init_map), sizeof(init_map)}).has_value());

  GameData gd(mem, kMain, build);
  // Not ready (nor readable) until the first Int object carries the game's Int field vtable.
  assert(!gd.ready());
  assert(!gd.get_int(field::kRupees).has_value());
  assert(mem.write<uptr>(kIntObjs, kMain + build.vt_int_field).has_value());
  assert(gd.ready());
  static_assert(field::kRupees.hash == 0xA77921D7u);  // murmur3("PlayerStatus.CurrentRupee")
  static_assert(field::kEquipOcarina.hash == "PlayerStatus.EquipOcarina"_mmh3);

  // Int read & poke.
  auto rupees = gd.get_int(field::kRupees);
  assert(rupees.has_value() && *rupees == 500);
  assert(gd.poke_int(field::kRupees, 999));
  assert(gd.get_int(field::kRupees) == 999);
  assert(mem.read<i32>(kIntObjs + 2u * 0x28u + 0x20u) == 999);  // shadow copy updated too

  // Missing field returns nullopt.
  assert(!gd.get_int(0x12345678u).has_value());

  // String64 read & write.
  auto map = gd.get_str(field::kCurrentMap);
  assert(map.has_value() && *map == "KokiriForest");
  assert(gd.set_str(field::kCurrentMap, "HyruleField"));
  auto map2 = gd.get_str(field::kCurrentMap);
  assert(map2.has_value() && *map2 == "HyruleField");

  std::printf("test_gamedata: all checks passed\n");
  return 0;
}
