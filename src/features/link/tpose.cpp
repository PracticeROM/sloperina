#include "features/link/tpose.hpp"

#include <array>

#include "app/remote.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "features/link/age.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"

namespace gz::features {

namespace off = game::off;

namespace {

constexpr u32 kMaxSlots = 16;
constexpr u64 kMinCapacity = 2;
constexpr u64 kMaxCapacity = 64;
constexpr u8 kFlagIn = 0x80;
constexpr u8 kFlagOut = 0x83;
constexpr u16 kFaceRoot = 0x6B;
constexpr u16 kSpine2Child = 0x0B;
constexpr u16 kSpine2Adult = 0x06;

struct Face {
  uptr b1 = 0;  // entry 1's bone half
  bool glitched = false;
};

// Table T is the Face layer's, with either mask (spine_2: this age's Spine_2).
std::optional<Face> face_table(const game::GameEnv& env, uptr t, u16 spine_2) noexcept {
  auto& mem = *env.mem;
  const uptr inner = t ? env.follow(t, {off::kBoneTableInner}).value_or(0) : 0;
  if (!inner || !mem.is_mapped(inner, off::kBoneInnerBones.end(), platform::MemPerm::Read))
    return std::nullopt;
  const u64 capacity = env.read_or(inner, off::kBoneInnerCap);
  if (capacity < kMinCapacity || capacity > kMaxCapacity)
    return std::nullopt;
  const uptr flags = env.read_ptr(inner, off::kBoneInnerFlags);
  const uptr bones = env.read_ptr(inner, off::kBoneInnerBones);
  if (!flags || !bones || (bones & 3u) != 0 || !mem.is_mapped(flags, 2, platform::MemPerm::Read) ||
      !mem.is_mapped(bones, 2 * off::kBoneEntrySize, platform::MemPerm::ReadWrite)) {
    return std::nullopt;
  }
  if (env.read_or<u8>(flags) != kFlagOut || env.read_or<u8>(flags + 1) != kFlagIn ||
      env.read_or(bones, off::kBoneEntryBone, 1) != 0) {
    return std::nullopt;
  }
  const uptr entry1 = bones + off::kBoneEntrySize;
  const u16 b1 = env.read_or(entry1, off::kBoneEntryBone);
  if (b1 != kFaceRoot && b1 != spine_2)
    return std::nullopt;
  return Face{entry1 + off::kBoneEntryBone, b1 == spine_2};
}

}  // namespace

constinit TPoseFeature g_tpose{};

void TPoseFeature::on_frame(bool /*menu_open*/) noexcept {
  if (!enabled)
    return;
  u16 spine_2 = 0;
  if (const auto face = find_face(spine_2); face.has_value() && !face->glitched)
    (void)game::active_env().mem->write<u16>(face->b1, spine_2);
}

void TPoseFeature::set(bool on) noexcept {
  enabled = on;
  u16 spine_2 = 0;
  const auto face = find_face(spine_2);
  if (!face.has_value())
    return;
  if (on)
    (void)game::active_env().mem->write<u16>(face->b1, spine_2);
  else if (face->glitched)
    (void)game::active_env().mem->write<u16>(face->b1, kFaceRoot);
}

// The Face layer's mask table and this age's Spine_2.
std::optional<TPoseFeature::Face> TPoseFeature::find_face(u16& spine_2) noexcept {
  const int age = age_feature().current();
  if (age < 0)
    return std::nullopt;
  spine_2 = age == kAgeChild ? kSpine2Child : kSpine2Adult;
  const auto& env = game::active_env();
  if (!env)
    return std::nullopt;
  auto& mem = *env.mem;
  const uptr actor = game::link_actor();
  const uptr slots =
      actor ? env.follow(actor, {off::kActorComponents, off::kCompAnim, off::kAnimNext, off::kAnimNext}).value_or(0)
            : 0;
  if (!slots || !mem.is_mapped(slots + off::kAnimSlotCount, 4, platform::MemPerm::Read))
    return std::nullopt;
  const u32 count = env.read_or(slots, off::kAnimSlotCount);
  const uptr entries = env.follow(slots, {off::kAnimSlots}).value_or(0);
  if (count == 0 || count > kMaxSlots || !entries ||
      !mem.is_mapped(entries, static_cast<usize>(count) * off::kAnimSlotSize, platform::MemPerm::Read)) {
    return std::nullopt;
  }
  for (u32 i = 0; i < count; ++i) {
    const uptr object = env.read_ptr(entries + static_cast<uptr>(i) * off::kAnimSlotSize);
    const uptr table = object ? env.follow(object, {off::kAnimBoneTable}).value_or(0) : 0;
    if (const auto face = face_table(env, table, spine_2))
      return Face{face->b1, face->glitched};
  }
  if (reported_ != actor) {  // once per Link, not every frame
    reported_ = actor;
    platform::log_raw("tpose: no Face mask table found");
  }
  return std::nullopt;
}

void TPoseFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("link", [&](app::MenuBuilder& link) {
    link.submenu("actions", [&](app::MenuBuilder& sub) {
      sub.check("bomb t-pose", [this]() noexcept { return enabled; },
                [this](bool on) noexcept { set(on); })
          .hint("the ocarina breath glitch: Link t-poses running with a bomb; untick also clears the real one");
    });
  });
}

bool TPoseFeature::remote_tpose(std::string_view args, StringSink& out) noexcept {
  bool on = enabled;
  (void)app::remote_toggle_flag("tpose", args, on, out);
  if (on != enabled)
    set(on);
  return true;
}

std::span<const app::FeatureVerb> TPoseFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("tpose", &TPoseFeature::remote_tpose)};
  return kVerbs;
}

}  // namespace gz::features
