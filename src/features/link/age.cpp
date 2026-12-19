#include "features/link/age.hpp"

#include <array>

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "core/hash.hpp"
#include "core/string.hpp"
#include "features/scene/warp.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {

constexpr u32 kFieldOtherWeapon = "PlayerStatus.AnotherEraEquipWeapon"_mmh3;
constexpr u32 kFieldOtherShield = "PlayerStatus.AnotherEraEquipShield"_mmh3;
constexpr u32 kFieldSetChildManually = "DebugParam.IsSetChildhoodManually"_mmh3;
constexpr u32 kOverrideAfterReserved = 900;
constexpr u32 kOverrideMaxFrames = 2400;

constexpr std::array<std::string_view, 3> kOverrideLabels = {{"disabled", "child", "adult"}};

const warp_map_t* find_warp_map(std::string_view name) noexcept {
  for (const warp_map_t& wm : game::data::warp_maps()) {
    if (name == wm.name)
      return &wm;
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

// Where a reload goes: a map and start point from the warp list, or for a map the list doesn't name (houses,
// shops...) its last start point, arriving as from a warp song (no starter actor needed).
struct ReloadTarget {
  std::string_view map;
  std::string_view spawn;
  bool has_starter = false;
  std::string_view event;
};

ReloadTarget listed_spawn(const spawn_t& sp, std::string_view map) noexcept {
  return {map, sp.pos, sp.starter != 0, sp.event};
}

// The spawn to reload map at: the start point Link last arrived at, else an entrance an exit leads to, else the
// map's first.
bool find_reload_spawn(const warp_map_t& wm, std::string_view last_start, ReloadTarget& out) noexcept {
  if (wm.n <= 0)
    return false;
  const auto spawns = game::data::spawns_for(wm);
  if (!last_start.empty()) {
    for (const spawn_t& sp : spawns) {
      if (last_start == sp.pos) {
        out = listed_spawn(sp, wm.name);
        return true;
      }
    }
  }
  for (const spawn_t& sp : spawns) {
    if (sp.starter != 0) {
      out = listed_spawn(sp, wm.name);
      return true;
    }
  }
  out = listed_spawn(spawns.front(), wm.name);
  return true;
}

bool pick_reload_target(std::string_view map_name, std::string_view last_start, bool allow_fallback_pos,
                        ReloadTarget& out) noexcept {
  if (const warp_map_t* wm = find_warp_map(map_name))
    return find_reload_spawn(*wm, last_start, out);
  if (last_start.empty() && !allow_fallback_pos)
    return false;
  out = {map_name, last_start.empty() ? std::string_view{"StartPos_00"} : last_start, false, {}};
  return true;
}

// The spawn the last warp went to in map `map_name`, as the warp list has it (a map it doesn't name: no starter).
bool last_warp_target(std::string_view map_name, ReloadTarget& out) noexcept {
  const std::string_view spawn = warp_feature().last_target_spawn();
  if (spawn.empty() || warp_feature().last_target_map() != map_name)
    return false;
  out = {map_name, spawn, false, {}};
  if (const warp_map_t* wm = find_warp_map(map_name)) {
    for (const spawn_t& sp : game::data::spawns_for(*wm)) {
      if (spawn == sp.pos) {
        out = listed_spawn(sp, map_name);
        break;
      }
    }
  }
  return true;
}

// The menu's action and the bind (which runs only with the menu closed).
void act_reload() noexcept { g_age.reload_map(); }

}  // namespace

constinit AgeFeature g_age{};

void AgeFeature::reload_map() noexcept {
  render::post_noticef("reload map (%s)", wanted() == kAgeAdult ? "adult" : "child");
  (void)reload_scene();
  app::menu_system().set_open(false);  // so the reload can be watched
}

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

void AgeFeature::apply_age(int age) noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  const bool to_child = (age == kAgeChild);
  {
    const auto sword = gd->get_str(game::field::kEquipWeapon);
    const auto shield = gd->get_str(game::field::kEquipShield);
    const std::string_view sword_name = sword ? sword->view() : std::string_view{"?"};
    const std::string_view shield_name = shield ? shield->view() : std::string_view{"?"};
    platform::log_printf("age: %s (sword %.*s, shield %.*s)", to_child ? "child" : "adult",
                         static_cast<int>(sword_name.size()), sword_name.data(),
                         static_cast<int>(shield_name.size()), shield_name.data());
  }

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
    // Adult-only tunics and boots come off; anything else stays on.
    for (const u32 slot : {game::field::kEquipTunic, game::field::kEquipBoots}) {
      const auto item = gd->get_str(slot);
      if (item.has_value() && item->view().starts_with("Armor_Adult_"))
        (void)gd->set_str(slot, "");
    }
  }
  (void)gd->set_bool(game::field::kIsChildhood, to_child);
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
  platform::log_printf("override age: override %s", on ? "on" : "off");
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
  hold_started_ = game::frame_counter();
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
  if (cur < 0) {
    render::post_notice("override age: game data not found");
    return;
  }
  force_age(override_age_, cur);
}

