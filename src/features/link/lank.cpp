#include "features/link/lank.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#include "app/lang.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "core/containers.hpp"
#include "core/string.hpp"
#include "features/link/age.hpp"
#include "features/link/remake.hpp"
#include "game/game_patch.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {

constexpr usize kPrefixLen = 13;  // "Player_Child_" / "Player_Adult_"
constexpr std::string_view kChildPrefix = "Player_Child_";
constexpr std::string_view kAdultPrefix = "Player_Adult_";
constexpr std::string_view kKey = "ModelProjectName";
constexpr std::array<std::string_view, 6> kSharedSets = {{
    "Demo_Animation",
    "01_Animation",
    "02_Animation",
    "03_Animation",
    "04_Animation",
    "Cba_Animation",
}};
constexpr std::array<std::string_view, 2> kAdultOnly = {{
    "Player_Adult_02_H_Animation",
    "Player_Dark_Animation",
}};
constexpr u32 kAnchor = 0x79616C50u;  // "Play" LE

constexpr std::array<std::string_view, 3> kModeNames = {{"nothing", "lank", "lonk"}};

bool string_at(std::span<const u8> data, usize at, std::string_view s) noexcept {
  const usize n = s.size() + 1;
  if (at > data.size() || n > data.size() - at)
    return false;
  for (usize i = 0; i < s.size(); ++i) {
    if (data[at + i] != static_cast<u8>(s[i]))
      return false;
  }
  return data[at + s.size()] == 0;
}

bool same_prefix(const u8* p, std::string_view prefix) noexcept {
  for (usize i = 0; i < kPrefixLen; ++i) {
    if (p[i] != static_cast<u8>(prefix[i]))
      return false;
  }
  return true;
}

bool shared_name_at(std::span<const u8> data, usize at) noexcept {
  if (at > data.size() || data.size() - at < kPrefixLen)
    return false;
  if (!same_prefix(data.data() + at, kChildPrefix) &&
      !same_prefix(data.data() + at, kAdultPrefix)) {
    return false;
  }
  return std::ranges::any_of(kSharedSets,
                             [&](std::string_view suffix) { return string_at(data, at + kPrefixLen, suffix); });
}

i32 fix_lank_patch(const game::GamePatch& patch, std::span<u8> data, bool on) noexcept {
  return lank_swap_names(data, static_cast<int>(patch.user), on);
}

constinit std::array<game::GamePatch, 2> g_patches = {{
    {
        "content:/Pack/Actor/Player_Child.pack.zs",
        "Component/AnimationParam/Player_Child.engine__component__AnimationParam.bgyml",
        fix_lank_patch,
        kAnchor,
        128,
        320,
        1u << 20,
        kLankChild,
        false,
        false,
        {},
    },
    {
        "content:/Pack/Actor/Player_Adult.pack.zs",
        "Component/AnimationParam/Player.engine__component__AnimationParam.bgyml",
        fix_lank_patch,
        kAnchor,
        128,
        320,
        1u << 20,
        kLankAdult,
        false,
        false,
        {},
    },
}};

// The age the map Link is in was made for, by its name; the age he is when it has none.
int current_map_age() noexcept {
  const auto map = game::current_map();
  const std::string_view name = map.view();
  for (usize i = 0; i < name.size(); ++i) {
    const std::string_view tail = sv_slice(name, i);
    if (tail.starts_with("_Child"))
      return kAgeChild;
    if (tail.starts_with("_Adult"))
      return kAgeAdult;
  }
  return age_feature().current();
}

void on_apply_action() noexcept {
  if (g_lank.apply())
    app::menu_system().set_open(false);  // so the reload can be watched
}

}  // namespace

i32 lank_swap_names(std::span<u8> data, int age, bool on) noexcept {
  usize key = 0;
  while (key < data.size() && !string_at(data, key, kKey))
    ++key;
  if (key >= data.size())
    return -1;

  FixedVec<usize, 2 * kSharedSets.size()> names{};
  bool adult_list = false;
  for (usize at = key + kKey.size() + 1; at < data.size(); ++at) {
    if (data[at - 1] != 0)
      continue;
    if (shared_name_at(data, at) && !names.push_back(at))
      return -1;
    adult_list = adult_list ||
                 std::ranges::any_of(kAdultOnly, [&](std::string_view a) { return string_at(data, at, a); });
  }
  if (names.size() != kSharedSets.size() || (adult_list ? kLankAdult : kLankChild) != age)
    return -1;

  const std::string_view want = ((age == kLankChild) == on) ? kAdultPrefix : kChildPrefix;
  i32 changed = 0;
  for (const usize at : names) {
    if (!same_prefix(data.data() + at, want)) {
      std::memcpy(data.data() + at, want.data(), kPrefixLen);
      ++changed;
    }
  }
  return changed;
}

