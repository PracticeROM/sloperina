#pragma once

#include <array>
#include <initializer_list>
#include <optional>
#include <span>
#include <type_traits>
#include <utility>

#include "core/binary.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "game/build_info.hpp"
#include "game/offsets.hpp"
#include "platform/memory.hpp"

namespace gz::game {

// Magnitude limits (exclusive) for f32 values read from or written to game memory; see is_bounded().
// A position read from a game object outside this range is garbage or a stale pointer.
inline constexpr f32 kPlausibleCoord = 1e6f;
// Largest world position written back into the game (warps, restored actors).
inline constexpr f32 kMaxWorldCoord = 1e5f;
// Largest velocity written back into the game.
inline constexpr f32 kMaxVelocity = 1e4f;

// Pointer plausibility checks for values read from game memory.
constexpr bool aligned_ptr(uptr p) noexcept { return p >= 0x1000u && (p & 7u) == 0; }
// An 8-aligned pointer into the range the game's heap allocations occupy.
constexpr bool plausible_heap_ptr(uptr p) noexcept {
  return (p & 7u) == 0 && p > 0x10000000ull && p < 0x8000000000ull;
}

// Guarded reads: a null mem, a low address and an unmapped address fail; any alignment is read.
template <typename T>
std::optional<T> read_opt(platform::IMemory* mem, uptr addr) noexcept {
  return mem ? to_optional(mem->read<T>(addr)) : std::nullopt;
}
template <typename T>
T read_or(platform::IMemory* mem, uptr addr, T fallback = T{}) noexcept {
  return read_opt<T>(mem, addr).value_or(fallback);
}
// The pointer stored at addr (8-aligned), or 0.
inline uptr read_ptr(platform::IMemory* mem, uptr addr) noexcept {
  return mem ? mem->read_ptr(addr).value_or(0) : 0;
}

// Typed field access: the value at base + field, of the field's type.
template <typename T>
std::optional<T> read_opt(platform::IMemory* mem, uptr base, Field<T> f) noexcept {
  return read_opt<T>(mem, base + f.off);
}
template <typename T>
T read_or(platform::IMemory* mem, uptr base, Field<T> f, std::type_identity_t<T> fallback = T{}) noexcept {
  return read_opt<T>(mem, base + f.off).value_or(fallback);
}
inline uptr read_ptr(platform::IMemory* mem, uptr base, Field<uptr> f) noexcept {
  return read_ptr(mem, base + f.off);
}
template <typename T, FieldValue<T> V>
bool write(platform::IMemory* mem, uptr base, Field<T> f, const V& v) noexcept {
  return mem && mem->write<T>(base + f.off, static_cast<T>(v)).has_value();
}

// Checked, typed call into a game function at (main_base + offset).
template <typename Sig, typename... Args>
  requires std::is_function_v<Sig>
auto call_game(uptr main_base, u32 offset, Args&&... args) noexcept {
  return reinterpret_cast<Sig*>(main_base + offset)(std::forward<Args>(args)...);
}

// Reads a NUL-terminated guest string of up to N - 1 characters in one bulk read (falling back to
// the end of the page when the full window would cross into unmapped memory).
template <usize N>
std::optional<FixedString<N>> read_guest_cstr(platform::IMemory& mem, uptr addr) noexcept {
  static_assert(N >= 2);
  if (addr < 0x1000u)
    return std::nullopt;
  std::array<char, N - 1> buf{};
  auto bytes = bytes_of(buf.data(), buf.size());
  if (!mem.read_bytes(addr, bytes).has_value()) {
    const usize to_page_end = 0x1000u - (addr & 0xFFFu);
    if (to_page_end >= bytes.size() || !mem.read_bytes(addr, bytes.first(to_page_end)))
      return std::nullopt;
    bytes = bytes.first(to_page_end);
  }
  return FixedString<N>(cstr_view(buf.data(), bytes.size()));
}

// Layer 2 execution environment: decouples src/game/ from Layer 4 (app/runtime.hpp)
// so game facades can run against either SafeMem on Switch 2 or FakeMemory in host tests.
struct GameEnv {
  platform::IMemory* mem = nullptr;
  uptr main_base = 0;
  const BuildOffsets* build = nullptr;

