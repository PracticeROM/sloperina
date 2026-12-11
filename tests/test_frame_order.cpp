// The frame hook's order of the features' per-frame work against the original's (ootgz.c frame()).
#include <cassert>
#include <cstdio>

#include "app/feature.hpp"
#include "features/debug/cuccotest.hpp"
#include "features/debug/flaglog.hpp"
#include "features/debug/frametrace.hpp"
#include "features/link/cheats.hpp"
#include "features/link/levitate.hpp"
#include "features/link/link_menu.hpp"
#include "features/link/lock.hpp"
#include "features/link/position.hpp"
#include "features/link/title.hpp"
#include "features/saves/memfile.hpp"
#include "features/saves/savebackup.hpp"
#include "features/scene/eventskip.hpp"
#include "features/scene/warp.hpp"
#include "features/debug/actors_menu.hpp"

using namespace gz;
using namespace gz::app;

namespace {

int at(FrameStepKind kind, const Feature* f) {
  const auto order = frame_order();
  for (usize i = 0; i < order.size(); ++i)
    if (order[i].kind == kind && order[i].feature == f)
      return static_cast<int>(i);
  return -1;
}

int step(FrameStepKind kind) { return at(kind, nullptr); }
int frame(const Feature& f) { return at(FrameStepKind::Frame, &f); }

}  // namespace

int main() {
  // Every feature's frame once (but the flag log's first pass and the captures' write, which come
  // before the controller is read); the runtime's steps once.
  for (const Feature* f : feature_registry()) {
    int frames = 0;
    for (const FrameStep& s : frame_order())
      frames += s.kind == FrameStepKind::Frame && s.feature == f ? 1 : 0;
    const bool outside = f == &features::flaglog_feature() || f == &features::frametrace_feature();
    if (frames != (outside ? 0 : 1)) {
      std::fprintf(stderr, "frame order: %.*s has %d frames\n", static_cast<int>(f->name().size()),
                   f->name().data(), frames);
      assert(false);
    }
  }
  // The end-of-frame work there is: the cucco test's presses, the flag log's second pass.
  assert(at(FrameStepKind::FrameEnd, &features::cuccotest_feature()) ==
         frame(features::cuccotest_feature()) + 1);
  for (const FrameStep& s : frame_order())
    assert((s.kind == FrameStepKind::Frame || s.kind == FrameStepKind::FrameEnd) == (s.feature != nullptr));
  for (auto k : {FrameStepKind::GamePatch, FrameStepKind::Jobs, FrameStepKind::GameImage,
                 FrameStepKind::Settings, FrameStepKind::LogFlush})
    assert(step(k) >= 0);

  // The original's order where it decides something within a frame.
  assert(frame(features::actors_menu_feature()) == 0);  // right after the menu
  assert(frame(features::levitate_feature()) < frame(features::position_feature()));
  assert(frame(features::position_feature()) < frame(features::lock_feature()));
  assert(frame(features::warp_feature()) + 1 == frame(features::title_feature()));
  assert(frame(features::title_feature()) + 1 == frame(features::eventskip_feature()));
  assert(step(FrameStepKind::GamePatch) + 1 == frame(features::memfile_feature()));
  assert(frame(features::memfile_feature()) < frame(features::cheats_feature()));
  assert(frame(features::cheats_feature()) + 1 == frame(features::inventory_feature()));
  assert(frame(features::inventory_feature()) < step(FrameStepKind::Jobs));
  assert(step(FrameStepKind::Jobs) < step(FrameStepKind::Settings));
  assert(step(FrameStepKind::Settings) < step(FrameStepKind::LogFlush));
  assert(step(FrameStepKind::LogFlush) + 1 == at(FrameStepKind::FrameEnd, &features::flaglog_feature()));
  assert(at(FrameStepKind::FrameEnd, &features::flaglog_feature()) + 1 ==
         frame(features::savebackup_feature()));

  std::printf("test_frame_order: all checks passed\n");
  return 0;
}