bool AgeFeature::reload_scene() noexcept {
  auto gd = game::active_gamedata();
  const auto cur_map = gd ? gd->get_str(game::field::kCurrentMap) : std::nullopt;
  const int cur_age = current();
  if (!cur_map.has_value() || cur_map->empty() || cur_age < 0) {
    render::post_notice("can't reload: game data not found");
    return false;
  }
  const int target_age = wanted();
  FixedString<64> target_map{};
  if (!resolve_age_version(cur_map->view(), target_age, target_map)) {
    render::post_notice(target_age == kAgeChild ? "this map has no child version"
                                                : "this map has no adult version");
    return false;
  }

  const auto last_start = gd->get_str(game::field::kReservedSpawn).value_or(FixedString<64>{});
  platform::log_printf("reload: %.*s -> %.*s, last start point \"%.*s\", age %d -> %d",
                       static_cast<int>(cur_map->size()), cur_map->view().data(),
                       static_cast<int>(target_map.size()), target_map.data(),
                       static_cast<int>(last_start.size()), last_start.view().data(), cur_age, target_age);
  ReloadTarget target{};
  if (!pick_reload_target(target_map.view(), last_start.view(), false, target)) {
    render::post_notice("can't reload: no start point known for this map");
    return false;
  }

  if (target_age != cur_age) {
    if (undo_age_ < 0)
      remember_age(cur_age);
    else if (target_age == undo_age_)
      undo_age_ = kAgeNone;  // a second reload, back to the age the map is loaded at
    apply_age(target_age);
  }
  wanted_age_ = kAgeNone;
  return warp_feature().start_warp(target.map, target.spawn, target.has_starter, target.event, false);
}

bool AgeFeature::reload_map_as(int age) noexcept {
  auto gd = game::active_gamedata();
  const auto cur_map = gd ? gd->get_str(game::field::kCurrentMap) : std::nullopt;
  const int cur_age = current();
  if (!cur_map.has_value() || cur_map->empty() || cur_age < 0) {
    render::post_notice("can't reload: game data not found");
    return false;
  }
  const auto last_start = gd->get_str(game::field::kReservedSpawn).value_or(FixedString<64>{});
  ReloadTarget target{};
  if (!pick_reload_target(cur_map->view(), last_start.view(), false, target)) {
    render::post_notice("can't reload: no start point known for this map");
    return false;
  }
  // He came by a warp from the menu: back to that spawn, not the map's first.
  if (last_start.empty())
    (void)last_warp_target(cur_map->view(), target);
  // The spawn may point into the warp's own copy of its name, which the new warp overwrites.
  FixedString<64> spawn_name{};
  spawn_name.assign(target.spawn);
  platform::log_printf("reload: %.*s as %s at %.*s, last start point \"%.*s\", age %d -> %d",
                       static_cast<int>(cur_map->size()), cur_map->view().data(),
                       age == kAgeChild ? "child" : "adult", static_cast<int>(spawn_name.size()),
                       spawn_name.data(), static_cast<int>(last_start.size()), last_start.view().data(),
                       cur_age, age);
  force_age(age == kAgeChild ? kAgeChild : kAgeAdult, cur_age);
  (void)warp_feature().start_warp(cur_map->view(), spawn_name.view(), target.has_starter, target.event, false);
  return true;
}

bool AgeFeature::warp_to_silent(std::string_view map_name, std::string_view last_start,
                                bool have_pos) noexcept {
  ReloadTarget target{};
  if (map_name.empty() || !pick_reload_target(map_name, last_start, have_pos, target))
    return false;
  platform::log_printf("reload: %.*s, start point \"%.*s\" (memfile load)", static_cast<int>(map_name.size()),
                       map_name.data(), static_cast<int>(target.spawn.size()), target.spawn.data());
  wanted_age_ = kAgeNone;  // the caller's game data says the age
  undo_age_ = kAgeNone;
  // false when the game refused the map change (a silent warp doesn't fall back to an exit)
  return warp_feature().start_warp(target.map, target.spawn, target.has_starter, target.event, true);
}

void AgeFeature::override_age_frame() noexcept {
  if (!holding_override_)
    return;
  const u32 now = game::frame_counter();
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
  if (!menu_open && app::binds().triggered(app::Command::ReloadMap))  // unbound unless given buttons
    act_reload();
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
      render::post_notice("age change undone: the map didn't reload");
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
            "age", [this]() noexcept -> i32 { return wanted(); },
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
        .blank()  // what can only be read, under return after a blank line
        .dynamic_value("",
                       [](StringSink& out) noexcept {
                         const auto map = game::current_map();
                         const FixedString<64> name(map.empty() ? std::string_view{"-"} : map.view());
                         app::trf(out, "current  %s", name.c_str());
                       })
        .dynamic_value("", [](StringSink& out) noexcept {
          FixedString<96> state;
          auto ss = state.sink();
          warp_feature().format_state(ss);
          app::trf(out, "warp     %s", state.c_str());
        });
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

bool AgeFeature::remote_reload(std::string_view args, StringSink& out) noexcept {
  if (!args.empty())
    return app::reply_err(out, "reload takes no arguments");
  if (!reload_scene())
    return app::reply_err(out, "reload failed");
  // The game refused the reload's event: the warp waits for an exit instead.
  out.cat(warp_feature().requested() ? "reload ok\n"
                                     : "reload armed: the next exit Link takes reloads the map\n");
  return true;
}

std::span<const app::FeatureVerb> AgeFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb(
          "age", &AgeFeature::remote_age, "age child|adult | age override off|child|adult",
          "`child` / `adult` sets the game's own age field; `override` sets **warps > override "
          "age**."),
      app::feature_verb(
          "reload", &AgeFeature::remote_reload, "reload",
          "Reloads the map. If the game refuses the warp, it is armed instead: the next exit "
          "Link takes reloads the map.")};
  return kVerbs;
}

}  // namespace gz::features
