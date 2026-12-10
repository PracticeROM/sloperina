#include "game/pouch.hpp"

#include "core/hash.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/patch_abi.hpp"
#include "platform/libc_imports.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

struct PouchName {
  char* top;
  i32 size;
  char buf[0x80];

  void set(std::string_view item) noexcept {
    const usize n = item.size() < sizeof(buf) - 1 ? item.size() : sizeof(buf) - 1;
    if (n > 0)
      memcpy(buf, item.data(), n);
    buf[n] = '\0';
    top = buf;
    size = static_cast<i32>(sizeof(buf));
  }
};

uptr pouch_manager() noexcept {
  const auto& env = active_env();
  if (!env || !env.build->pouch_mgr_ptr)
    return 0;
  auto mgr = env.singleton(env.build->pouch_mgr_ptr);
  return mgr.has_value() ? mgr->addr() : 0;
}

bool call_screen_refresh(const GameEnv& env, uptr screen) noexcept {
  const auto fn = env.follow(screen, {0, static_cast<u32>(kUiRefreshSlot) * 8u});
  if (!fn)
    return false;
  using RefreshFn = void (*)(uptr);
  reinterpret_cast<RefreshFn>(*fn)(screen);
  return true;
}

}  // namespace

i32 pouch_stock(std::string_view item) noexcept {
  auto gd = active_gamedata();
  if (!gd.has_value())
    return -1;
  FixedString<160> key("PouchData.");
  key.cat(item, ".StockNum");
  return gd->get_int(murmur3(key.view())).value_or(-1);
}

bool pouch_add_now(std::string_view item, bool equip_direct) noexcept {
  const auto& env = active_env();
  const uptr mgr = pouch_manager();
  if (!mgr || !env || !env.build->pouch_add)
    return false;

  PouchName name{};
  name.set(item);

  const bool ok = call_game<bool(void*, PouchName*, i32, i32, i64, i32, i32, bool, bool)>(
      env.main_base, env.build->pouch_add, reinterpret_cast<void*>(mgr), &name, 0, 1, 0, 0, 0,
      equip_direct, false);

  if (env.build->pouch_notify && env.build->pouch_notify_ptr) {
    if (auto target = env.main_ptr(*env.build->pouch_notify_ptr).follow(); target.has_value()) {
      call_game<void(void*, PouchName*, bool, i64)>(
          env.main_base, *env.build->pouch_notify, reinterpret_cast<void*>(target->addr()), &name,
          ok, 0);
    }
  }
  return ok;
}

bool pouch_remove_now(std::string_view item) noexcept {
  const auto& env = active_env();
  const uptr mgr = pouch_manager();
  if (!mgr || !env || !env.build->pouch_remove)
    return false;

  PouchName name{};
  name.set(item);
  call_game<void(void*, PouchName*, i32, i32, i32, i32)>(
      env.main_base, env.build->pouch_remove, reinterpret_cast<void*>(mgr), &name, 1, 0, 0, 0);
  return true;
}

uptr ui_find_screen(u32 vtable_off) noexcept {
  const auto& env = active_env();
  if (!env || !vtable_off)
    return 0;
  auto ui_mgr = env.singleton(env.build->ui_mgr_ptr);
  if (!ui_mgr.has_value())
    return 0;

  auto count = ui_mgr->read_at<i32>(0x10);
  auto arr = ui_mgr->follow(0x18);
  if (!count.has_value() || *count <= 0 || *count > 256 || !arr.has_value())
    return 0;

  const uptr want_vt = env.main_base + vtable_off;
  for (i32 i = 0; i < *count; ++i) {
    auto scr = arr->follow(static_cast<isize>(i) * 8);
    if (!scr.has_value())
      continue;
    auto vt = scr->read_at<uptr>(0);
    if (vt.has_value() && *vt == want_vt)
      return scr->addr();
  }
  return 0;
}

bool ui_refresh_now(u32 vtable_off) noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  const uptr scr = ui_find_screen(vtable_off);
  return scr != 0 && call_screen_refresh(env, scr);
}

bool hud_refresh_now() noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  return ui_refresh_now(env.build->vt_hud);
}

void pouch_refresh_ui() noexcept {
  const auto& env = active_env();
  if (!env)
    return;
  (void)ui_refresh_now(env.build->vt_dpad);
  (void)ui_refresh_now(env.build->vt_hud);
  (void)ui_refresh_now(env.build->vt_map_screen);
}

bool gear_reapply_now() noexcept {
  const auto& env = active_env();
  const uptr mgr = pouch_manager();
  if (!mgr || !env)
    return false;
  call_game<void(uptr, i32)>(env.main_base, env.build->equip_all_fn, mgr, 0);
  (void)hud_refresh_now();
  return true;
}

bool pouch_equip_shield_now(std::string_view item) noexcept {
  auto gd = active_gamedata();
  if (!gd.has_value())
    return false;
  return gd->set(field::kEquipShield, item) && gear_reapply_now();
}

bool pouch_button(usize slot, std::string_view choice, u32* prev_out) noexcept {
  if (slot >= kButtonSlotHashes.size())
    return false;
  auto gd = active_gamedata();
  if (!gd.has_value())
    return false;
  auto cur = gd->get_enum(kButtonSlotHashes[slot]);
  if (!cur.has_value())
    return false;
  if (prev_out)
    *prev_out = *cur;
  if (!choice.empty()) {
    if (!gd->set_enum(kButtonSlotHashes[slot], murmur3(choice)))
      return false;
    (void)hud_refresh_now();
  }
  return true;
}

i32 upgrade_level(UpgradeKind kind) noexcept {
  const usize idx = std::to_underlying(kind);
  if (idx >= kUpgrades.size())
    return -1;
  const auto& def = kUpgrades[idx];
  i32 highest = 0;
  for (usize level = 1; level < def.n_levels; ++level) {
    bool has_all = true;
    bool any_item = false;
    for (std::string_view item : def.items[level]) {
      if (item.empty())
        continue;
      any_item = true;
      const i32 st = pouch_stock(item);
      if (st < 0)
        return -1;
      if (st == 0)
        has_all = false;
    }
    if (any_item && has_all)
      highest = static_cast<i32>(level);
  }
  return highest;
}

}  // namespace gz::game
