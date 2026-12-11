#include "app/job_queue.hpp"

#include "platform/log.hpp"

namespace gz::app {

namespace {
constinit JobQueue g_jobs{};
}

JobQueue& job_queue() noexcept { return g_jobs; }

bool JobQueue::submit(JobKey key, KeyedStepFn fn, std::array<u64, 4> args) noexcept {
  if (!fn)
    return false;
  const Entry e{.key = key, .fn = fn, .state = JobState{.step = 0, .args = args},
                .serial = ++next_serial_};
  // Replaces a queued (not yet started) job with the same key; a running one finishes first.
  for (usize i = 1; i < jobs_.size(); ++i) {
    if (jobs_[i].key == key) {
      jobs_[i] = e;
      return true;
    }
  }
  if (!jobs_.empty() && jobs_[0].key == key && jobs_[0].state.step == 0) {
    jobs_[0] = e;
    return true;
  }
  if (!jobs_.push_back(e)) {
    platform::log_printf("job queue full, dropped %08x", key);
    return false;
  }
  return true;
}

bool JobQueue::is_pending(JobKey key) const noexcept {
  return key != 0 && jobs_.find([key](const Entry& j) { return j.key == key; }) != nullptr;
}

bool JobQueue::cancel(JobKey key) noexcept {
  return key != 0 && jobs_.erase_if([key](const Entry& j) { return j.key == key; }) > 0;
}

void JobQueue::tick() noexcept {
  if (jobs_.empty())
    return;
  // The step runs on a copy: it may submit (replace) or cancel its own key, or submit others,
  // which would leave a reference into jobs_ pointing at a different entry.
  Entry job = jobs_[0];
  bool done = job.fn(job.state) == JobStatus::Done;
  if (jobs_.empty() || jobs_[0].serial != job.serial)
    return;  // replaced or cancelled while running: the new state stands
  ++job.state.step;
  if (!done && job.state.step > kStepLimit) {
    platform::log_printf("job %08x abandoned after %u steps", job.key, job.state.step);
    done = true;
  }
  if (done)
    jobs_.remove_at(0);
  else
    jobs_[0].state = job.state;
}

}  // namespace gz::app
