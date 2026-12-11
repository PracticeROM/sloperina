#include <array>
#include <cassert>
#include <cstdio>

#include "fakes/fake_memory.hpp"
#include "game/env.hpp"
#include "platform/memory.hpp"

using namespace gz;
using namespace gz::platform;

int main() {
  test::FakeMemory mem;
  mem.add_region(0x10000, 0x1000, static_cast<u32>(MemPerm::ReadWrite));
  mem.add_region(0x20000, 0x1000, static_cast<u32>(MemPerm::Read));  // read-only

  // Basic read/write through GamePtr<T>.
  GamePtr<u32> p(&mem, 0x10010);
  assert(p.valid());
  assert(p.write(0xDEADBEEFu).has_value());
  auto v = p.read();
  assert(v.has_value() && *v == 0xDEADBEEFu);

  // Typed reads and writes take any byte address, as a load in C does: the game packs some of its
  // data. The ground map's node words, for one, sit at odd addresses.
  const std::array<u8, 9> packed = {0xAA, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
  assert(mem.write_bytes(0x10041, packed).has_value());
  auto odd = GamePtr<u32>(&mem, 0x10042).read();
  assert(odd.has_value() && *odd == 0x04030201u);
  assert(game::read_opt<u32>(&mem, 0x10043) == 0x05040302u);
  assert(game::read_or<u16>(&mem, 0x10045) == 0x0504u);
  assert(game::read_opt<u64>(&mem, 0x10042) == 0x0807060504030201ull);
  assert(mem.write<u32>(0x10051, 0xDEADBEEFu).has_value());
  assert(mem.read<u32>(0x10051).value_or(0) == 0xDEADBEEFu);
  assert(!mem.read<u32>(0x10FFE).has_value());  // runs past the region

  // A pointer is read only 8-aligned (0.0.18's sys_ptr), whichever way it is reached.
  assert(mem.write<uptr>(0x10060, 0x10200).has_value());
  assert(mem.read_ptr(0x10060).value_or(0) == 0x10200u);
  const auto bad_ptr = mem.read_ptr(0x10064);
  assert(!bad_ptr.has_value() && bad_ptr.error() == MemError::Unaligned);
  assert(game::read_ptr(&mem, 0x10064) == 0);
  assert(!GamePtr<void>(&mem, 0x10000).follow(0x64).has_value());
  const game::GameEnv env{&mem, 0x10000, nullptr};
  assert(env.read_ptr(0x10060) == 0x10200u && env.read_ptr(0x10061) == 0);
  assert(!env.follow(0x10000, {0x61}).has_value());

  // Write to read-only region rejected.
  GamePtr<u32> ro(&mem, 0x20000);
  assert(ro.read().has_value());
  assert(!ro.write(123u).has_value());

  // Pointer chain follow: [0x10100 + 0x10] -> 0x10200 -> u32(0x42)
  assert(mem.write<uptr>(0x10110, 0x10200).has_value());
  assert(mem.write<u32>(0x10200, 0x42u).has_value());

  GamePtr<void> root(&mem, 0x10100);
  auto target = root.follow<u32>(0x10);
  assert(target.has_value());
  auto val = target->read();
  assert(val.has_value() && *val == 0x42u);

  // Null pointer chain fails cleanly.
  assert(mem.write<uptr>(0x10118, 0).has_value());
  auto null_follow = root.follow<u32>(0x18);
  assert(!null_follow.has_value() && null_follow.error() == MemError::NullOrLow);

  std::printf("test_memory: all checks passed\n");
  return 0;
}
