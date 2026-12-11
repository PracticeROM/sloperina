#pragma once

#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <utility>

#include "core/types.hpp"

namespace gz {

// Deterministic scope-exit guard (zero overhead, -fno-exceptions safe).
template <typename Fn>
class ScopeExit {
 public:
  constexpr explicit ScopeExit(Fn fn) noexcept : fn_(std::move(fn)) {}
  ScopeExit(const ScopeExit&) = delete;
  ScopeExit& operator=(const ScopeExit&) = delete;
  ~ScopeExit() noexcept {
    if (active_)
      fn_();
  }
  constexpr void release() noexcept { active_ = false; }

 private:
  Fn fn_;
  bool active_ = true;
};

template <typename Fn>
ScopeExit(Fn) -> ScopeExit<Fn>;

// Move-only RAII guard for OS / SDK handles (nn::fs::FileHandle, Horizon IPC handles, etc.).
template <typename H, auto CloseFn, H Invalid = H{}>
class ScopedHandle {
 public:
  constexpr ScopedHandle() noexcept = default;
  constexpr explicit ScopedHandle(H h) noexcept : handle_(h) {}
  ScopedHandle(const ScopedHandle&) = delete;
  ScopedHandle& operator=(const ScopedHandle&) = delete;
  constexpr ScopedHandle(ScopedHandle&& o) noexcept : handle_(std::exchange(o.handle_, Invalid)) {}
  ScopedHandle& operator=(ScopedHandle&& o) noexcept {
    if (this != &o) {
      reset();
      handle_ = std::exchange(o.handle_, Invalid);
    }
    return *this;
  }
  ~ScopedHandle() noexcept { reset(); }

  void reset(H h = Invalid) noexcept {
    if (valid())
      CloseFn(handle_);
    handle_ = h;
  }
  H release() noexcept { return std::exchange(handle_, Invalid); }
  H* put() noexcept {
    reset();
    return &handle_;
  }
  constexpr H get() const noexcept { return handle_; }
  constexpr bool valid() const noexcept { return handle_ != Invalid; }
  constexpr explicit operator bool() const noexcept { return valid(); }

 private:
  H handle_ = Invalid;
};

// Move-only RAII owning buffer backed by aligned_alloc / free (zero hidden heap allocations).
class GameBuf {
 public:
  constexpr GameBuf() noexcept = default;
  constexpr GameBuf(u8* data, usize size) noexcept : data_(data), size_(size) {}
  GameBuf(const GameBuf&) = delete;
  GameBuf& operator=(const GameBuf&) = delete;
  constexpr GameBuf(GameBuf&& o) noexcept
      : data_(std::exchange(o.data_, nullptr)), size_(std::exchange(o.size_, 0)) {}
  GameBuf& operator=(GameBuf&& o) noexcept {
    if (this != &o) {
      reset();
      data_ = std::exchange(o.data_, nullptr);
      size_ = std::exchange(o.size_, 0);
    }
    return *this;
  }
  // constexpr (with the free guarded) so a GameBuf may live inside a constinit global.
  constexpr ~GameBuf() noexcept {
    if (data_)
      reset();
  }

  [[nodiscard]] static GameBuf alloc(usize size, usize align = 16) noexcept {
    if (size == 0 || align == 0 || (align & (align - 1)) != 0)
      return {};
    const usize rounded = (size + align - 1u) & ~(align - 1u);
    auto* p = static_cast<u8*>(std::aligned_alloc(align, rounded));
    if (!p)
      return {};
    return GameBuf(p, size);
  }

  void reset(u8* p = nullptr, usize n = 0) noexcept {
    if (data_)
      std::free(data_);
    data_ = p;
    size_ = n;
  }
  u8* release() noexcept {
    size_ = 0;
    return std::exchange(data_, nullptr);
  }

  constexpr u8* data() noexcept { return data_; }
  constexpr const u8* data() const noexcept { return data_; }
  constexpr usize size() const noexcept { return size_; }
  constexpr bool empty() const noexcept { return data_ == nullptr || size_ == 0; }
  constexpr explicit operator bool() const noexcept { return data_ != nullptr; }
  constexpr std::span<u8> span() noexcept { return {data_, size_}; }
  constexpr std::span<const u8> span() const noexcept { return {data_, size_}; }