  constexpr bool valid() const noexcept {
    return mem != nullptr && main_base != 0 && build != nullptr;
  }
  constexpr explicit operator bool() const noexcept { return valid(); }

  template <typename T = void>
  constexpr platform::GamePtr<T> ptr(uptr addr) const noexcept {
    if (!mem)
      return {};
    return platform::GamePtr<T>(mem, addr);
  }

  template <typename T>
  constexpr platform::GamePtr<T> ptr(uptr base, Field<T> f) const noexcept {
    return ptr<T>(base + f.off);
  }

  template <typename T = void>
  constexpr platform::GamePtr<T> main_ptr(u32 offset) const noexcept {
    if (!valid() || offset == 0)
      return {};
    return platform::GamePtr<T>(mem, main_base + offset);
  }

  // [[main + offset]]: the object behind a manager's global holder pointer.
  template <typename T = void>
  constexpr auto singleton(u32 offset) const noexcept {
    return main_ptr<T>(offset).follow().and_then([](auto holder) { return holder.follow(); });
  }

  // The game function at main_base + offset, or nullptr without a valid env / offset.
  template <typename Sig>
    requires std::is_function_v<Sig>
  Sig* fn(u32 offset) const noexcept {
    if (main_base == 0 || offset == 0)
      return nullptr;
    return reinterpret_cast<Sig*>(main_base + offset);
  }
  template <typename Sig>
    requires std::is_function_v<Sig>
  Sig* fn(std::optional<u32> offset) const noexcept {
    return offset.has_value() ? fn<Sig>(*offset) : nullptr;
  }

  // Calls the game function at main_base + offset if there is one. Returns whether it ran (for
  // void functions) or its result.
  template <typename Sig, typename... Args>
    requires std::is_function_v<Sig>
  auto call(u32 offset, Args&&... args) const noexcept {
    using R = std::invoke_result_t<Sig*, Args...>;
    Sig* f = fn<Sig>(offset);
    if constexpr (std::is_void_v<R>) {
      if (f)
        f(std::forward<Args>(args)...);
      return f != nullptr;
    } else {
      return f ? std::optional<R>(f(std::forward<Args>(args)...)) : std::nullopt;
    }
  }

  // Size of the main module's code, for checking that a pointer is a function of the game.
  static constexpr uptr kMainCodeSize = 0x3C80000u;
  constexpr bool in_main_code(uptr addr) const noexcept {
    return main_base != 0 && addr >= main_base && addr - main_base < kMainCodeSize;
  }

  // The function in `obj`'s vtable at byte offset `slot_off`, if it is a function of the game.
  template <typename Sig>
    requires std::is_function_v<Sig>
  Sig* virtual_fn(uptr obj, u32 slot_off) const noexcept {
    if (!mem || obj < 0x1000u)
      return nullptr;
    const auto vt = mem->read_ptr(obj);
    if (!vt || *vt < 0x1000u)
      return nullptr;
    const auto fn = mem->read_ptr(*vt + slot_off);
    return (fn && in_main_code(*fn)) ? reinterpret_cast<Sig*>(*fn) : nullptr;
  }

  // Whether the object at `obj` has the vtable at main_base + vt_off.
  bool has_vtable(uptr obj, u32 vt_off) const noexcept {
    if (!mem || obj < 0x1000u || vt_off == 0)
      return false;
    const auto vt = mem->read_ptr(obj);
    return vt.has_value() && *vt == main_base + vt_off;
  }

