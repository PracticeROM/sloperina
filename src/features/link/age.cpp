#include "features/link/age.hpp"

#include <array>

#include "app/binds.hpp"
#include "app/runtime.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "core/hash.hpp"
#include "core/string.hpp"
#include "features/scene/warp.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr u32 kFieldOtherWeapon = "PlayerStatus.AnotherEraEquipWeapon"_mmh3;
constexpr u32 kFieldOtherShield = "PlayerStatus.AnotherEraEquipShield"_mmh3;
constexpr u32 kFieldSetChildManually = "DebugParam.IsSetChildhoodManually"_mmh3;
constexpr u32 kOverrideAfterReserved = 900;
constexpr u32 kOverrideMaxFrames = 2400;

constexpr std::array<std::string_view, 3> kOverrideLabels = {{"disabled", "child", "adult"}};

const warp_map_t* find_warp_map(std::string_view name) noexcept {
  for (int i = 0; i < data_n_warp_maps; ++i) {
    if (name == data_warp_maps[i].name)
      return &data_warp_maps[i];
  }
  return nullptr;
}

bool resolve_age_version(std::string_view name, int age, FixedString<64>& out) noexcept {
  out.clear();
  if (name == "HyruleCastle" || name == "GanonCastle") {
    out.assign(age == kAgeChild ? "HyruleCastle" : "GanonCastle");
    return true;
  }
  if (age == kAgeChild && name == "DinolfosStage")
    return false;

  usize suffix = std::string_view::npos;
  bool is_child_map = false;
  for (usize i = 0; i < name.size(); ++i) {
    const std::string_view tail = sv_slice(name, i);
    if (tail.starts_with("_Child")) {
      suffix = i;
      is_child_map = true;
      break;
    }
    if (tail.starts_with("_Adult")) {
      suffix = i;
      is_child_map = false;
      break;
    }
  }
  if (suffix == std::string_view::npos || (age == kAgeChild) == is_child_map) {
    out.assign(name);
    return true;
  }
  auto sink = out.sink();
  sink.cat(sv_slice(name, 0, suffix), age == kAgeChild ? "_Child" : "_Adult");
  return find_warp_map(out.view()) != nullptr;
}

bool pick_reload_target(std::string_view map_name, std::string_view last_start,
                        const warp_map_t*& out_map, const spawn_t*& out_spawn) noexcept {
  const warp_map_t* wm = find_warp_map(map_name);
  if (!wm || wm->n <= 0)
    return false;
  out_map = wm;
  if (!last_start.empty()) {
    for (int k = 0; k < wm->n; ++k) {
      const auto& sp = data_spawns[wm->first + k];
      if (last_start == sp.pos) {
        out_spawn = &sp;
        return true;
      }
    }
  }
  for (int k = 0; k < wm->n; ++k) {
    if (data_spawns[wm->first + k].starter != 0) {
      out_spawn = &data_spawns[wm->first + k];
      return true;
    }
  }
  out_spawn = &data_spawns[wm->first];
  return true;
}

void act_reload() noexcept {
  platform::log_printf("reload map (%s)", g_age.wanted() == kAgeAdult ? "adult" : "child");
  g_age.reload_scene();
}

}  // namespace

constinit AgeFeature g_age{};

int AgeFeature::current() const noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return kAgeNone;
  auto child = gd->get_bool(game::field::kIsChildhood);
  if (!child.has_value())
    return kAgeNone;
  return *child ? kAgeChild : kAgeAdult;
}

int AgeFeature::wanted() const noexcept {
  return wanted_age_ >= 0 ? wanted_age_ : current();
}

void AgeFeature::want(int age) noexcept {
  wanted_age_ = (age == kAgeAdult) ? kAgeAdult : kAgeChild;
}

void AgeFeature::set_child(bool child) noexcept {
  if (auto gd = game::active_gamedata(); gd.has_value())
    (void)gd->set_bool(game::field::kIsChildhood, child);
}

bool AgeFeature::map_has_version(std::string_view map_name, int age) const noexcept {
  FixedString<64> tmp{};
  return resolve_age_version(map_name, age, tmp);
}

void AgeFeature::apply_age(int age) noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  const bool to_child = (age == kAgeChild);
  (void)gd->set_bool(game::field::kIsChildhood, to_child);

  auto swap_str = [&](u32 a, u32 b) {
    auto sa = gd->get_str(a);
    auto sb = gd->get_str(b);
    if (sa.has_value() && sb.has_value()) {
      (void)gd->set_str(a, sb->view());
      (void)gd->set_str(b, sa->view());
    }
  };
  swap_str(game::field::kEquipWeapon, kFieldOtherWeapon);
  swap_str(game::field::kEquipShield, kFieldOtherShield);

  if (to_child) {
    (void)gd->set_str(game::field::kEquipTunic, "");
    (void)gd->set_str(game::field::kEquipBoots, "");
  }
}

