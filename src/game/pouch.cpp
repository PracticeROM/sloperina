#include "game/pouch.hpp"

#include "core/hash.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/patch_abi.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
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
  platform::log_printf("add %.*s: %s", static_cast<int>(item.size()), item.data(),
                       ok ? "ok" : "refused");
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
  platform::log_printf("remove %.*s", static_cast<int>(item.size()), item.data());
  return true;
}

// The UI manager's screens: a u32 count at +0x8, then a pointer to the array of screen pointers.
constexpr u32 kUiMgrScreenCount = 0x8;
constexpr u32 kUiMgrScreens = 0x10;
constexpr u32 kUiMaxScreens = 256;
constexpr u32 kHudDpadWidget = 0x330;  // the HUD screen's D-pad widget pointer

namespace {

// The first of the UI manager's screens `pick` accepts, or 0.
template <typename Pick>
uptr find_screen(const GameEnv& env, Pick pick) noexcept {
  auto ui_mgr = env.singleton(env.build->ui_mgr_ptr);
  if (!ui_mgr.has_value())
    return 0;
  auto count = ui_mgr->read_at<u32>(kUiMgrScreenCount);
  auto arr = ui_mgr->follow(kUiMgrScreens);
  if (!count.has_value() || !arr.has_value())
    return 0;
  for (u32 i = 0; i < *count && i < kUiMaxScreens; ++i) {
    auto scr = arr->follow(static_cast<isize>(i) * 8);
    if (scr.has_value() && scr->addr() && pick(*scr))
      return scr->addr();
  }
  return 0;
}

}  // namespace

uptr ui_find_screen(u32 vtable_off) noexcept {
  const auto& env = active_env();
  if (!env || !vtable_off)
    return 0;
  const uptr want_vt = env.main_base + vtable_off;
  return find_screen(env, [want_vt](const auto& scr) noexcept {
    auto vt = scr.template read_at<uptr>(0);
    return vt.has_value() && *vt == want_vt;
  });
}

bool ui_refresh_now(u32 vtable_off) noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  const uptr scr = ui_find_screen(vtable_off);
  return scr != 0 && call_screen_refresh(env, scr);
}

// The PlayerStatus (HUD) screen: the one holding the D-pad widget.
bool hud_refresh_now() noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  const uptr want_vt = env.main_base + env.build->vt_dpad;
  const uptr scr = find_screen(env, [want_vt](const auto& screen) noexcept {
    auto widget = screen.follow(kHudDpadWidget);
    if (!widget.has_value() || !widget->addr())
      return false;
    auto vt = widget->template read_at<uptr>(0);
    return vt.has_value() && *vt == want_vt;
  });
  return scr != 0 && call_screen_refresh(env, scr);
}

void pouch_refresh_ui() noexcept {
  const auto& env = active_env();
  if (!env)
    return;
  (void)hud_refresh_now();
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
  // true once the slot was read (*prev_out is good): a write that fails leaves the button as it was
  if (!choice.empty())
    (void)gd->set_enum(kButtonSlotHashes[slot], murmur3(choice));  // the caller redraws the HUD
  return true;
}

namespace {

constexpr usize kMaxUpgradeItems = 8;  // 4 levels x 2 items

// Every pouch item an upgrade uses, once each.
usize upgrade_items(const UpgradeDef& def, std::array<std::string_view, kMaxUpgradeItems>& out) noexcept {
  usize n = 0;
  for (usize level = 1; level < def.n_levels; ++level) {
    for (const std::string_view item : def.items[level]) {
      bool seen = item.empty();
      for (usize m = 0; !seen && m < n; ++m)
        seen = out[m] == item;
      if (!seen && n < out.size())
        out[n++] = item;
    }
  }
  return n;
}

bool level_has(const UpgradeDef& def, usize level, std::string_view item) noexcept {
  for (const std::string_view it : def.items[level]) {
    if (!it.empty() && it == item)
      return true;
  }
  return false;
}

}  // namespace

