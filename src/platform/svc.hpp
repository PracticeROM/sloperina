#pragma once

#include "core/types.hpp"

namespace gz::platform::svc {

// Horizon OS MemoryInfo returned by svcQueryMemory (svc 0x6).
struct MemInfo {
  u64 addr = 0;
  u64 size = 0;
  u32 type = 0;
  u32 attr = 0;
  u32 perm = 0;
  u32 device_refcount = 0;
  u32 ipc_refcount = 0;
  u32 pad = 0;
};

u32 query_memory(MemInfo* info, u64 addr) noexcept;
void sleep_ns(i64 ns) noexcept;
bool get_info(u32 type, u64 sub, u64* out) noexcept;
void output_debug_string(const char* text, usize len) noexcept;
u64 tick() noexcept;
u64 tick_freq() noexcept;

}  // namespace gz::platform::svc
