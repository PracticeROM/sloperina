#include "platform/svc.hpp"

namespace gz::platform::svc {

namespace {
constexpr u64 kCurrentProcessHandle = 0xFFFF8001ull;
}

u32 query_memory(MemInfo* info, u64 addr) noexcept {
  register u64 x0 __asm__("x0") = reinterpret_cast<u64>(info);
  register u64 x1 __asm__("x1");
  register u64 x2 __asm__("x2") = addr;
  __asm__ volatile("svc 0x6"
                   : "+r"(x0), "=r"(x1), "+r"(x2)
                   :
                   : "memory", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13",
                     "x14", "x15", "x16", "x17", "x18");
  return static_cast<u32>(x0);
}

void sleep_ns(i64 ns) noexcept {
  register u64 x0 __asm__("x0") = static_cast<u64>(ns);
  __asm__ volatile("svc 0xB"
                   : "+r"(x0)
                   :
                   : "memory", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                     "x12", "x13", "x14", "x15", "x16", "x17", "x18");
}

bool get_info(u32 type, u64 sub, u64* out) noexcept {
  register u64 x0 __asm__("x0");
  register u64 x1 __asm__("x1") = type;
  register u64 x2 __asm__("x2") = kCurrentProcessHandle;
  register u64 x3 __asm__("x3") = sub;
  __asm__ volatile("svc 0x29"
                   : "=r"(x0), "+r"(x1), "+r"(x2), "+r"(x3)
                   :
                   : "memory", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
                     "x15", "x16", "x17", "x18");
  if (static_cast<u32>(x0) != 0)
    return false;
  *out = x1;
  return true;
}

void output_debug_string(const char* text, usize len) noexcept {
  register u64 x0 __asm__("x0") = reinterpret_cast<u64>(text);
  register u64 x1 __asm__("x1") = len;
  __asm__ volatile("svc 0x27"
                   : "+r"(x0), "+r"(x1)
                   :
                   : "memory", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12",
                     "x13", "x14", "x15", "x16", "x17", "x18");
}

u64 tick() noexcept {
  u64 ticks = 0;
  __asm__ volatile("mrs %0, cntpct_el0" : "=r"(ticks));
  return ticks;
}

u64 tick_freq() noexcept {
  u64 freq = 0;
  __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(freq));
  return freq;
}

}  // namespace gz::platform::svc
