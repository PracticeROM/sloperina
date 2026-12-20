#pragma once

#include <cassert>
#include <cstring>
#include <span>
#include <vector>

#include "core/types.hpp"
#include "platform/memory.hpp"

namespace gz::test {

// Host memory registered by address ranges, for tests that point game facades at real buffers, or
// owned blocks keyed by guest addresses for facades that use synthetic pointers.
class HostMemory final : public platform::IMemory {
 public:
  void add(const void* p, usize n, bool write = true) {
    regions_.push_back({reinterpret_cast<uptr>(p), n, write});
  }
  void map(uptr base, usize n) { blocks_.push_back({base, std::vector<u8>(n, 0)}); }
  void clear() {
    regions_.clear();
    blocks_.clear();
  }
  template <typename T>
  void poke(uptr addr, const T& value) {
    assert(write<T>(addr, value).has_value());
  }

  void begin_frame() noexcept override {}
  bool is_mapped(uptr addr, usize size, platform::MemPerms perm) noexcept override {
    const bool want_w = (perm.raw() & static_cast<u32>(platform::MemPerm::Write)) != 0;
    return find(addr, size, want_w);
  }
  Result<void, platform::MemError> read_bytes(uptr addr, std::span<u8> out) noexcept override {
    u8* p = find(addr, out.size(), false);
    if (!p)
      return Err(platform::MemError::Unmapped);
    std::memcpy(out.data(), p, out.size());
    return {};
  }
  Result<void, platform::MemError> write_bytes(uptr addr, std::span<const u8> in) noexcept override {
    u8* p = find(addr, in.size(), true);
    if (!p)
      return Err(platform::MemError::Unmapped);
    std::memcpy(p, in.data(), in.size());
    return {};
  }

 private:
  struct Region {
    uptr base;
    usize size;
    bool write;
  };
  struct Block {
    uptr base;
    std::vector<u8> bytes;
  };
  u8* find(uptr addr, usize size, bool write) const noexcept {
    if (addr < 0x1000u || addr + size < addr)
      return nullptr;
    for (const Region& r : regions_)
      if (addr >= r.base && addr + size <= r.base + r.size && (!write || r.write))
        return reinterpret_cast<u8*>(addr);
    for (const Block& b : blocks_)
      if (addr >= b.base && addr + size <= b.base + b.bytes.size())
        return const_cast<u8*>(b.bytes.data() + (addr - b.base));
    return nullptr;
  }

  std::vector<Region> regions_;
  std::vector<Block> blocks_;
};

}  // namespace gz::test
