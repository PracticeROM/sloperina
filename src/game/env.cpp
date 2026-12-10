#include "game/env.hpp"

namespace gz::game {

namespace {

constinit GameEnv g_active_env{};

constexpr u32 kSceneCurrentOff = 0x1F0;
constexpr u32 kSceneCountOff = 0x50;
constexpr u32 kSceneComponentsOff = 0x58;
constexpr u32 kSceneComponentsMax = 64;

constexpr bool ptr_aligned(uptr p) noexcept { return (p & (sizeof(uptr) - 1u)) == 0; }

}  // namespace

GameEnv& active_env() noexcept { return g_active_env; }

void set_active_env(GameEnv env) noexcept { g_active_env = env; }

std::optional<SceneComponents> scene_components(const GameEnv& env) noexcept {
  if (!env)
    return std::nullopt;
  const auto scene = env.follow_main(env.build->scene_mgr_ptr, {0, kSceneCurrentOff});
  if (!scene)
    return std::nullopt;
  const auto count = env.read_opt<u32>(*scene + kSceneCountOff);
  const auto table = env.follow(*scene, {kSceneComponentsOff});
  if (!count || !table || *count > kSceneComponentsMax || !ptr_aligned(*table))
    return std::nullopt;
  return SceneComponents{.scene = *scene, .table = *table, .count = *count};
}

uptr SceneComponents::at(const GameEnv& env, u32 index) const noexcept {
  if (index >= count)
    return 0;
  auto comp = env.mem->read_ptr(table + index * sizeof(uptr));
  return (comp && *comp >= 0x1000u && ptr_aligned(*comp)) ? *comp : 0;
}

uptr SceneComponents::find(const GameEnv& env, u32 vt_off, std::optional<u32> hint) const noexcept {
  if (vt_off == 0)
    return 0;
  if (hint) {
    if (const uptr c = at(env, *hint); env.has_vtable(c, vt_off))
      return c;
  }
  for (u32 i = 0; i < count; ++i) {
    if (const uptr c = at(env, i); i != hint && env.has_vtable(c, vt_off))
      return c;
  }
  return 0;
}

}  // namespace gz::game