// Records the age and tunic/boots to restore if the warp that follows is cancelled.
void AgeFeature::remember_age(int current_age) noexcept {
  undo_age_ = current_age;
  if (auto gd = game::active_gamedata(); gd.has_value()) {
    undo_tunic_.assign(gd->get_str(game::field::kEquipTunic).value_or(FixedString<64>{}).view());
    undo_boots_.assign(gd->get_str(game::field::kEquipBoots).value_or(FixedString<64>{}).view());
  }
}

void AgeFeature::hold_override(bool on) noexcept {
  if (holding_override_ == on)
    return;
  holding_override_ = on;
  if (auto gd = game::active_gamedata(); gd.has_value())
    (void)gd->set_bool(kFieldSetChildManually, on);
}

void AgeFeature::set_override(int age) noexcept {
  override_age_ = (age == kAgeChild || age == kAgeAdult) ? age : kAgeNone;
  override_idx_ = override_age_ + 1;
  if (override_age_ < 0)
    hold_override(false);
}

void AgeFeature::force_age(int age, int current_age) noexcept {
  if (age != current_age) {
    if (undo_age_ < 0) {
      remember_age(current_age);
    } else if (age == undo_age_) {
      undo_age_ = kAgeNone;
    }
    apply_age(age);
  }
  wanted_age_ = kAgeNone;
  hold_started_ = app::runtime_state().frames_run;
  hold_reserved_ = 0;
  holding_override_ = false;
  hold_override(true);
}

void AgeFeature::prepare_warp() noexcept {
  if (override_age_ < 0) {
    hold_override(false);
    return;
  }
  const int cur = current();
  if (cur < 0)
    return;
  force_age(override_age_, cur);
}

void AgeFeature::reload_scene() noexcept {
  auto gd = game::active_gamedata();
  const auto cur_map = gd ? gd->get_str(game::field::kCurrentMap) : std::nullopt;
  const int cur_age = current();
  if (!cur_map.has_value() || cur_map->empty() || cur_age < 0) {
    render::post_notice("can't reload: game data not found");
    return;
  }
  const int target_age = wanted();
  FixedString<64> target_map{};
  if (!resolve_age_version(cur_map->view(), target_age, target_map)) {
    render::post_notice(target_age == kAgeChild ? "this map has no child version"
                                                : "this map has no adult version");
    return;
  }

  const auto last_start = gd->get_str(game::field::kReservedSpawn).value_or(FixedString<64>{});
  platform::log_printf("reload: %.*s -> %.*s, last start point \"%.*s\", age %d -> %d",
                       static_cast<int>(cur_map->size()), cur_map->view().data(),
                       static_cast<int>(target_map.size()), target_map.data(),
                       static_cast<int>(last_start.size()), last_start.view().data(), cur_age, target_age);
  const warp_map_t* wm = nullptr;
  const spawn_t* sp = nullptr;
  if (!pick_reload_target(target_map.view(), last_start.view(), wm, sp)) {
    render::post_notice("can't reload: no start point known for this map");
    return;
  }
  const std::string_view spawn_name = sp->pos;
  const bool has_starter = sp->starter != 0;

  if (cur_age >= 0 && target_age >= 0 && target_age != cur_age) {
    if (undo_age_ < 0)
      remember_age(cur_age);
    apply_age(target_age);
  }
  wanted_age_ = kAgeNone;
  warp_feature().start_warp(target_map.view(), spawn_name, has_starter, {}, false);
  app::menu_system().set_open(false);
}

bool AgeFeature::reload_map_as(int age) noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return false;
  auto cur_map = gd->get_str(game::field::kCurrentMap);
  const int cur_age = current();
  if (!cur_map.has_value() || cur_map->empty() || cur_age < 0)
    return false;
  const auto last_start = gd->get_str(game::field::kReservedSpawn).value_or(FixedString<64>{});
  const warp_map_t* wm = nullptr;
  const spawn_t* sp = nullptr;
  if (!pick_reload_target(cur_map->view(), last_start.view(), wm, sp))
    return false;
  std::string_view spawn_name = sp->pos;
  const bool has_starter = sp->starter != 0;
  if (last_start.empty() && warp_feature().last_target_map() == cur_map->view() &&
      !warp_feature().last_target_spawn().empty()) {
    spawn_name = warp_feature().last_target_spawn();
  }
  force_age(age == kAgeChild ? kAgeChild : kAgeAdult, cur_age);
  warp_feature().start_warp(cur_map->view(), spawn_name, has_starter, {}, false);
  return true;
}