  template <typename T>
  std::optional<T> read_opt(uptr addr) const noexcept {
    return game::read_opt<T>(mem, addr);
  }
  template <typename T>
  T read_or(uptr addr, T fallback = T{}) const noexcept {
    return game::read_or<T>(mem, addr, fallback);
  }
  uptr read_ptr(uptr addr) const noexcept { return game::read_ptr(mem, addr); }
  template <typename T>
  std::optional<T> read_opt(uptr base, Field<T> f) const noexcept {
    return game::read_opt(mem, base, f);
  }
  template <typename T>
  T read_or(uptr base, Field<T> f, std::type_identity_t<T> fallback = T{}) const noexcept {
    return game::read_or(mem, base, f, fallback);
  }
  uptr read_ptr(uptr base, Field<uptr> f) const noexcept { return game::read_ptr(mem, base, f); }
  template <typename T, FieldValue<T> V>
  bool write(uptr base, Field<T> f, const V& v) const noexcept {
    return game::write(mem, base, f, v);
  }

  // Follows a pointer chain: the pointer at base + offs[0], then the pointer at that + offs[1],
  // and so on. nullopt when a read fails or a pointer read is below 0x1000.
  std::optional<uptr> follow(uptr base, std::initializer_list<u32> offs) const noexcept {
    uptr p = base;
    for (const u32 off : offs) {
      p = read_ptr(p + off);
      if (p < 0x1000u)
        return std::nullopt;
    }
    return p;
  }
  std::optional<uptr> follow(uptr base, std::initializer_list<Field<uptr>> offs) const noexcept {
    uptr p = base;
    for (const Field<uptr> off : offs) {
      p = read_ptr(p, off);
      if (p < 0x1000u)
        return std::nullopt;
    }
    return p;
  }
  // follow() starting at the global at main_base + global_off; nullopt when global_off is 0.
  std::optional<uptr> follow_main(u32 global_off, std::initializer_list<u32> offs) const noexcept {
    if (!valid() || global_off == 0)
      return std::nullopt;
    return follow(main_base + global_off, offs);
  }
  std::optional<uptr> follow_main(u32 global_off, std::initializer_list<Field<uptr>> offs) const noexcept {
    if (!valid() || global_off == 0)
      return std::nullopt;
    return follow(main_base + global_off, offs);
  }
  // The field `last` of the object follow(base, offs) reaches.
  template <typename T>
  std::optional<T> read_at(uptr base, std::initializer_list<Field<uptr>> offs, Field<T> last) const noexcept {
    const auto p = follow(base, offs);
    return p ? read_opt(*p, last) : std::nullopt;
  }

  template <usize N>
  std::optional<FixedString<N>> read_cstr(uptr addr) const noexcept {
    return mem ? read_guest_cstr<N>(*mem, addr) : std::nullopt;
  }
};

GameEnv& active_env() noexcept;
void set_active_env(GameEnv env) noexcept;

// The current scene's component table (off::kSceneMgrCurrent, off::kSceneCompCount,
// off::kSceneComps), shared by the SafetyMgr / AutoSaveMgr / WarpMgr / GameData-component lookups.
struct SceneComponents {
  uptr scene = 0;
  uptr table = 0;
  u32 count = 0;

  // Component `index`, or 0 when out of range, unreadable or misaligned.
  uptr at(const GameEnv& env, u32 index) const noexcept;
  struct Found {
    u32 index = 0;
    uptr component = 0;
  };
  // The component with the vtable at main_base + vt_off and its index, checking `hint` first.
  std::optional<Found> find(const GameEnv& env, u32 vt_off, std::optional<u32> hint = std::nullopt) const noexcept;
};
// The current scene, [[main+scene_mgr_ptr]+off::kSceneMgrCurrent], or 0.
uptr current_scene(const GameEnv& env) noexcept;
std::optional<SceneComponents> scene_components(const GameEnv& env) noexcept;
// The component table of `scene`.
std::optional<SceneComponents> scene_components(const GameEnv& env, uptr scene) noexcept;

}  // namespace gz::game
