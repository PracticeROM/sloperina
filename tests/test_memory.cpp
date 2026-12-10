#include <cassert>
#include <cstdio>

#include "fakes/fake_memory.hpp"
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

  // Unaligned read rejected.
  GamePtr<u32> unaligned(&mem, 0x10012);
  auto bad_align = unaligned.read();
  assert(!bad_align.has_value() && bad_align.error() == MemError::Unaligned);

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
