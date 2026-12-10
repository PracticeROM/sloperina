#pragma once

#include <array>
#include <string_view>

#include "core/types.hpp"

namespace gz::render {

// Controller picture & item icon IDs (None = 0 for .bss zero-init).
enum class GamePic : i32 {
  None = 0,
  Pro = 1,
  Grip,
  Console,
  CursorLine,
  CursorGlow,
  Line,
  ScrollBar,
  ScrollBase,
  Heart,
  GaugeBase,
  GaugeFrame,
  GaugeFill,
  GaugeShadow,
  Plate,
  PlateRim,
  SharedCount,

  Rupee = SharedCount,
  Magic,
  Stick,
  Nut,
  Seed,
  Bomb,
  Arrow,
  Bombchu,
  Bean,
  Boomerang,
  Slingshot,
  Bow,
  Hammer,
  ArrowFire,
  ArrowIce,
  ArrowLight,
  Hookshot,
  Din,
  Farore,
  Nayru,
  OcarinaFairy,
  OcarinaTime,
  Bottle,
  SwordKokiri,
  SwordMaster,
  SwordGiant,
  ShieldDeku,
  ShieldHylian,
  ShieldMirror,
  TunicGoron,
  TunicZora,
  BootsIron,
  BootsHover,
  Lens,
  Agony,
  GerudoCard,
  Bracelet,
  Gauntlets,
  Scale,
  Skulltula,
  Defense,
  Wallet,
  BombBag,
  Quiver,
  BulletBag,
  StickBag,
  NutBag,
  Longshot,
  SwordBroken,
  SwordBiggoron,
  GauntletsGold,
  ScaleGold,
  MagicDouble,
  PotionGreen,
  ScrubSeed,
  MaskKeaton,
  MaskSkull,
  MaskSpooky,
  MaskBunny,
  MaskGoron,
  MaskZora,
  MaskGerudo,
  MaskTruth,
  MaskFairyKid,
  MaskPrincess,
  BottleRedPotion,
  BottleBluePotion,
  BottleBlueFire,
  BottleFish,
  BottleLetter,
  BottleBigPoe,
  BottlePoe,
  BottleBug,
  BottleFairy,
  BottleMilk,
  BottleHalfMilk,
  WeirdEgg,
  Cucco,
  ZeldaLetter,
  PocketEgg,
  PocketCucco,
  Cojiro,
  OddMushroom,
  OddPotion,
  PoacherSaw,
  BrokenSword,
  Prescription,
  EyeballFrog,
  EyeDrops,
  ClaimCheck,
  Count,
};

inline constexpr usize kGamePicCount = static_cast<usize>(GamePic::Count);
inline constexpr i32 kIconSizePx = 64;
inline constexpr i32 kIconAtlasCols = 10;
inline constexpr i32 kIconAtlasRows = 10;
inline constexpr i32 kIconAtlasSlots = kIconAtlasCols * kIconAtlasRows;
inline constexpr i32 kIconAtlasW = kIconAtlasCols * kIconSizePx;
inline constexpr i32 kIconAtlasH = kIconAtlasRows * kIconSizePx;

// Advances incremental RomFS/SD-cache loading on the game thread (1 icon per frame).
void game_image_frame() noexcept;

// Maps a GamePic to its [0..kIconAtlasSlots) atlas slot index, or -1 if not an icon.
i32 game_image_icon_slot(GamePic pic) noexcept;

// Normalized alpha bounding box [x0, y0, x1, y1] of a loaded icon slot.
std::array<f32, 4> game_image_icon_box(GamePic pic) noexcept;

// Returns the 64x64 RGBA8 pixels of a loaded icon, or nullptr if not yet loaded.
const u8* game_image_icon_rgba(GamePic pic) noexcept;

// Monotonic counter incremented each time an icon slot finishes decoding.
u32 game_image_atlas_version() noexcept;

// Packaged NVN texture descriptor for Controller_Pro / Controller_Grip / Controller_Console.
struct SharedPicDesc {
  u64 offset = 0;
  u64 size = 0;
  i32 width = 0;
  i32 height = 0;
  i32 format = 0;
  std::array<u8, 8> layout{};
  std::array<u8, 4> swizzle{};
};

struct ControllerPicBatch {
  u8* mem = nullptr;  // 4 KiB-aligned, multiple of 4 KiB bytes
  usize size = 0;
  std::array<SharedPicDesc, 3> pics{};  // 0=Pro, 1=Grip, 2=Console
  bool ready = false;
};

// Returns the controller picture batch once loaded from SD cache (safe to poll from render thread).
const ControllerPicBatch* game_image_controller_batch() noexcept;

}  // namespace gz::render
