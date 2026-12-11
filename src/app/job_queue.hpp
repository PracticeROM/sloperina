#pragma once

#include <array>

#include "core/containers.hpp"
#include "core/types.hpp"

namespace gz::app {

using JobKey = u32;

constexpr JobKey make_job_key(u8 kind, u32 id) noexcept {
  return (static_cast<u32>(kind) << 24) | (id & 0xFFFFFFu);
}

enum class JobStatus : u8 {
  Continue = 0,
  Done = 1,
};

struct JobState {
  u32 step = 0;
  std::array<u64, 4> args{};
};

// One-step-per-frame deferred job queue with typed JobKey replacement/deduplication.
class JobQueue {
 public:
  using KeyedStepFn = JobStatus (*)(JobState& state) noexcept;

  constexpr JobQueue() noexcept = default;

  bool submit(JobKey key, KeyedStepFn fn, std::array<u64, 4> args = {}) noexcept;
  bool is_pending(JobKey key) const noexcept;
  bool cancel(JobKey key) noexcept;

  void tick() noexcept;
  void clear() noexcept { jobs_.clear(); }
  bool empty() const noexcept { return jobs_.empty(); }
  usize size() const noexcept { return jobs_.size(); }

 private:
  struct Entry {
    JobKey key = 0;
    KeyedStepFn fn = nullptr;
    JobState state{};
    u32 serial = 0;  // distinguishes a re-submitted job from the entry it replaced
  };

  // Frames; a job still running after this many steps is abandoned.
  static constexpr u32 kStepLimit = 600;

  FixedVec<Entry, 32> jobs_{};
  u32 next_serial_ = 0;
};

JobQueue& job_queue() noexcept;

}  // namespace gz::app