 private:
  u8* data_ = nullptr;
  usize size_ = 0;
};

// Simple aligned bump arena over a caller-owned byte buffer (zero hidden heap allocations).
class ScratchArena : NonCopyable {
 public:
  constexpr ScratchArena(u8* storage, usize capacity) noexcept
      : base_(storage), capacity_(capacity), offset_(0) {}

  void reset() noexcept { offset_ = 0; }
  usize used() const noexcept { return offset_; }
  usize remaining() const noexcept { return capacity_ - offset_; }

  void* alloc(usize size, usize align = 16) noexcept {
    if (align == 0 || (align & (align - 1)) != 0)
      return nullptr;
    const uptr base_addr = reinterpret_cast<uptr>(base_);
    const uptr cur = base_addr + offset_;
    const uptr aligned_addr = (cur + (align - 1)) & ~(align - 1);
    const usize aligned = static_cast<usize>(aligned_addr - base_addr);
    if (aligned > capacity_ || size > capacity_ - aligned)
      return nullptr;
    void* p = base_ + aligned;
    offset_ = aligned + size;
    return p;
  }

  // n value-initialized Ts, or an empty span when they don't fit.
  template <typename T>
  std::span<T> array(usize n) noexcept {
    void* p = alloc(sizeof(T) * n, alignof(T) < 16 ? 16 : alignof(T));
    if (!p)
      return {};
    T* items = static_cast<T*>(p);
    for (usize i = 0; i < n; ++i)
      ::new (static_cast<void*>(items + i)) T{};
    return {items, n};
  }

 private:
  u8* base_;
  usize capacity_;
  usize offset_;
};

// Scratch for work on the game thread that is done with it before it returns: one user at a time.
inline constexpr usize kGameScratchBytes = 152u << 10;
alignas(16) inline constinit std::array<u8, kGameScratchBytes> g_game_scratch{};

inline ScratchArena game_scratch() noexcept { return {g_game_scratch.data(), g_game_scratch.size()}; }

// Fixed-size .bss memory pool: best fit, 16-byte block headers with the previous block's size
// (boundary tags), freed blocks merged with free neighbours at once, shrinking in place.
template <usize CapacityBytes>
class FixedPool : NonCopyable {
  static_assert(CapacityBytes >= 256 && (CapacityBytes % 16) == 0 && CapacityBytes <= 0xFFFFFFF0u);

  struct BlockHeader {
    u32 size;       // the whole block, this header included (a multiple of 16)
    u32 prev_size;  // the block before it, or 0 for the first
    u32 used;
    u32 pad;
  };
  static_assert(sizeof(BlockHeader) == 16);
  static constexpr u32 kHeaderSize = sizeof(BlockHeader);
  static constexpr u32 kCap = static_cast<u32>(CapacityBytes);

 public:
  constexpr FixedPool() noexcept = default;

  void reset() noexcept {
    initialized_ = true;
    *at(0) = BlockHeader{kCap, 0, 0, 0};
  }

  void* alloc(usize bytes) noexcept {
    init();
    if (bytes == 0 || bytes > kCap - kHeaderSize)
      return nullptr;
    const u32 need = kHeaderSize + static_cast<u32>((bytes + 15u) & ~usize{15u});
    u32 best_off = kCap, best_size = kCap + 1u;
    for (u32 off = 0; off < kCap;) {
      const BlockHeader* h = at(off);
      if (!h->size || h->size > kCap - off)
        return nullptr;
      if (!h->used && h->size >= need && h->size < best_size) {
        best_off = off;
        best_size = h->size;
        if (best_size == need)
          break;
      }
      off += h->size;
    }
    if (best_off >= kCap)
      return nullptr;
    BlockHeader* best = at(best_off);
    if (best->size - need >= kHeaderSize + 16u) {
      const u32 rem = best->size - need;
      const u32 next_off = best_off + need;
      *at(next_off) = BlockHeader{rem, need, 0, 0};
      best->size = need;
      if (next_off + rem < kCap)
        at(next_off + rem)->prev_size = rem;
    }
    best->used = 1;
    return storage_.data() + best_off + kHeaderSize;
  }