constinit LankFeature g_lank{};

const char* LankFeature::on_module_init(uptr /*main_base*/) noexcept {
  (void)game::game_patch_add(&g_patches[0]);
  (void)game::game_patch_add(&g_patches[1]);
  return nullptr;
}

void LankFeature::mode_choose(int mode) noexcept {
  if (mode >= kLankModeOff && mode <= kLankModeLonk) {
    lank_enabled = (mode == kLankModeLank);
    lonk_enabled = (mode == kLankModeLonk);
  }
}

bool LankFeature::apply() noexcept {
  if (!game::game_patch_available())
    return false;
  if (remake_feature().pending()) {
    render::post_notice("link is being made again: wait for it");
    return false;
  }
  const bool made = game::link_actor() != 0 && age_feature().current() >= 0;
  const int age = mode_chosen() == kLankModeLank
                      ? kAgeChild
                      : (mode_chosen() == kLankModeLonk ? kAgeAdult : current_map_age());
  if (mode_chosen() == applied_ && (!made || age_feature().current() == age)) {
    render::post_notice("already applied");
    return false;
  }

  applied_ = mode_chosen();
  game::game_patch_set(&g_patches[0], applied_ == kLankModeLank);
  game::game_patch_set(&g_patches[1], applied_ == kLankModeLonk);
  if (applied_ != kLankModeOff) {
    age_feature().set_override(age);
    set_override_ = true;
  } else if (set_override_) {
    age_feature().set_override(kAgeNone);
    set_override_ = false;
  }
  platform::log_printf("lank / lonk: %.*s applied", static_cast<int>(kModeNames[static_cast<usize>(applied_)].size()),
                       kModeNames[static_cast<usize>(applied_)].data());
  if (!made) {  // before a file is loaded: Link will be made with it anyway
    render::post_notice("applied: it shows when a file is loaded");
    return false;
  }
  return remake_feature().start(age);
}

void LankFeature::on_menu(app::MenuBuilder& root) noexcept {
  if (!game::game_patch_available())
    return;  // the file hooks couldn't be put in
  root.submenu("link", [&](app::MenuBuilder& link) {
    link.submenu("lank / lonk mode (beta)", [&](app::MenuBuilder& sub) {
      sub.choice(
             "mode", [this]() noexcept -> i32 { return mode_chosen(); },
             [this](i32 m) noexcept { mode_choose(m); }, kModeNames)
          .hint("lank: a tall child; lonk: a small adult; nothing: link as the game has him")
          .action("apply and reload", on_apply_action)
          .hint("beta, edits the game's files in memory; reloads this map with link as the mode has him")
          .back("return")
          .blank()
          .dynamic_value("", [](StringSink& out) noexcept {
            const FixedString<32> mode(app::tr(kModeNames[static_cast<usize>(g_lank.mode_applied())]));
            const FixedString<32> reloading(remake_feature().pending() ? app::tr(", reloading") : "");
            app::trf(out, "applied: %s%s", mode.c_str(), reloading.c_str());
          });
    });
  });
}

bool LankFeature::remote_lank(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "off") || iequals(args, "nothing")) {
    mode_choose(kLankModeOff);
    (void)apply();
    out.cat("lank=off\n");
    return true;
  }
  for (const int mode : {kLankModeLank, kLankModeLonk}) {
    if (!iequals(args, kModeNames[static_cast<usize>(mode)]))
      continue;
    mode_choose(mode_chosen() == mode ? kLankModeOff : mode);
    (void)apply();
    out.cat(kModeNames[static_cast<usize>(mode)], mode_chosen() == mode ? "=on\n" : "=off\n");
    return true;
  }
  out.cat("err: lank <off|lank|lonk>\n");
  return true;
}

std::span<const app::FeatureVerb> LankFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "lank", &LankFeature::remote_lank, "lank off|lank|lonk",
          "Lank / lonk mode, applied at once: `lank` or `lonk` chooses that mode (or turns it "
          "off when it is the one chosen); `off` turns it off.")};
  return kVerbs;
}

}  // namespace gz::features
