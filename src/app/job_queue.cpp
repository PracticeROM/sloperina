#include "app/job_queue.hpp"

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
  if (key != 0) {
    if (Entry* job = jobs_.find([key](const Entry& j) { return j.key == key; })) {
      *job = e;
      return true;
    }
  }
  return jobs_.push_back(e);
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
  const bool done = job.fn(job.state) == JobStatus::Done;
  if (jobs_.empty() || jobs_[0].serial != job.serial)
    return;  // replaced or cancelled while running: the new state stands
  if (done) {
    jobs_.remove_at(0);
  } else {
    jobs_[0].state = job.state;
    ++jobs_[0].state.step;
  }
}

}  // namespace gz::app