bool AgeFeature::warp_to_silent(std::string_view map_name, std::string_view last_start,
                                bool /*have_pos*/) noexcept {
  if (map_name.empty())
    return false;
  const warp_map_t* wm = nullptr;
  const spawn_t* sp = nullptr;
  if (!pick_reload_target(map_name, last_start, wm, sp))
    return false;
  wanted_age_ = kAgeNone;
  undo_age_ = kAgeNone;
  warp_feature().start_warp(wm->name, sp->pos, sp->starter != 0, {}, true);
  return true;
}

void AgeFeature::override_age_frame() noexcept {
  if (!holding_override_)
    return;
  const u32 now = app::runtime_state().frames_run;
  if (warp_feature().pending())
    hold_started_ = now;
  if (warp_feature().abandoned() || (now - hold_started_) > kOverrideMaxFrames) {
    hold_override(false);
    return;
  }
  if (!hold_reserved_ && !warp_feature().pending() && warp_feature().requested())
    hold_reserved_ = now ? now : 1u;
  if (hold_reserved_ && (now - hold_reserved_) > kOverrideAfterReserved) {
    hold_override(false);
    return;
  }
  if (auto gd = game::active_gamedata(); gd.has_value())
    (void)gd->set_bool(kFieldSetChildManually, true);
}

void AgeFeature::on_frame(bool menu_open) noexcept {
  override_age_frame();
  if (!menu_open && app::binds().triggered(app::Command::ReloadMap))
    reload_scene();
  if (undo_age_ < 0 || warp_feature().pending())
    return;
  if (warp_feature().abandoned()) {
    const int cur = current();
    if (cur >= 0 && cur != undo_age_) {
      apply_age(undo_age_);
      if (auto gd = game::active_gamedata(); gd.has_value()) {
        (void)gd->set_str(game::field::kEquipTunic, undo_tunic_.view());
        (void)gd->set_str(game::field::kEquipBoots, undo_boots_.view());
      }
      platform::log_raw("age: undone after warp cancelled");
    }
  }
  undo_age_ = kAgeNone;
}

void AgeFeature::on_menu(app::MenuBuilder& root) noexcept {
  static constexpr std::array<std::string_view, 2> kAgeChoices = {{"child", "adult"}};
  root.submenu("link", [&](app::MenuBuilder& link) {
    link.submenu("status", [&](app::MenuBuilder& st) {
      // The age the next reload map puts Link at.
      st.choice(
            "age", [this]() noexcept -> i32 { return wanted() == kAgeAdult ? 1 : 0; },
            [this](i32 i) noexcept { want(i == 0 ? kAgeChild : kAgeAdult); }, kAgeChoices)
          .hint("takes effect when the map reloads (link > scene interaction > reload map)");
    });
    link.submenu("scene interaction", [](app::MenuBuilder& sub) {
      sub.action("reload map", act_reload).hint("L: reload this map at the age set in link > status");
    });
  });
  root.submenu("warps", [&](app::MenuBuilder& warps) {
    warps.choice("override age", override_idx_, kOverrideLabels,
                 [this]() noexcept { set_override(override_idx_ - 1); })
        .hint("warp at this age, also into maps made for the other age (e.g. child in gerudo fortress)")
        .action("cancel warp", []() noexcept { warp_feature().cancel(); })
        .setting_toggle("arrival cutscenes", warp_feature().arrival_cutscenes)
        .back("return")
        .dynamic_value(
            "current",
            [](StringSink& out) noexcept {
              const auto map = game::current_map();
              out.cat(map.empty() ? std::string_view{"-"} : map.view());
            })
        .dynamic_value(
            "warp",
            [](StringSink& out) noexcept { warp_feature().format_state(out); })
        .footer_rows(2);
  });
}

bool AgeFeature::remote_age(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "child") || iequals(args, "adult")) {
    set_child(iequals(args, "child"));
    out.cat(iequals(args, "child") ? "age=child\n" : "age=adult\n");
  } else if (iequals(args, "override off")) {
    set_override(kAgeNone);
    out.cat("override=off\n");
  } else if (iequals(args, "override child")) {
    set_override(kAgeChild);
    out.cat("override=child\n");
  } else if (iequals(args, "override adult")) {
    set_override(kAgeAdult);
    out.cat("override=adult\n");
  } else {
    out.cat("err: age <child|adult|override off|child|adult>\n");
  }
  return true;
}

bool AgeFeature::remote_reload(std::string_view /*args*/, StringSink& out) noexcept {
  reload_scene();
  out.cat("reload ok\n");
  return true;
}

std::span<const app::FeatureVerb> AgeFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb("age", &AgeFeature::remote_age),
      app::feature_verb("reload", &AgeFeature::remote_reload)};
  return kVerbs;
}

}  // namespace gz::features
