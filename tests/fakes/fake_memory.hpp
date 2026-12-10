#pragma once

#include <cstring>
#include <vector>

#include "platform/memory.hpp"

namespace gz::test {

// In-memory guest RAM fake for host unit tests.
class FakeMemory final : public platform::IMemory {
 public:
  struct Region {
    uptr base;
    std::vector<u8> bytes;
    u32 perm;
  };

  void add_region(uptr base, usize size, u32 perm = static_cast<u32>(platform::MemPerm::ReadWrite)) {
    regions_.push_back(Region{base, std::vector<u8>(size, 0), perm});
  }

  void begin_frame() noexcept override { ++frame_count; }

  bool is_mapped(uptr addr, usize size, platform::MemPerms perm) noexcept override {
    return find(addr, size, perm.raw()) != nullptr;
  }

  Result<void, platform::MemError> read_bytes(uptr addr, std::span<u8> out) noexcept override {
    if (addr < 0x1000u)
      return Err(platform::MemError::NullOrLow);
    auto* r = find(addr, out.size(), static_cast<u32>(platform::MemPerm::Read));
    if (!r)
      return Err(platform::MemError::Unmapped);
    if (!out.empty())
      std::memcpy(out.data(), r->bytes.data() + (addr - r->base), out.size());
    return {};
  }

  Result<void, platform::MemError> write_bytes(uptr addr, std::span<const u8> in) noexcept override {
    if (addr < 0x1000u)
      return Err(platform::MemError::NullOrLow);
    auto* r = find(addr, in.size(), static_cast<u32>(platform::MemPerm::ReadWrite));
    if (!r)
      return Err(platform::MemError::Unmapped);
    if (!in.empty())
      std::memcpy(r->bytes.data() + (addr - r->base), in.data(), in.size());
    return {};
  }

  u32 frame_count = 0;

 private:
  Region* find(uptr addr, usize size, u32 perm) noexcept {
    if (addr < 0x1000u || addr + size < addr)
      return nullptr;
    for (auto& r : regions_) {
      if (addr >= r.base && addr + size <= r.base + r.bytes.size() && (r.perm & perm) == perm)
        return &r;
    }
    return nullptr;
  }

  std::vector<Region> regions_;
};

}  // namespace gz::test
