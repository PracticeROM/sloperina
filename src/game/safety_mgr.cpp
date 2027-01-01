#include "game/safety_mgr.hpp"

#include <array>

#include "core/hash.hpp"
#include "game/env.hpp"
#include "platform/log.hpp"

namespace gz::game {

namespace {

constexpr u32 kSafetyEntryHint = 28;
constexpr u32 kMgrFlagsOff = 0x50;
constexpr u32 kMgrNameHashOff = 0x54;

// The safety settings the game names (their hashes are computed at compile time).
constexpr auto kSafetySettings = make_named_hashes(std::to_array<std::string_view>({
    "Common_DisableWarp",
    "Common_ShutterEnemy",
    "Default",
    "Defeat_Ganon",
    "Defeat_Ganon_InBattle",
    "DoorOfTime",
    "Get_Epona",
    "Get_StoneOfFire",
    "Get_StoneOfForest",
    "Get_StoneOfWater",
    "Get_StoneOfWater_MiddleBoss",
    "Market_Item_Bottle_TutorialEvent",
    "MiniGame",
    "MiniGame_PossibleWarp",
    "MiniGame_PossibleWarp_DiggingHole",
    "MiniGame_TimeStop",
    "SageOfFire",
    "SageOfForest",
    "SageOfForest_Step06",
    "SageOfShadow",
    "SageOfShadow_BattleOnShip",
    "SageOfShadow_BeforeBossRoom",
    "SageOfSpirit",
    "SageOfWater",
    "SageOfWater_MiddleBoss",
    "SubEvent_AllBossBattle",
    "SubEvent_GetStormSong",
    "SubEvent_GetStormSong_BeforeBossRoom",
}));

struct FlagWord {
  SafetyFlag bit;
  std::string_view word;
};

constexpr std::array<FlagWord, 13> kFlagWords = {{
    {SafetyFlag::Minigame, "mini"},
    {SafetyFlag::Active, "on"},
    {SafetyFlag::CheckArea, "area"},
    {SafetyFlag::DisableSave, "save"},
    {SafetyFlag::DisableWarp, "warp"},
    {SafetyFlag::DisableAutoPlacement, "place"},
    {SafetyFlag::DisableTreasureBox, "box"},
    {SafetyFlag::DisableGrab, "grab"},
    {SafetyFlag::DisableBoot, "boot"},
    {SafetyFlag::DisableTime, "time"},
    {SafetyFlag::SaveWhenEnd, "end"},
    {SafetyFlag::DisableLoadingPause, "pause"},
    {SafetyFlag::NoTempSaveError, "err"},
}};

// The manager found in the current scene: kept while the scene stays and the manager keeps its
// vtable. A scene without one is looked through again only after kRescanCalls more calls.
struct MgrCache {
  uptr scene = 0;
  uptr mgr = 0;
  int rescan_wait = 0;
};
constexpr int kRescanCalls = 30;
constinit MgrCache g_mgr{};

uptr find_safety_mgr(platform::IMemory& mem, uptr main_base, const BuildOffsets& build) noexcept {
  const GameEnv env{&mem, main_base, &build};
  if (!build.vt_safety_mgr)
    return 0;
  const uptr scene = current_scene(env);
  if (!scene)
    return 0;
  if (scene == g_mgr.scene) {
    if (g_mgr.mgr && env.has_vtable(g_mgr.mgr, build.vt_safety_mgr))
      return g_mgr.mgr;
    if (!g_mgr.mgr && g_mgr.rescan_wait > 0) {
      --g_mgr.rescan_wait;
      return 0;
    }
  }
  g_mgr = {scene, 0, kRescanCalls};
  const auto comps = scene_components(env, scene);
  const auto found = comps ? comps->find(env, build.vt_safety_mgr, kSafetyEntryHint) : std::nullopt;
  if (!found)
    return 0;
  g_mgr.mgr = found->component;
  platform::log_printf("safety: GameSafetyMgr %#lx (scene entry %u)", static_cast<unsigned long>(found->component),
                       static_cast<unsigned>(found->index));
  return g_mgr.mgr;
}

}  // namespace

SaveUnlock unlock_saving() noexcept {
  const auto env = active_env();
  // Re-scan on every action. A cached manager may still have the right vtable
  // after a scene change without being in the current component table.
  const auto comps = scene_components(env);
  if (!comps)
    return SaveUnlock::Unavailable;
  const auto vt = env.build->vt_safety_mgr;
  const auto found = comps->find(env, vt, kSafetyEntryHint);
  if (!found)
    return SaveUnlock::Unavailable;
  const uptr mgr = found->component;
  const auto flags = env.ptr<u16>(mgr + kMgrFlagsOff);
  const auto current = flags.read();
  if (!current)
    return SaveUnlock::Unavailable;
  // The save check requires both bits (0x48). Inactive sections can retain 0x40.
  SafetyFlags next(*current);
  if (!next.has(SafetyFlag::Active) || !next.has(SafetyFlag::DisableSave))
    return SaveUnlock::NoLock;
  next.clear(SafetyFlag::DisableSave);
  if (current_scene(env) != comps->scene || comps->at(env, found->index) != mgr ||
      !env.has_vtable(mgr, vt) || flags.read() != current)
    return SaveUnlock::Unavailable;
  if (!flags.write(next.raw()))
    return SaveUnlock::WriteFailed;
  const auto after = flags.read();
  if (!after || *after != next.raw() || current_scene(env) != comps->scene)
    return SaveUnlock::Unconfirmed;
  return SaveUnlock::Cleared;
}

std::optional<SafetyState> read_safety_state(platform::IMemory& mem, uptr main_base,
                                             const BuildOffsets& build) noexcept {
  const uptr mgr_addr = find_safety_mgr(mem, main_base, build);
  if (!mgr_addr)
    return std::nullopt;
  const platform::GamePtr<void> mgr(&mem, mgr_addr);
  auto packed = mgr.read_at<u32>(kMgrFlagsOff);
  auto hash = mgr.read_at<u32>(kMgrNameHashOff);
  if (!packed.has_value() || !hash.has_value())
    return std::nullopt;
  return SafetyState{
      .manager = mgr_addr,
      .flags = SafetyFlags(static_cast<u16>(*packed & 0xFFFFu)),
      .name_hash = *hash,
  };
}

std::optional<SafetyAddresses> safety_addresses() noexcept {
  const auto& env = active_env();
  if (!env)
    return std::nullopt;
  const uptr mgr = find_safety_mgr(*env.mem, env.main_base, *env.build);
  if (!mgr)
    return std::nullopt;
  return SafetyAddresses{
      .flags_addr = mgr + kMgrFlagsOff,
      .name_hash_addr = mgr + kMgrNameHashOff,
  };
}

bool end_safety_section() noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  const auto state = read_safety_state(*env.mem, env.main_base, *env.build);
  if (!state || !(state->flags.has(SafetyFlag::Active) || state->flags.has(SafetyFlag::Minigame)))
    return false;
  return env.call<void(uptr)>(env.build->safety_leave_section, state->manager);
}

std::string_view safety_setting_name(u32 name_hash) noexcept {
  return find_named_hash(kSafetySettings, name_hash).value_or(std::string_view{});
}

void safety_flags_text(SafetyFlags flags, StringSink& out) noexcept {
  u16 rest = flags.raw();
  bool any = false;
  for (const auto& fw : kFlagWords) {
    if (!flags.has(fw.bit))
      continue;
    if (any)
      out.push_back(' ');
    out.cat(fw.word);
    rest = static_cast<u16>(rest & ~std::to_underlying(fw.bit));
    any = true;
  }
  if (rest != 0) {
    if (any)
      out.push_back(' ');
    out.cat("+0x", Hex{rest});
    any = true;
  }
  if (!any)
    out.push_back('0');
}

}  // namespace gz::game
