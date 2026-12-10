// Minimal freestanding C++23 ABI runtime support for Horizon NSO.
// Dynamic allocation (operator new/delete) and throwing STL helpers (std::__throw_*)
// are intentionally omitted so lib/imports.txt rejects any accidental use at link time.
#include "platform/svc.hpp"

extern "C" void __cxa_pure_virtual() {
  gz::platform::svc::output_debug_string("sloperinaGZ: pure virtual call\n", 31);
  __builtin_trap();
}
