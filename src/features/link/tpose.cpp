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

namespace {

constexpr u32 kComponentsAs = 0x40;
constexpr u32 kAsNext = 0x18;  // twice: [[components+0x40]+0x18]+0x18
constexpr u32 kSlotsCount = 0x18;
constexpr u32 kSlotsEntries = 0x20;
constexpr u32 kSlotEntrySize = 0x48;
constexpr i32 kMaxSlots = 16;
constexpr u32 kTablePtr = 0x17198;
constexpr u32 kTableInner = 0x08;
constexpr u32 kInnerCap = 0x08;
constexpr u32 kInnerFlags = 0x10;
constexpr u32 kInnerBones = 0x28;
constexpr u64 kMinCapacity = 2;
constexpr u64 kMaxCapacity = 64;
constexpr u8 kFlagIn = 0x80;
constexpr u8 kFlagOut = 0x83;
constexpr u32 kBoneHalf = 2;  // the bone is the u16 at +2 of each u32 entry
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
  const uptr inner = t ? env.follow(t, {kTableInner}).value_or(0) : 0;
  if (!inner || !mem.is_mapped(inner, kInnerBones + 8, platform::MemPerm::Read))
    return std::nullopt;
  const u64 capacity = env.read_or<u64>(inner + kInnerCap);
  if (capacity < kMinCapacity || capacity > kMaxCapacity)
    return std::nullopt;
  const uptr flags = env.read_ptr(inner + kInnerFlags);
  const uptr bones = env.read_ptr(inner + kInnerBones);
  if (!flags || !bones || (bones & 3u) != 0 || !mem.is_mapped(flags, 2, platform::MemPerm::Read) ||
      !mem.is_mapped(bones, 2 * 4, platform::MemPerm::ReadWrite)) {
    return std::nullopt;
  }
  if (env.read_or<u8>(flags) != kFlagOut || env.read_or<u8>(flags + 1) != kFlagIn ||
      env.read_or<u16>(bones + kBoneHalf, 1) != 0) {
    return std::nullopt;
  }
  const u16 b1 = env.read_or<u16>(bones + 4 + kBoneHalf);
  if (b1 != kFaceRoot && b1 != spine_2)
    return std::nullopt;
  return Face{bones + 4 + kBoneHalf, b1 == spine_2};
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
      actor ? env.follow(actor, {game::off::kActorComponents, kComponentsAs, kAsNext, kAsNext}).value_or(0) : 0;
  if (!slots || !mem.is_mapped(slots + kSlotsCount, 4, platform::MemPerm::Read))
    return std::nullopt;
  const i32 count = env.read_or<i32>(slots + kSlotsCount);
  const uptr entries = env.follow(slots, {kSlotsEntries}).value_or(0);
  if (count <= 0 || count > kMaxSlots || !entries ||
      !mem.is_mapped(entries, static_cast<usize>(count) * kSlotEntrySize, platform::MemPerm::Read)) {
    return std::nullopt;
  }
  for (i32 i = 0; i < count; ++i) {
    const uptr object = env.read_ptr(entries + static_cast<uptr>(i) * kSlotEntrySize);
    const uptr table = object ? env.follow(object, {kTablePtr}).value_or(0) : 0;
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
  static constexpr std::array kVerbs{app::feature_verb(
          "tpose", &TPoseFeature::remote_tpose, "tpose [on|off]",
          "**bomb t-pose** on or off; flips it when neither is given.")};
  return kVerbs;
}

}  // namespace gz::features