// The level whose items are exactly the ones held; failing that, the level with the most items
// that are all held; 0 if none of the items is held, -1 if no level fits.
i32 upgrade_level(UpgradeKind kind) noexcept {
  const usize idx = std::to_underlying(kind);
  if (idx >= kUpgrades.size())
    return -1;
  const auto& def = kUpgrades[idx];
  std::array<std::string_view, kMaxUpgradeItems> items{};
  const usize n_items = upgrade_items(def, items);
  std::array<bool, kMaxUpgradeItems> held{};
  bool any_held = false;
  for (usize i = 0; i < n_items; ++i) {
    held[i] = pouch_stock(items[i]) > 0;
    any_held |= held[i];
  }
  if (!any_held)
    return 0;
  i32 best_level = 0;
  i32 best_item_count = 0;
  for (usize level = 1; level < def.n_levels; ++level) {
    bool exact = true;   // held == this level's items
    bool subset = true;  // this level's items are all held
    i32 level_item_count = 0;
    for (usize i = 0; i < n_items; ++i) {
      const bool wanted = level_has(def, level, items[i]);
      exact &= held[i] == wanted;
      subset &= !wanted || held[i];
      level_item_count += wanted ? 1 : 0;
    }
    if (exact)
      return static_cast<i32>(level);
    if (subset && level_item_count > best_item_count) {
      best_level = static_cast<i32>(level);
      best_item_count = level_item_count;
    }
  }
  return best_level ? best_level : -1;
}

usize upgrade_pouch_items(UpgradeKind kind, std::array<std::string_view, 8>& out) noexcept {
  const usize idx = std::to_underlying(kind);
  return idx < kUpgrades.size() ? upgrade_items(kUpgrades[idx], out) : 0;
}

bool upgrade_level_has(UpgradeKind kind, usize level, std::string_view item) noexcept {
  const usize idx = std::to_underlying(kind);
  return idx < kUpgrades.size() && level < kUpgrades[idx].n_levels &&
         level_has(kUpgrades[idx], level, item);
}

// --- Link's equipment ---------------------------------------------------------------------------

namespace {

constexpr u32 kEquipComponentLink = 0x18;   // component +0x18: its owner actor (Link)
constexpr u32 kEquipOwnerComponent = 0x470;

uptr pouch_equip_owner() noexcept {
  const auto& env = active_env();
  const uptr owner = pouch_manager();
  if (!owner)
    return 0;
  const auto vt = env.mem->read_ptr(owner);
  return vt.has_value() && *vt == env.main_base + env.build->vt_equip_owner ? owner : 0;
}

}  // namespace

uptr link_equip_component() noexcept {
  const auto& env = active_env();
  const uptr link = link_actor();
  if (!link || !env)
    return 0;
  const uptr owner = pouch_equip_owner();
  if (!owner)
    return 0;
  const auto component = env.mem->read_ptr(owner + kEquipOwnerComponent);
  if (!component.has_value() || !*component)
    return 0;
  const auto vt = env.mem->read_ptr(*component);
  const auto actor = env.mem->read_ptr(*component + kEquipComponentLink);
  if (!vt.has_value() || *vt != env.main_base + env.build->vt_equip || !actor.has_value() ||
      *actor != link)
    return 0;
  return *component;
}

uptr link_equip_owner() noexcept { return link_equip_component() ? pouch_equip_owner() : 0; }

void equip_slot_now(uptr component, i32 slot) noexcept {
  const auto& env = active_env();
  if (env && component)
    call_game<void(uptr, i32)>(env.main_base, env.build->equip_slot_fn, component, slot);
}

void equip_all_now(uptr owner) noexcept {
  const auto& env = active_env();
  if (env && owner)
    call_game<void(uptr, i32)>(env.main_base, env.build->equip_all_fn, owner, 0);
}

}  // namespace gz::game
