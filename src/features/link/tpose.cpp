#include "features/link/tpose.hpp"

#include <array>

#include "app/remote.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "game/offsets.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"

namespace gz::features {

namespace {

constexpr u32 kComponentsAs = 0x40;
constexpr u32 kAsNext = 0x18;
constexpr u32 kSlotsCount = 0x18;
constexpr u32 kSlotsEntries = 0x20;
constexpr u32 kSlotStride = 0x48;
constexpr u32 kTablePtr = 0x17198;
constexpr u32 kTableInner = 0x08;
constexpr u32 kInnerCap = 0x08;
constexpr u32 kInnerFlags = 0x10;
constexpr u32 kInnerBones = 0x28;
constexpr u16 kFaceRoot = 0x6B;
constexpr u16 kSpine2Child = 0x0B;
constexpr u16 kSpine2Adult = 0x06;

// Follows the pointer chain base->[o0]->[o1]...; the final pointer, or 0 if any link is bad.
uptr chase(const game::GameEnv& env, uptr base, std::initializer_list<u32> offsets) noexcept {
  for (const u32 off : offsets) {
    const auto next = env.ptr(base).follow(off);
    if (!next)
      return 0;
    base = next->addr();
  }
  return base;
}

}  // namespace

constinit TPoseFeature g_tpose{};

void TPoseFeature::on_frame(bool /*menu_open*/) noexcept {
  if (enabled)
    apply();
}

void TPoseFeature::set(bool on) noexcept {
  enabled = on;
  apply();
}

void TPoseFeature::apply() noexcept {
  const auto env = game::active_env();
  if (!env.mem)
    return;
  const uptr actor = game::link_actor();
  if (!actor)
    return;

  auto& mem = *env.mem;
  const uptr slots = chase(env, actor, {game::off::kActorComponents, kComponentsAs, kAsNext, kAsNext});
  if (!slots)
    return;

  auto count = mem.read<i32>(slots + kSlotsCount);
  if (!count || *count <= 0 || *count > 16)
    return;

  bool is_child = true;
  if (auto gd = game::active_gamedata(); gd.has_value())
    is_child = gd->get_bool(game::field::kIsChildhood).value_or(true);
  const u16 spine2 = is_child ? kSpine2Child : kSpine2Adult;
  const u16 want = enabled ? spine2 : kFaceRoot;

  for (i32 i = 0; i < *count; ++i) {
    const uptr inner = chase(
        env, slots, {kSlotsEntries + static_cast<u32>(i) * kSlotStride, kTablePtr, kTableInner});
    if (!inner)
      continue;
    auto cap = mem.read<u64>(inner + kInnerCap);
    auto flags = mem.read_ptr(inner + kInnerFlags);
    auto bones = mem.read_ptr(inner + kInnerBones);
    if (!cap || *cap < 2 || *cap > 64 || !flags || !bones || (*bones & 3u) != 0)
      continue;
    auto f0 = mem.read<u8>(*flags);
    auto f1 = mem.read<u8>(*flags + 1);
    auto b1 = mem.read<u16>(*bones + 4 + 2);
    if (f0 && f1 && b1 && *f0 == 0x83 && *f1 == 0x80 &&
        (*b1 == kFaceRoot || *b1 == kSpine2Child || *b1 == kSpine2Adult)) {
      // Off: only the spine bone of this age is put back to the face root.
      if (*b1 != want && (enabled || *b1 == spine2))
        (void)mem.write<u16>(*bones + 4 + 2, want);
      return;
    }
  }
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
