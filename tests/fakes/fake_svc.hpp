#pragma once

#include "platform/svc.hpp"

namespace gz::test {

// Memory map and info values served by the host svc::query_memory / svc::get_info stubs.
struct FakeSvcRegion {
  u64 addr = 0;
  u64 size = 0;
  u32 perm = 0;
};

inline constexpr usize kFakeSvcRegionsMax = 16;
inline constexpr usize kFakeSvcInfoMax = 32;

struct FakeSvc {
  FakeSvcRegion regions[kFakeSvcRegionsMax]{};
  usize region_count = 0;
  u64 info[kFakeSvcInfoMax]{};
  bool info_set[kFakeSvcInfoMax]{};

  void reset() noexcept { *this = FakeSvc{}; }

  // Regions must be added in address order and must not overlap.
  void add_region(const void* base, usize size, u32 perm) noexcept {
    if (region_count < kFakeSvcRegionsMax)
      regions[region_count++] = {reinterpret_cast<u64>(base), size, perm};
  }

  void set_info(u32 type, u64 value) noexcept {
    if (type < kFakeSvcInfoMax) {
      info[type] = value;
      info_set[type] = true;
    }
  }
};

// With no regions, query_memory fails; with no value set for a type, get_info fails.
FakeSvc& fake_svc() noexcept;

}  // namespace gz::test
