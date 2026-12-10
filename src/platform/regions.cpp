#include "platform/memory.hpp"
#include "platform/svc.hpp"

namespace gz::platform {

namespace {

enum InfoType : u32 {
  kInfoHeapRegionAddress = 4,
  kInfoHeapRegionSize = 5,
  kInfoTotalMemorySize = 6,
  kInfoUsedMemorySize = 7,
  kInfoAslrRegionAddress = 12,
  kInfoAslrRegionSize = 13,
};

std::optional<u64> info(u32 type) noexcept {
  u64 v = 0;
  if (!svc::get_info(type, 0, &v))
    return std::nullopt;
  return v;
}

std::optional<AddrRange> info_range(u32 addr_type, u32 size_type) noexcept {
  const auto addr = info(addr_type);
  const auto size = info(size_type);
  if (!addr || !size || *size == 0)
    return std::nullopt;
  return AddrRange{static_cast<uptr>(*addr), static_cast<usize>(*size)};
}

}  // namespace

std::optional<Region> region_at(uptr addr) noexcept {
  svc::MemInfo info{};
  if (svc::query_memory(&info, addr) != 0 || info.size == 0)
    return std::nullopt;
  return Region{static_cast<uptr>(info.addr), static_cast<usize>(info.size), MemPerms(info.perm),
                info.type};
}

bool is_executable(uptr addr) noexcept {
  const auto r = region_at(addr);
  return r && r->perm.has(MemPerm::Exec);
}

void for_each_region(uptr from, uptr to, MemPerms need, FnRef<bool(const Region&)> fn) noexcept {
  for (uptr addr = from; addr < to;) {
    const auto r = region_at(addr);
    if (!r || r->end() <= addr)
      return;
    if (r->perm.has(need) && !fn(*r))
      return;
    addr = r->end();
  }
}

std::optional<AddrRange> heap_region() noexcept {
  return info_range(kInfoHeapRegionAddress, kInfoHeapRegionSize);
}

std::optional<AddrRange> aslr_region() noexcept {
  return info_range(kInfoAslrRegionAddress, kInfoAslrRegionSize);
}

std::optional<u64> total_memory() noexcept { return info(kInfoTotalMemorySize); }

std::optional<u64> used_memory() noexcept { return info(kInfoUsedMemorySize); }

}  // namespace gz::platform
