// Exercise the real scene traversal and save unlock against synthetic guest memory.
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

#include "game/builds.hpp"
#include "game/env.hpp"
#include "game/safety_mgr.hpp"

using namespace gz;
using game::SaveUnlock;

namespace {
constexpr uptr kBase = 0x7100000000ull;
constexpr uptr kSceneMgr = 0x2000, kScene = 0x3000, kTable = 0x4000, kMgr = 0x5000;
constexpr uptr kFlags = kMgr + 0x50;

class Guest final : public platform::IMemory {
 public:
  explicit Guest(const game::BuildOffsets& build, u32 slot) : global(kBase + build.scene_mgr_ptr) {
    put(kSceneMgr + 0x1f0, kScene);
    put(kScene + 0x50, u32{30});
    put(kScene + 0x58, kTable);
    put(kTable + slot * sizeof(uptr), kMgr);
    put(kMgr, kBase + build.vt_safety_mgr);
    put(kFlags + 2, u16{0xdead});
    put(kMgr + 0x54, u32{0x900ca0a5});
  }
  template <typename T> void put(uptr address, T value) {
    std::memcpy(data.data() + address, &value, sizeof(value));
  }
  void begin_frame() noexcept override {}
  bool is_mapped(uptr a, usize n, platform::MemPerms) noexcept override {
    return (a == global && n == sizeof(uptr)) || (a < data.size() && n <= data.size() - a);
  }
  Result<void, platform::MemError> read_bytes(uptr a, std::span<u8> out) noexcept override {
    if (!is_mapped(a, out.size(), platform::MemPerm::Read) || (fail_read && a == kFlags))
      return Err(platform::MemError::Unmapped);
    if (a == global) {
      std::memcpy(out.data(), &kSceneMgr, sizeof(uptr));
    } else {
      std::memcpy(out.data(), data.data() + a, out.size());
      if (swap_scene && a == kFlags)
        put(kSceneMgr + 0x1f0, uptr{0});
    }
    return {};
  }
  Result<void, platform::MemError> write_bytes(uptr a, std::span<const u8> in) noexcept override {
    ++writes;
    assert(a == kFlags && in.size() == sizeof(u16));
    if (deny)
      return Err(platform::MemError::NoPermission);
    if (!ignore)
      std::memcpy(data.data() + a, in.data(), in.size());
    return {};
  }
  uptr global;
  std::array<u8, 0x5100> data{};
  unsigned writes = 0;
  bool deny = false, ignore = false, fail_read = false, swap_scene = false;
};

void check(const game::BuildOffsets& build, u32 slot) {
  Guest guest(build, slot);
  game::set_active_env({&guest, kBase, &build});
  for (u32 i = 0; i < 65536; ++i) {
    guest.put(kFlags, static_cast<u16>(i));
    guest.writes = 0;
    const bool locked = (i & 0x48u) == 0x48u;
    assert(game::unlock_saving() == (locked ? SaveUnlock::Cleared : SaveUnlock::NoLock));
    assert(guest.writes == (locked ? 1u : 0u));
    assert(guest.read<u16>(kFlags).value() == (locked ? i & ~0x40u : i));
    assert(game::unlock_saving() == SaveUnlock::NoLock);
    assert(guest.writes == (locked ? 1u : 0u));
  }
  assert(guest.read<u16>(kFlags + 2).value() == 0xdead);
  assert(guest.read<u32>(kMgr + 0x54).value() == 0x900ca0a5);
  guest.put(kFlags, u16{0x14c8});
  guest.deny = true;
  assert(game::unlock_saving() == SaveUnlock::WriteFailed);
  guest.deny = false;
  guest.ignore = true;
  assert(game::unlock_saving() == SaveUnlock::Unconfirmed);
  guest.ignore = false;
  guest.writes = 0;
  guest.fail_read = true;
  assert(game::unlock_saving() == SaveUnlock::Unavailable);
  guest.fail_read = false;
  guest.swap_scene = true;
  assert(game::unlock_saving() == SaveUnlock::Unavailable);
  guest.swap_scene = false;
  guest.put(kSceneMgr + 0x1f0, kScene);
  guest.put(kMgr, uptr{0x1234});
  assert(game::unlock_saving() == SaveUnlock::Unavailable);
  assert(guest.writes == 0);
  game::set_active_env({});
}
}  // namespace

int main() {
  assert(game::unlock_saving() == SaveUnlock::Unavailable);
  check(game::kBuilds[0], 28);
  check(game::kBuilds[1], 7);
  std::puts("save unlock: all 65536 flag patterns passed for both builds");
}
