#pragma once

#include <array>
#include <concepts>
#include <cstring>
#include <optional>
#include <span>
#include <type_traits>

#include "core/binary.hpp"
#include "core/containers.hpp"
#include "core/fn_ref.hpp"
#include "core/types.hpp"

namespace gz::platform {

enum class MemPerm : u32 {
  Read = 1u,
  Write = 2u,
  Exec = 4u,
  ReadWrite = 3u,
};

using MemPerms = BitFlags<MemPerm>;

constexpr MemPerms operator|(MemPerm a, MemPerm b) noexcept {
  return MemPerms(a) | MemPerms(b);
}

enum class MemError : u8 {
  NullOrLow,
  Unaligned,
  Unmapped,
  NoPermission,
};

// One svcQueryMemory region.
struct Region {
  uptr base = 0;
  usize size = 0;
  MemPerms perm{};
  u32 type = 0;

  constexpr uptr end() const noexcept { return base + size; }
};

// The region containing addr; nullopt when the query fails or reports a zero size.
std::optional<Region> region_at(uptr addr) noexcept;

// The n bytes of this process's memory at addr, accessed directly.
inline std::span<u8> span_at(uptr addr, usize n) noexcept {
  return {reinterpret_cast<u8*>(addr), n};
}

// True when addr lies in an executable region.
bool is_executable(uptr addr) noexcept;

// Calls fn for each region overlapping [from, to) whose perms include need, in address order,
// until fn returns false or a query fails.
void for_each_region(uptr from, uptr to, MemPerms need, FnRef<bool(const Region&)> fn) noexcept;

struct AddrRange {
  uptr base = 0;
  usize size = 0;

  constexpr uptr end() const noexcept { return base + size; }
};

// The process heap and ASLR address ranges (svcGetInfo); nullopt when unavailable or empty.
std::optional<AddrRange> heap_region() noexcept;
std::optional<AddrRange> aslr_region() noexcept;

// Total and used process memory in bytes (svcGetInfo); nullopt when unavailable.
std::optional<u64> total_memory() noexcept;
std::optional<u64> used_memory() noexcept;

// Abstract guest-memory interface so game/app/feature logic can be unit-tested on host
// with FakeMemory without #include-ing .cpp files.
class IMemory {
 protected:
  ~IMemory() = default;

 public:
  virtual void begin_frame() noexcept = 0;
  virtual bool is_mapped(uptr addr, usize size, MemPerms perm) noexcept = 0;
  [[nodiscard]] virtual Result<void, MemError> read_bytes(uptr addr, std::span<u8> out) noexcept = 0;
  [[nodiscard]] virtual Result<void, MemError> write_bytes(uptr addr, std::span<const u8> in) noexcept = 0;

  // A T at any byte address, as a load in C after sys_mapped does it: unaligned loads and stores of
  // ordinary memory are allowed on AArch64, and the game packs some of its data (the ground map's
  // node words). Only read_ptr() checks alignment.
  template <typename T>
    requires std::is_trivially_copyable_v<T>
  [[nodiscard]] Result<T, MemError> read(uptr addr) noexcept {
    // Keep these hot, everywhere-inlined paths as explicit has_value() checks: rewriting them with
    // Result::transform / GZ_TRY grew the NSO's .text by ~10 KB.
    T val{};
    auto r = read_bytes(addr, bytes_of(val));
    if (!r.has_value())
      return Err(r.error());
    return val;
  }

  template <typename T>
    requires std::is_trivially_copyable_v<T>
  [[nodiscard]] Result<void, MemError> write(uptr addr, const T& val) noexcept {
    return write_bytes(addr, bytes_of(val));
  }

  // The pointer stored at addr, which must be 8-aligned (0.0.18's sys_ptr).
  [[nodiscard]] Result<uptr, MemError> read_ptr(uptr addr) noexcept {
    if ((addr & (sizeof(uptr) - 1u)) != 0)
      return Err(MemError::Unaligned);
    return read<uptr>(addr);
  }
};

// Typed, checked guest pointer: impossible to dereference without going through IMemory.
template <typename T>
class GamePtr {
 public:
  constexpr GamePtr() noexcept = default;
  constexpr GamePtr(IMemory* mem, uptr addr) noexcept : mem_(mem), addr_(addr) {}

  constexpr uptr addr() const noexcept { return addr_; }
  constexpr bool valid() const noexcept { return mem_ != nullptr && addr_ >= 0x1000u; }
  constexpr explicit operator bool() const noexcept { return valid(); }

  template <typename U = T>
  constexpr GamePtr<U> at_offset(isize delta) const noexcept {
    if (!valid())
      return {};
    return GamePtr<U>(mem_, static_cast<uptr>(static_cast<isize>(addr_) + delta));
  }

  template <typename U = T>
    requires(std::same_as<U, T> && !std::is_void_v<U> && std::is_trivially_copyable_v<U>)
  [[nodiscard]] Result<U, MemError> read() const noexcept {
    if (!valid())
      return Err(MemError::NullOrLow);
    return mem_->read<U>(addr_);
  }

  template <typename U>
    requires(!std::is_void_v<U> && std::is_trivially_copyable_v<U>)
  [[nodiscard]] Result<U, MemError> read_at(isize offset) const noexcept {
    return at_offset<U>(offset).read();
  }

  template <typename U = T>
    requires(std::same_as<U, T> && !std::is_void_v<U> && std::is_trivially_copyable_v<U>)
  [[nodiscard]] Result<void, MemError> write(const U& val) const noexcept {
    if (!valid())
      return Err(MemError::NullOrLow);
    return mem_->write<U>(addr_, val);
  }

  // Dereference a pointer stored at (addr_ + offset) and wrap it as GamePtr<U>.
  template <typename U = void>
  [[nodiscard]] Result<GamePtr<U>, MemError> follow(isize offset = 0) const noexcept {
    if (!valid())
      return Err(MemError::NullOrLow);
    const uptr ptr_addr = static_cast<uptr>(static_cast<isize>(addr_) + offset);
    auto next = mem_->read_ptr(ptr_addr);
    if (!next.has_value())
      return Err(next.error());
    if (*next < 0x1000u)
      return Err(MemError::NullOrLow);
    return GamePtr<U>(mem_, *next);
  }

 private:
  IMemory* mem_ = nullptr;
  uptr addr_ = 0;
};

// Horizon OS implementation backed by a 4-region per-frame svcQueryMemory cache.
class SafeMem final : public IMemory {
 public:
  constexpr SafeMem() noexcept = default;

  void begin_frame() noexcept override;
  bool is_mapped(uptr addr, usize size, MemPerms perm) noexcept override;
  [[nodiscard]] Result<void, MemError> read_bytes(uptr addr, std::span<u8> out) noexcept override;
  [[nodiscard]] Result<void, MemError> write_bytes(uptr addr, std::span<const u8> in) noexcept override;

 private:
  struct CachedRegion {
    u64 addr = 0;
    u64 size = 0;
    u32 type = 0;
    u32 perm = 0;
  };
  static constexpr usize kCacheSlots = 4;
  std::array<CachedRegion, kCacheSlots> cache_{};
  usize next_slot_ = 0;
};

SafeMem& safe_mem() noexcept;

}  // namespace gz::platform
