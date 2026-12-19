#pragma once

#include <span>
#include <string_view>
#include <type_traits>

#include "app/verb_doc.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::platform {
struct InputArbitrator;
}

namespace gz::render {
struct UiFrame;
class Overlay3D;
}

namespace gz::app {

class SettingsVisitor;
class MenuBuilder;
struct FeatureVerb;

// Bolt-on extension contract: every feature implements this lightweight interface
// and registers itself as a constinit static instance in features/registry.cpp.
class Feature {
 protected:
  ~Feature() = default;

 public:
  virtual std::string_view name() const noexcept = 0;

  virtual const char* on_module_init(uptr /*main_base*/) noexcept { return nullptr; }
  virtual void on_init() noexcept {}
  virtual void on_input(platform::InputArbitrator& /*arb*/) noexcept {}
  virtual void on_frame(bool /*menu_open*/) noexcept {}
  virtual void on_frame_end() noexcept {}
  virtual void on_ui_frame(render::UiFrame& /*frame*/) noexcept {}
  virtual void on_overlay(render::Overlay3D& /*ov*/) noexcept {}
  virtual void on_menu(MenuBuilder& /*root*/) noexcept {}
  virtual void on_settings(SettingsVisitor& /*v*/) noexcept {}
  // The remote script verbs this feature answers.
  virtual std::span<const FeatureVerb> remote_verbs() const noexcept { return {}; }
};

// A remote script verb answered by a feature: `run` is called on the feature with the verb's
// arguments and returns false when the verb failed.
struct FeatureVerb {
  std::string_view name;
  bool (Feature::*run)(std::string_view args, StringSink& out) noexcept;
  [[no_unique_address]] VerbDoc doc;
};

// A FeatureVerb named `name` that calls `run` on a feature of type F, with its row of
// docs/REMOTE.md (`make remote-doc` after changing one).
template <typename F>
  requires std::is_base_of_v<Feature, F>
consteval FeatureVerb feature_verb(std::string_view name,
                                   [[maybe_unused]] bool (F::*run)(std::string_view,
                                                                   StringSink&) noexcept,
                                   std::string_view usage, std::string_view what) {
  return {name, static_cast<bool (Feature::*)(std::string_view, StringSink&) noexcept>(run),
          VerbDoc{usage, what}};
}

// Provided by src/features/registry.cpp (or empty default in minimal builds).
std::span<Feature* const> feature_registry() noexcept;

// One step of the frame hook's work: a feature's frame (its input flags
// set right after it), a feature's end of frame, or one of the runtime's own steps between them.
enum class FrameStepKind : u8 {
  Frame,      // on_frame, then on_input
  FrameEnd,   // on_frame_end
  GamePatch,  // the search for copies of switched game files
  Jobs,       // the job queue's step
  GameImage,  // the game's pictures, a little each frame
  Settings,   // settings.ini saved when changed
  LogFlush,   // log.txt written
};

struct FrameStep {
  FrameStepKind kind;
  Feature* feature = nullptr;
};

// The frame's steps between the menu and frame advance (registry.cpp). The flag log's first pass
// and the debugging captures' write come before the controller is read, outside this list.
std::span<const FrameStep> frame_order() noexcept;

template <typename Fn>
  requires std::is_invocable_v<Fn&, Feature&>
void for_each_feature(Fn&& fn) noexcept {
  for (Feature* f : feature_registry()) {
    if (f)
      fn(*f);
  }
}

}  // namespace gz::app
