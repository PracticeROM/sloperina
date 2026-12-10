#include "platform/memory.hpp"

#include "platform/libc_imports.hpp"
#include "platform/svc.hpp"

namespace gz::platform {

namespace {
constexpr uptr kNullPageEnd = 0x1000u;
constexpr u32 kMemTypeUnmapped = 0u;
constinit SafeMem g_safe_mem{};
}  // namespace

SafeMem& safe_mem() noexcept { return g_safe_mem; }

void SafeMem::begin_frame() noexcept {
  for (auto& r : cache_)
    r.size = 0;
}

bool SafeMem::is_mapped(uptr addr, usize size, MemPerms perm) noexcept {
  if (addr < kNullPageEnd || addr + size < addr)
    return false;

  CachedRegion* region = nullptr;
  for (auto& c : cache_) {
    if (c.size != 0 && addr >= c.addr && addr + size <= c.addr + c.size) {
      region = &c;
      break;
    }
  }
  if (!region) {
    region = &cache_[next_slot_];
    next_slot_ = (next_slot_ + 1u) % kCacheSlots;
    svc::MemInfo info{};
    if (svc::query_memory(&info, addr) != 0) {
      region->size = 0;
      return false;
    }
    region->addr = info.addr;
    region->size = info.size;
    region->type = info.type;
    region->perm = info.perm;
  }

  if (region->type == kMemTypeUnmapped || (region->perm & perm.raw()) != perm.raw())
    return false;
  return addr + size <= region->addr + region->size;
}

Result<void, MemError> SafeMem::read_bytes(uptr addr, std::span<u8> out) noexcept {
  if (addr < kNullPageEnd)
    return Err(MemError::NullOrLow);
  if (!is_mapped(addr, out.size(), MemPerm::Read))
    return Err(MemError::Unmapped);
  if (!out.empty())
    memcpy(out.data(), reinterpret_cast<const void*>(addr), out.size());
  return {};
}

Result<void, MemError> SafeMem::write_bytes(uptr addr, std::span<const u8> in) noexcept {
  if (addr < kNullPageEnd)
    return Err(MemError::NullOrLow);
  if (!is_mapped(addr, in.size(), MemPerm::ReadWrite))
    return Err(MemError::Unmapped);
  if (!in.empty())
    memcpy(reinterpret_cast<void*>(addr), in.data(), in.size());
  return {};
}

}  // namespace gz::platform
