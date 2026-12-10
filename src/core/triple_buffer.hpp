#pragma once

#include <array>
#include <atomic>

#include "core/types.hpp"

namespace gz {

// Lock-free triple buffer for handing snapshots from the game thread to the render thread.
template <typename T>
class TripleBuffer : NonCopyable {
 public:
  constexpr TripleBuffer() noexcept = default;

  // Game thread: obtain the currently-owned back buffer to populate.
  T& write_buf() noexcept { return slots_[write_idx_]; }

  // Game thread: the back buffer pre-filled with the last published snapshot, for publishing a
  // partial update (e.g. only the menu while frame advance holds the game) without the recycled
  // slot's older contents flashing on screen. The last published slot is only ever read by the
  // render thread until this thread publishes again, so copying from it here is race-free. A T with
  // copy_active_from copies with it.
  T& write_buf_carry() noexcept {
    if (published_) {
      if constexpr (requires(T& to, const T& from) { to.copy_active_from(from); })
        slots_[write_idx_].copy_active_from(slots_[last_idx_]);
      else
        slots_[write_idx_] = slots_[last_idx_];
    }
    return slots_[write_idx_];
  }

  // Game thread: publish the populated back buffer and claim the spare buffer for the next frame.
  void publish() noexcept {
    last_idx_ = write_idx_;
    published_ = true;
    // shared_ encodes (slot ^ 1u) | fresh so zero-initialized memory starts at slot 1, not fresh.
    const u32 packed = (write_idx_ ^ 1u) | kFreshBit;
    const u32 prev = shared_.exchange(packed, std::memory_order_acq_rel);
    write_idx_ = (prev & kIndexMask) ^ 1u;
  }

  // Game thread: populate back buffer via callback and publish atomically.
  template <typename Fn>
  void publish_with(Fn&& fn) noexcept {
    fn(write_buf());
    publish();
  }

  // Render thread: swap in the newest published buffer if one arrived.
  // Returns true if a fresh snapshot was acquired.
  bool acquire() noexcept {
    const u32 cur = shared_.load(std::memory_order_relaxed);
    if ((cur & kFreshBit) == 0)
      return false;
    // read_idx_ encodes (slot ^ 2u) so zero-initialized memory starts at slot 2.
    const u32 cur_read_slot = read_idx_ ^ 2u;
    const u32 prev = shared_.exchange(cur_read_slot ^ 1u, std::memory_order_acq_rel);
    const u32 new_read_slot = (prev & kIndexMask) ^ 1u;
    read_idx_ = new_read_slot ^ 2u;
    return true;
  }

  // Render thread: read the currently held front buffer.
  const T& read_buf() const noexcept { return slots_[read_idx_ ^ 2u]; }

 private:
  static constexpr u32 kIndexMask = 0x3u;
  static constexpr u32 kFreshBit = 0x4u;

  std::array<T, 3> slots_{};
  alignas(64) u32 write_idx_ = 0;         // logical write slot = write_idx_ (init: 0)
  u32 last_idx_ = 0;                      // slot of the last publish (valid once published_)
  bool published_ = false;
  alignas(64) std::atomic<u32> shared_{0};  // logical shared slot = (raw & 3) ^ 1 (init: 1)
  alignas(64) u32 read_idx_ = 0;          // logical read slot = read_idx_ ^ 2 (init: 2)
};

}  // namespace gz