  bool owns(const void* ptr) const noexcept {
    const auto* p = static_cast<const u8*>(ptr);
    return initialized_ && p >= storage_.data() + kHeaderSize && p < storage_.data() + CapacityBytes;
  }

  void free(void* ptr) noexcept {
    u32 off = 0;
    if (!block_of(ptr, off))
      return;
    BlockHeader* h = at(off);
    h->used = 0;
    const u32 next_off = off + h->size;
    if (next_off < kCap && !at(next_off)->used) {
      h->size += at(next_off)->size;
      if (off + h->size < kCap)
        at(off + h->size)->prev_size = h->size;
    }
    if (h->prev_size && h->prev_size <= off) {
      const u32 prev_off = off - h->prev_size;
      BlockHeader* prev = at(prev_off);
      if (!prev->used) {
        prev->size += h->size;
        if (prev_off + prev->size < kCap)
          at(prev_off + prev->size)->prev_size = prev->size;
      }
    }
  }

  // Gives the block's unused tail back, merged with a free block after it.
  void shrink(void* ptr, usize new_bytes) noexcept {
    u32 off = 0;
    if (!block_of(ptr, off))
      return;
    BlockHeader* h = at(off);
    const usize payload = new_bytes ? ((new_bytes + 15u) & ~usize{15u}) : 16u;
    if (payload > h->size - kHeaderSize)
      return;
    const u32 need = kHeaderSize + static_cast<u32>(payload);
    if (h->size - need < kHeaderSize + 16u)
      return;
    const u32 rem = h->size - need;
    const u32 tail_off = off + need;
    BlockHeader* tail = at(tail_off);
    *tail = BlockHeader{rem, need, 0, 0};
    h->size = need;
    u32 after = tail_off + rem;
    if (after < kCap) {
      BlockHeader* next = at(after);
      if (!next->used) {
        tail->size += next->size;
        after = tail_off + tail->size;
        if (after < kCap)
          at(after)->prev_size = tail->size;
      } else {
        next->prev_size = tail->size;
      }
    }
  }

  // Whether `bytes` would fit in one run of adjacent blocks that are free or that `reclaimable`
  // (called with a block's payload) says are about to be freed.
  template <typename Pred>
  bool would_fit(usize bytes, Pred reclaimable) const noexcept {
    if (bytes > kCap - kHeaderSize)
      return false;
    const usize payload = bytes ? ((bytes + 15u) & ~usize{15u}) : 16u;
    const u32 need = kHeaderSize + static_cast<u32>(payload);
    if (!initialized_)
      return need <= kCap;
    u32 run = 0;
    for (u32 off = 0; off < kCap;) {
      const BlockHeader* h = at(off);
      if (!h->size || h->size > kCap - off)
        return false;
      if (!h->used || reclaimable(static_cast<const void*>(storage_.data() + off + kHeaderSize))) {
        run += h->size;
        if (run >= need)
          return true;
      } else {
        run = 0;
      }
      off += h->size;
    }
    return false;
  }

  usize free_bytes() const noexcept {
    if (!initialized_)
      return kCap - kHeaderSize;
    usize total = 0;
    for (u32 off = 0; off < kCap;) {
      const BlockHeader* h = at(off);
      if (!h->size || h->size > kCap - off)
        break;
      if (!h->used && h->size > kHeaderSize)
        total += h->size - kHeaderSize;
      off += h->size;
    }
    return total;
  }

 private:
  void init() noexcept {
    if (!initialized_)
      reset();
  }
  BlockHeader* at(u32 off) noexcept { return reinterpret_cast<BlockHeader*>(storage_.data() + off); }
  const BlockHeader* at(u32 off) const noexcept {
    return reinterpret_cast<const BlockHeader*>(storage_.data() + off);
  }
  // The offset of the used block whose payload is `ptr`.
  bool block_of(const void* ptr, u32& off) noexcept {
    if (!ptr || !owns(ptr))
      return false;
    off = static_cast<u32>(static_cast<const u8*>(ptr) - storage_.data()) - kHeaderSize;
    if (off & 15u)
      return false;
    const BlockHeader* h = at(off);
    return h->used && h->size && h->size <= kCap - off;
  }

