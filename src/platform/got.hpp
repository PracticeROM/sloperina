#pragma once

#include <string_view>
#include <type_traits>

#include "core/types.hpp"

namespace gz::platform {

// Find the GOT slot for an imported symbol in `module` (via MOD0 -> .dynamic -> .rela/.rela.plt).
uptr* got_slot(uptr module_base, std::string_view symbol_name) noexcept;

// Untyped low-level GOT hooker. Returns nullptr on success or an error message.
const char* got_hook(uptr module_base, std::string_view symbol_name, void* replacement,
                     void* fallback_fn, void** out_next) noexcept;

// Typed GOT hooker: replacement, fallback and trampoline share the exact signature Fn. `next` (the
// function the replacement must forward to) is written before the GOT slot is swapped, so the
// replacement never runs with it unset. Returns nullptr on success or an error message.
template <typename Fn>
  requires(std::is_pointer_v<Fn> && std::is_function_v<std::remove_pointer_t<Fn>>)
[[nodiscard]] const char* got_hook(uptr module_base, std::string_view symbol_name, Fn replacement,
                                   Fn& next, Fn fallback = nullptr) noexcept {
  static_assert(sizeof(Fn) == sizeof(void*));
  return got_hook(module_base, symbol_name, reinterpret_cast<void*>(replacement),
                  reinterpret_cast<void*>(fallback), reinterpret_cast<void**>(&next));
}

// Look up an exported symbol in `module_base` via MOD0 -> .dynamic -> .dynsym.
void* got_export(uptr module_base, std::string_view symbol_name) noexcept;

// Find the base address of the Horizon module containing code address `addr`.
uptr got_module_of(uptr addr) noexcept;

}  // namespace gz::platform
