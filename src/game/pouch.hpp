#pragma once

#include <array>
#include <string_view>

#include "core/types.hpp"

namespace gz::game {

enum class UpgradeKind : u8 {
  Stick = 0,
  Nut,
  Seed,
  Bomb,
  Quiver,
  Wallet,
  Magic,
  Defense,
  Bracelet,
  Gauntlets,
  Scale,
  Count,
};

struct UpgradeDef {
  std::string_view name;
  u32 capacity_hash;  // GameData Int field also written (0 = none)
  usize n_levels;     // level 0 = none
  std::array<std::string_view, 4> level_names;
  std::array<i32, 4> capacity;
  std::array<std::array<std::string_view, 2>, 4> items;
};

inline constexpr std::array<u32, 4> kButtonSlotHashes = {
    0x6BEE602Du,
    0x76F85E6Du,
    0xA0029837u,
    0xBC32CE24u,
};

inline constexpr std::array<UpgradeDef, static_cast<usize>(UpgradeKind::Count)> kUpgrades = {{
    {"deku stick bag", 0x457616B0u, 4, {"none", "10", "20", "30"}, {0, 10, 20, 30},
     {{{"", ""}, {"Item_StickBag_Small", ""}, {"Item_StickBag_Medium", ""}, {"Item_StickBag_Large", ""}}}},
    {"deku nut bag", 0x735B00F7u, 4, {"none", "20", "30", "40"}, {0, 20, 30, 40},
     {{{"", ""}, {"Item_NutBag_Small", ""}, {"Item_NutBag_Medium", ""}, {"Item_NutBag_Large", ""}}}},
    {"deku seed bag", 0xAE8CC742u, 4, {"none", "30", "40", "50"}, {0, 30, 40, 50},
     {{{"", ""}, {"Item_BulletBag_Small", ""}, {"Item_BulletBag_Medium", ""}, {"Item_BulletBag_Large", ""}}}},
    {"bomb bag", 0xE753508Bu, 4, {"none", "20", "30", "40"}, {0, 20, 30, 40},
     {{{"", ""}, {"Item_BombBag_Small", ""}, {"Item_BombBag_Medium", ""}, {"Item_BombBag_Large", ""}}}},
    {"quiver", 0x418DB791u, 4, {"none", "30", "40", "50"}, {0, 30, 40, 50},
     {{{"", ""}, {"Item_Quiver_Small", ""}, {"Item_Quiver_Medium", ""}, {"Item_Quiver_Large", ""}}}},
    {"wallet", 0xE0010A50u, 4, {"none", "200", "500", "1000"}, {0, 200, 500, 1000},
     {{{"", ""}, {"Item_Wallet_Small", ""}, {"Item_Wallet_Medium", ""}, {"Item_Wallet_Large", ""}}}},
    {"magic meter", 0x12D63A97u, 3, {"none", "single", "double", ""}, {0, 240, 480, 0},
     {{{"", ""}, {"Item_FairyBless_MP", ""}, {"Item_FairyBless_MP", "Item_FairyBless_MPDouble"}, {"", ""}}}},
    {"double defense", 0u, 2, {"off", "on", "", ""}, {0, 0, 0, 0},
     {{{"", ""}, {"Item_FairyBless_DefenseDouble", ""}, {"", ""}, {"", ""}}}},
    {"goron's bracelet", 0u, 2, {"off", "on", "", ""}, {0, 0, 0, 0},
     {{{"", ""}, {"Armor_Child_Gauntlet_Goron", ""}, {"", ""}, {"", ""}}}},
    {"gauntlets", 0u, 3, {"none", "silver", "gold", ""}, {0, 0, 0, 0},
     {{{"", ""}, {"Armor_Adult_Gauntlet_Silver", ""}, {"Armor_Adult_Gauntlet_Gold", ""}, {"", ""}}}},
    {"scale", 0u, 3, {"none", "silver scale", "golden scale", ""}, {0, 0, 0, 0},
     {{{"", ""}, {"Item_Scale_Silver", ""}, {"Item_Scale_Gold", ""}, {"", ""}}}},
}};

// Direct calls into the game's PouchMgr (must be called on the game thread).
bool pouch_add_now(std::string_view item, bool equip_direct = false) noexcept;
bool pouch_remove_now(std::string_view item) noexcept;
i32 pouch_stock(std::string_view item) noexcept;

// UI screen lookup & refresh via UIMgr vtable slot 98.
uptr ui_find_screen(u32 vtable_off) noexcept;
bool ui_refresh_now(u32 vtable_off) noexcept;
bool hud_refresh_now() noexcept;
void pouch_refresh_ui() noexcept;

// Re-applies all worn gear from PlayerStatus.Equip* and refreshes HUD.
bool gear_reapply_now() noexcept;
bool pouch_equip_shield_now(std::string_view item) noexcept;

// Reads (and optionally sets) one of the 4 item button Enum slots (0..3).
bool pouch_button(usize slot, std::string_view choice, u32* prev_out = nullptr) noexcept;

// The upgrade's level from the pouch: the level whose items are exactly the ones held, else the
// level with the most items all held; 0 when none is held, -1 when no level fits.
i32 upgrade_level(UpgradeKind kind) noexcept;
// Every pouch item the upgrade uses, once each; returns how many.
usize upgrade_pouch_items(UpgradeKind kind, std::array<std::string_view, 8>& out) noexcept;
bool upgrade_level_has(UpgradeKind kind, usize level, std::string_view item) noexcept;

// Link's equipment component (its vtable and owner checked), and the pouch manager owning it
// while that component is Link's (0 when not found).
uptr link_equip_component() noexcept;
uptr link_equip_owner() noexcept;
// The game's EquipSlot(component, slot) (slot 0xD: EquipOcarina) and re-apply of all worn gear.
void equip_slot_now(uptr component, i32 slot) noexcept;
void equip_all_now(uptr owner) noexcept;

}  // namespace gz::game
