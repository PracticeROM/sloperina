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

  // String64: only a buffer of 64 bytes or more (the capacity after the text pointer), as the
  // game's GetString64 leaves it.
  assert(!gd.get_str(field::kCurrentMap).has_value());
  assert(!gd.set_str(field::kCurrentMap, "HyruleField"));
  assert(mem.write<u32>(kStrObjs + 1u * kStrStride + kStrValue + 8u, 32u).has_value());
  assert(!gd.get_str(field::kCurrentMap).has_value());
  assert(mem.write<u32>(kStrObjs + 1u * kStrStride + kStrValue + 8u, 64u).has_value());

  // String64 read & write.
  auto map = gd.get_str(field::kCurrentMap);
  assert(map.has_value() && *map == "KokiriForest");
  assert(gd.set_str(field::kCurrentMap, "HyruleField"));
  auto map2 = gd.get_str(field::kCurrentMap);
  assert(map2.has_value() && *map2 == "HyruleField");

  // Text that isn't writable for 64 bytes: refused.
  const uptr kRoBuf = 0x20060000;
  mem.add_region(kRoBuf, 0x100, static_cast<u32>(platform::MemPerm::Read));
  assert(mem.write<uptr>(kStrObjs + 1u * kStrStride + kStrValue, kRoBuf).has_value());
  assert(!gd.get_str(field::kCurrentMap).has_value() && !gd.set_str(field::kCurrentMap, "X"));
  assert(mem.write<uptr>(kStrObjs + 1u * kStrStride + kStrValue, kStrBuf).has_value());

  // Vec3: written (and its shadow) only into a writable table whose objects share one vtable.
  const uptr kVecTable = 0x20070000;
  const uptr kVecObjs = 0x20080000;
  mem.add_region(kVecTable, 0x1000);
  mem.add_region(kVecObjs, 0x1000);
  const auto vlay = GameData::layout(GdKind::Vec3);
  const GdTypeEntry vec_type{
      .vtable = 0, .count = 2, .pad_0c = 0, .objects = kVecObjs, .table = kVecTable, .pad_20 = 0,
      .table_size = table_size};
  assert(mem.write<GdTypeEntry>(kMgr + kGdVec3Type, vec_type).has_value());
  constexpr u32 kPos = "PlayerStatus.SavePos"_mmh3;
  assert(mem.write<u32>(kVecTable + (kPos % table_size) * 8u, kPos).has_value());
  assert(mem.write<u32>(kVecTable + (kPos % table_size) * 8u + 4u, 1u).has_value());
  assert(mem.write<uptr>(kVecObjs, 0x1111).has_value());
  assert(mem.write<uptr>(kVecObjs + vlay.stride, 0x2222).has_value());
  assert(!gd.set_vec3(kPos, Vec3{1, 2, 3}));
  assert(mem.write<uptr>(kVecObjs + vlay.stride, 0x1111).has_value());
  assert(gd.set_vec3(kPos, Vec3{1, 2, 3}));
  const auto v = gd.get_vec3(kPos);
  assert(v.has_value() && v->y == 2.0f);
  assert(mem.read<f32>(kVecObjs + vlay.stride + vlay.value_off + 12u + 4u) == 2.0f);  // shadow

  std::printf("test_gamedata: all checks passed\n");
  return 0;
}