  alignas(16) std::array<u8, CapacityBytes> storage_{};
  bool initialized_ = false;
};

// Move-only RAII buffer allocated from a FixedPool<CapacityBytes> (with optional aligned_alloc
// fallback when the fixed pool is full). Zero leaks across state-machine timeouts or early returns.
template <usize CapacityBytes>
class PoolBuf {
 public:
  using Pool = FixedPool<CapacityBytes>;

  constexpr PoolBuf() noexcept = default;
  PoolBuf(const PoolBuf&) = delete;
  PoolBuf& operator=(const PoolBuf&) = delete;
  constexpr PoolBuf(PoolBuf&& o) noexcept
      : pool_(std::exchange(o.pool_, nullptr)),
        data_(std::exchange(o.data_, nullptr)),
        size_(std::exchange(o.size_, 0)) {}
  PoolBuf& operator=(PoolBuf&& o) noexcept {
    if (this != &o) {
      reset();
      pool_ = std::exchange(o.pool_, nullptr);
      data_ = std::exchange(o.data_, nullptr);
      size_ = std::exchange(o.size_, 0);
    }
    return *this;
  }
  constexpr ~PoolBuf() noexcept {
    if (data_)
      reset();
  }

  static PoolBuf alloc(Pool& pool, usize bytes, bool allow_heap_fallback = true) noexcept {
    if (bytes == 0)
      return {};
    if (auto* p = static_cast<u8*>(pool.alloc(bytes))) {
      PoolBuf b;
      b.pool_ = &pool;
      b.data_ = p;
      b.size_ = bytes;
      return b;
    }
    if (allow_heap_fallback) {
      const usize rounded = (bytes + 15u) & ~usize{15u};
      if (auto* p = static_cast<u8*>(std::aligned_alloc(16, rounded))) {
        PoolBuf b;
        b.pool_ = &pool;
        b.data_ = p;
        b.size_ = bytes;
        return b;
      }
    }
    return {};
  }

  template <typename T>
    requires std::is_trivially_copyable_v<T>
  static PoolBuf alloc_array(Pool& pool, usize count, bool allow_heap_fallback = true) noexcept {
    if (count == 0)
      return {};
    return alloc(pool, sizeof(T) * count, allow_heap_fallback);
  }

  void shrink(usize new_bytes) noexcept {
    if (!data_ || new_bytes >= size_)
      return;
    if (pool_ && pool_->owns(data_))
      pool_->shrink(data_, new_bytes);
    size_ = new_bytes;
  }

  void reset() noexcept {
    if (data_) {
      if (pool_ && pool_->owns(data_))
        pool_->free(data_);
      else
        std::free(data_);
    }
    pool_ = nullptr;
    data_ = nullptr;
    size_ = 0;
  }

  u8* release() noexcept {
    pool_ = nullptr;
    size_ = 0;
    return std::exchange(data_, nullptr);
  }

  constexpr u8* data() noexcept { return data_; }
  constexpr const u8* data() const noexcept { return data_; }
  template <typename T>
  T* as() noexcept {
    return reinterpret_cast<T*>(data_);
  }
  template <typename T>
  const T* as() const noexcept {
    return reinterpret_cast<const T*>(data_);
  }
  constexpr usize size() const noexcept { return size_; }
  constexpr bool empty() const noexcept { return data_ == nullptr || size_ == 0; }
  constexpr explicit operator bool() const noexcept { return data_ != nullptr; }
  constexpr std::span<u8> span() noexcept { return {data_, size_}; }
  constexpr std::span<const u8> span() const noexcept { return {data_, size_}; }

 private:
  Pool* pool_ = nullptr;
  u8* data_ = nullptr;
  usize size_ = 0;
};

}  // namespace gz
