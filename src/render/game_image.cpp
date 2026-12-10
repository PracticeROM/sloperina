#include "render/game_image.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <optional>
#include <span>

#include "core/alloc.hpp"
#include "core/binary.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "game/astc.hpp"
#include "game/romfs.hpp"
#include "platform/fs.hpp"
#include "platform/log.hpp"

namespace gz::render {

namespace {

constexpr usize kIconBytes = static_cast<usize>(kIconSizePx * kIconSizePx * 4);
constexpr u32 kBntxAstc4x4Unorm = 0x2D01u;
constexpr u32 kBntxAstc4x4Srgb = 0x2D06u;
constexpr u32 kPlatformOunc = 0x636E754Fu;  // "Ounc" (Switch 2)
constexpr u32 kBntxMagic = 0x58544E42u;  // "BNTX"
constexpr u32 kBrtiMagic = 0x49545242u;  // "BRTI"
constexpr u8 kCoveredAlpha = 24u;

constexpr usize kFirstRomfsIcon = static_cast<usize>(GamePic::Rupee);
constexpr usize kRomfsIconCount = kGamePicCount - kFirstRomfsIcon;

// RomFS icon asset names (content:/UI/Tex/Icon/<name>.bntx.zs).
constexpr std::array<std::string_view, kRomfsIconCount> kIconNames = {{
    "Obj_Rupee_Green",              // Rupee
    "Item_FairyBless_MP",           // Magic
    "Item_DekuStick",               // Stick
    "Item_DekuNut",                 // Nut
    "Item_DekuSeed",                // Seed
    "Item_Bomb",                    // Bomb
    "Item_Arrow_Normal",            // Arrow
    "Item_Bombchu",                 // Bombchu
    "Item_MagicBean",               // Bean
    "Item_Boomerang",               // Boomerang
    "Weapon_Range_SlingShot",       // Slingshot
    "Weapon_Range_Bow",             // Bow
    "Item_Hammer",                  // Hammer
    "Item_Arrow_Fire",              // ArrowFire
    "Item_Arrow_Ice",               // ArrowIce
    "Item_Arrow_Light",             // ArrowLight
    "Item_Hookshot",                // Hookshot
    "Item_DinFire",                 // Din
    "Item_FaroreWind",              // Farore
    "Item_NayruLove",               // Nayru
    "Item_Ocarina_Fairy",           // OcarinaFairy
    "Item_Ocarina_Time",            // OcarinaTime
    "Item_Bottle",                  // Bottle
    "Weapon_Sword_Kokiri",          // SwordKokiri
    "Weapon_Sword_Master",          // SwordMaster
    "Weapon_Sword_Giant",           // SwordGiant
    "Weapon_Shield_Deku",           // ShieldDeku
    "Weapon_Shield_Hylian",         // ShieldHylian
    "Weapon_Shield_Mirror",         // ShieldMirror
    "Armor_Adult_Goron",            // TunicGoron
    "Armor_Adult_Zora",             // TunicZora
    "Armor_Adult_HeavyBoot",        // BootsIron
    "Armor_Adult_HoverBoot",        // BootsHover
    "Armor_GlassTruth",             // Lens
    "Item_AgonyStone",              // Agony
    "Item_Token_Gerudo",            // GerudoCard
    "Armor_Child_Gauntlet_Goron",   // Bracelet
    "Armor_Adult_Gauntlet_Silver",  // Gauntlets
    "Item_Scale_Silver",            // Scale
    "Item_Token_Gold",              // Skulltula
    "Item_FairyBless_DefenseDouble",// Defense
    "Item_Wallet_Small",            // Wallet
    "Item_BombBag_Small",           // BombBag
    "Item_Quiver_Small",            // Quiver
    "Item_BulletBag_Small",         // BulletBag
    "Item_StickBag_Small",          // StickBag
    "Item_NutBag_Small",            // NutBag
    "Item_Longshot",                // Longshot
    "Weapon_Sword_BrokenGiant",     // SwordBroken
    "Weapon_Sword_Biggoron",        // SwordBiggoron
    "Armor_Adult_Gauntlet_Gold",    // GauntletsGold
    "Item_Scale_Gold",              // ScaleGold
    "Item_FairyBless_MPDouble",     // MagicDouble
    "Item_Bottle_GreenPotion",      // PotionGreen
    "Item_ScrubBusinessSeed",       // ScrubSeed
    "Armor_Child_Mask_Keaton",      // MaskKeaton
    "Armor_Child_Mask_Skull",       // MaskSkull
    "Armor_Child_Mask_Spooky",      // MaskSpooky
    "Armor_Child_Mask_Bunny",       // MaskBunny
    "Armor_Child_Mask_Goron",       // MaskGoron
    "Armor_Child_Mask_Zora",        // MaskZora
    "Armor_Child_Mask_Gerudo",      // MaskGerudo
    "Armor_Child_Mask_Truth",       // MaskTruth
    "Armor_Child_Mask_Amiibo0",     // MaskFairyKid
    "Armor_Child_Mask_Amiibo1",     // MaskPrincess
    "Item_Bottle_RedPotion",        // BottleRedPotion
    "Item_Bottle_BluePotion",       // BottleBluePotion
    "Item_Bottle_BlueFire",         // BottleBlueFire
    "Item_Bottle_Fish",             // BottleFish
    "Item_Bottle_Letter",           // BottleLetter
    "Item_Bottle_BigPoe",           // BottleBigPoe
    "Item_Bottle_Poe",              // BottlePoe
    "Item_Bottle_Bug",              // BottleBug
    "Item_Bottle_Fairy",            // BottleFairy
    "Item_Bottle_Milk",             // BottleMilk
    "Item_Bottle_HalfMilk",         // BottleHalfMilk
    "Item_WeirdEgg",                // WeirdEgg
    "Item_AlarmCucco",              // Cucco
    "Item_ZeldaLetter",             // ZeldaLetter
    "Item_PocketEgg",               // PocketEgg
    "Item_PocketCucco",             // PocketCucco
    "Item_CojiroCucco",             // Cojiro
    "Item_OddMushroom",             // OddMushroom
    "Item_OddPowder",               // OddPotion
    "Item_PoacherSaw",              // PoacherSaw
    "Item_BrokenSword",             // BrokenSword
    "Item_Prescription",            // Prescription
    "Item_EyeballFrog",             // EyeballFrog
    "Item_EyeDrop",                 // EyeDrops
    "Item_ClaimCheck",              // ClaimCheck
}};

// Priority order: decode cheats icons first so they appear immediately after boot.
constexpr std::array<GamePic, 10> kPriorityIcons = {{
    GamePic::Rupee, GamePic::Magic, GamePic::Stick, GamePic::Nut, GamePic::Seed,
    GamePic::Bomb, GamePic::Arrow, GamePic::Bombchu, GamePic::Bean, GamePic::ScrubSeed,
}};

struct IconMeta {
  std::atomic<bool> ready{false};
  std::atomic<bool> lost{false};
  std::array<f32, 4> box{};  // all 0 until computed
};

constinit std::array<IconMeta, kIconAtlasSlots> g_slots{};
constinit GameBuf g_icon_pixels{};
constinit bool g_init_done = false;
constinit bool g_alloc_failed = false;
constinit usize g_priority_cursor = 0;
constinit usize g_scan_cursor = 0;
constinit std::atomic<u32> g_atlas_version{0};

constexpr f32 clamp01(f32 v) noexcept { return std::clamp(v, 0.0f, 1.0f); }

void compute_alpha_box(const u8* rgba, std::array<f32, 4>& out_box) noexcept {
  i32 x0 = kIconSizePx, y0 = kIconSizePx, x1 = 0, y1 = 0;
  for (i32 y = 0; y < kIconSizePx; ++y) {
    for (i32 x = 0; x < kIconSizePx; ++x) {
      const u8 a = rgba[(static_cast<usize>(y) * kIconSizePx + static_cast<usize>(x)) * 4u + 3u];
      if (a >= kCoveredAlpha) {
        if (x < x0) x0 = x;
        if (y < y0) y0 = y;
        if (x + 1 > x1) x1 = x + 1;
        if (y + 1 > y1) y1 = y + 1;
      }
    }
  }
  if (x1 <= x0 || y1 <= y0) {
    out_box = {0.0f, 0.0f, 1.0f, 1.0f};
  } else {
    constexpr f32 inv = 1.0f / static_cast<f32>(kIconSizePx);
    out_box = {static_cast<f32>(x0) * inv, static_cast<f32>(y0) * inv, static_cast<f32>(x1) * inv,
               static_cast<f32>(y1) * inv};
  }
}

// Synthesizes a crisp 64x64 Zelda heart container icon for slot 0 (GamePic::Heart).
void paint_heart_icon(u8* dst) noexcept {
  for (i32 y = 0; y < kIconSizePx; ++y) {
    for (i32 x = 0; x < kIconSizePx; ++x) {
      // Normalized heart space [-1.25..1.25], y flipped so lobes are on top.
      const f32 nx = (static_cast<f32>(x) + 0.5f - 32.0f) / 24.0f;
      const f32 ny = -(static_cast<f32>(y) + 0.5f - 34.0f) / 24.0f;
      const f32 a = nx * nx + ny * ny - 1.0f;
      const f32 f = a * a * a - nx * nx * ny * ny * ny;
      u8* px = dst + (static_cast<usize>(y) * kIconSizePx + static_cast<usize>(x)) * 4u;
      if (f <= 0.06f) {
        const f32 alpha = clamp01((0.06f - f) / 0.14f);
        const bool is_rim = (f > -0.18f);
        f32 r = is_rim ? 235.0f : 220.0f;
        f32 g = is_rim ? 195.0f : 38.0f;
        f32 b = is_rim ? 102.0f : 56.0f;
        if (!is_rim) {
          // Warm highlight on upper-left lobe.
          const f32 dx = nx + 0.36f;
          const f32 dy = ny - 0.34f;
          const f32 hi = clamp01(1.0f - (dx * dx + dy * dy) * 3.8f);
          r = r + (255.0f - r) * hi * 0.75f;
          g = g + (190.0f - g) * hi * 0.75f;
          b = b + (190.0f - b) * hi * 0.75f;
        }
        px[0] = static_cast<u8>(r);
        px[1] = static_cast<u8>(g);
        px[2] = static_cast<u8>(b);
        px[3] = static_cast<u8>(alpha * 255.0f + 0.5f);
      } else {
        px[0] = px[1] = px[2] = px[3] = 0u;
      }
    }
  }
}

void decode_astc_icon_blocks(const u8* src, u64 data_size, i32 tex_w, i32 tex_h, u8 layout0,
                             bool switch2, u8* dst_rgba) noexcept {
  const i32 blocks_w = (tex_w + 3) / 4;
  const i32 blocks_h = (tex_h + 3) / 4;
  const i32 gobs_w = (blocks_w * 16 + 63) / 64;
  const i32 gob_h = 1 << (layout0 & 7u);
  const u64 per = 512ull * static_cast<u64>(gob_h);

  // Alpha-weighted sums and texel counts for each pixel of the 64x64 icon.
  auto scratch = game_scratch();
  const auto sums = scratch.array<u32>(kIconSizePx * kIconSizePx * 4);
  const auto counts = scratch.array<u16>(kIconSizePx * kIconSizePx);
  if (sums.empty() || counts.empty())
    return;

  std::array<u8, 64> texels{};
  for (u64 off = 0; off + 16u <= data_size; off += 16u) {
    const u64 col = (off / per) % static_cast<u64>(gobs_w);
    const u64 row = (off / per) / static_cast<u64>(gobs_w);
    const u64 gob = (off % per) / 512u;
    const u64 k = (off % 512u) / 16u;
    const i32 x16 = switch2 ? static_cast<i32>(((k >> 2) & 1u) | (((k >> 4) & 1u) << 1))
                            : static_cast<i32>(((k >> 1) & 1u) | (((k >> 4) & 1u) << 1));
    const i32 y = switch2 ? static_cast<i32>((k & 3u) | (((k >> 3) & 1u) << 2))
                          : static_cast<i32>((k & 1u) | (((k >> 2) & 3u) << 1));
    const i32 bx = static_cast<i32>(col) * 4 + x16;
    const i32 by = static_cast<i32>(row * static_cast<u64>(gob_h) + gob) * 8 + y;
    if (bx >= blocks_w || by >= blocks_h)
      continue;

    std::span<const u8, 16> blk(src + off, 16);
    if (!game::astc_decode_block_4x4(blk, texels))
      continue;

    for (i32 i = 0; i < 16; ++i) {
      const i32 px = bx * 4 + (i % 4);
      const i32 py = by * 4 + (i / 4);
      if (px >= tex_w || py >= tex_h)
        continue;
      const usize at = static_cast<usize>((py * kIconSizePx) / tex_h * kIconSizePx +
                                          (px * kIconSizePx) / tex_w);
      const usize t = static_cast<usize>(i) * 4u;
      const u32 a = texels[t + 3u];
      for (usize c = 0; c < 3; ++c)
        sums[at * 4u + c] += static_cast<u32>(texels[t + c]) * a;
      sums[at * 4u + 3u] += a;
      ++counts[at];
    }
  }

  for (usize i = 0; i < static_cast<usize>(kIconSizePx * kIconSizePx); ++i) {
    const u32 cnt = counts[i];
    const u32 a_sum = sums[i * 4u + 3u];
    u8* out = dst_rgba + i * 4u;
    if (cnt == 0 || a_sum == 0) {
      out[0] = out[1] = out[2] = out[3] = 0u;
    } else {
      for (usize c = 0; c < 3; ++c)
        out[c] = static_cast<u8>((sums[i * 4u + c] + a_sum / 2u) / a_sum);
      out[3] = static_cast<u8>((a_sum + cnt / 2u) / cnt);
    }
  }
}

constinit GameBuf g_ctrl_buf{};
constinit ControllerPicBatch g_ctrl_batch{};
constinit std::atomic<bool> g_ctrl_ready{false};
constinit bool g_ctrl_tried = false;

// sd:/sloperinaGZ/cache/pictures-<build>.bin: a 1040-byte header ("PIC1", data size at +16, 40-byte
// image records from +32), then the image data.
constexpr usize kPicHeaderBytes = 1040;
constexpr u32 kPicMagic = 0x31434950u;  // "PIC1"
constexpr usize kPicHeartRecord = 8;    // CollectHeartBase_00

struct PicRecord {
  u64 file_off = 0;  // absolute offset of the image in the file
  u64 size = 0;
  i32 width = 0;
  i32 height = 0;
  i32 format = 0;
  std::array<u8, 8> layout{};
  std::array<u8, 4> swizzle{};
};

struct PicturesCache {
  platform::IFileSystem& fs;
  platform::FsFileHandle fh;
  std::array<u8, kPicHeaderBytes> hdr;
  u64 hdr_size;
  u64 data_total;

  // Record `i`, or nullopt when it is empty or runs past the data.
  std::optional<PicRecord> record(usize i, u64 max_size) const noexcept {
    const u8* r = hdr.data() + 32u + i * 40u;
    const u64 off = load_le<u64>(r + 0u);
    PicRecord rec{.file_off = hdr_size + off,
                  .size = load_le<u64>(r + 8u),
                  .width = load_le<i32>(r + 16u),
                  .height = load_le<i32>(r + 20u),
                  .format = load_le<i32>(r + 24u)};
    std::memcpy(rec.layout.data(), r + 28u, rec.layout.size());
    std::memcpy(rec.swizzle.data(), r + 36u, rec.swizzle.size());
    if (rec.width <= 0 || rec.height <= 0 || rec.size == 0 || rec.size > max_size ||
        off + rec.size > data_total) {
      return std::nullopt;
    }
    return rec;
  }

  bool read(const PicRecord& rec, std::span<u8> dst) const noexcept {
    auto n = fs.read_at(fh, static_cast<i64>(rec.file_off), dst.first(static_cast<usize>(rec.size)));
    return n.has_value() && *n == rec.size;
  }
};

// Calls fn(const PicturesCache&) for each pictures cache with a valid header until one returns true.
template <typename Fn>
bool with_pictures_cache(Fn&& fn) noexcept {
  auto& fs = platform::sd_fs();
  if (!fs.is_mounted() && !fs.mount())
    return false;
  constexpr std::array<std::string_view, 2> kPaths = {
      platform::sd_path<"cache/pictures-1.0.0.bin">(),
      platform::sd_path<"cache/pictures-1.1.1.bin">(),
  };
  for (std::string_view path : kPaths) {
    auto fh = fs.open_file(path, platform::OpenMode::Read);
    if (!fh.has_value())
      continue;
    platform::ScopedFile sf(fs, *fh);
    auto fsz = fs.file_size(*fh);
    if (!fsz.has_value() || *fsz < static_cast<i64>(kPicHeaderBytes))
      continue;
    PicturesCache cache{.fs = fs, .fh = *fh, .hdr = {}, .hdr_size = 0, .data_total = 0};
    auto got = fs.read_at(*fh, 0, cache.hdr);
    if (!got.has_value() || *got < kPicHeaderBytes)
      continue;
    cache.data_total = load_le<u64>(cache.hdr.data() + 16u);
    if (load_le<u32>(cache.hdr.data()) != kPicMagic ||
        static_cast<u64>(*fsz) < cache.data_total + 64u) {
      continue;
    }
    cache.hdr_size = static_cast<u64>(*fsz) - cache.data_total;
    if (fn(static_cast<const PicturesCache&>(cache)))
      return true;
  }
  return false;
}

bool load_controllers_from_pictures_cache() noexcept {
  return with_pictures_cache([](const PicturesCache& cache) noexcept {
    std::array<SharedPicDesc, 3> descs{};
    std::array<PicRecord, 3> recs{};
    usize total_packed = 0;
    for (usize i = 0; i < 3; ++i) {
      const auto rec = cache.record(i, 4u << 20);
      if (!rec)
        return false;
      recs[i] = *rec;
      descs[i] = SharedPicDesc{.offset = total_packed,
                               .size = rec->size,
                               .width = rec->width,
                               .height = rec->height,
                               .format = rec->format,
                               .layout = rec->layout,
                               .swizzle = rec->swizzle};
      total_packed = (total_packed + static_cast<usize>(rec->size) + 0xFFFu) & ~usize{0xFFFu};
    }
    GameBuf buf = GameBuf::alloc(total_packed, 0x1000u);
    if (!buf)
      return false;
    std::memset(buf.data(), 0, buf.size());
    for (usize i = 0; i < 3; ++i) {
      if (!cache.read(recs[i], buf.span().subspan(static_cast<usize>(descs[i].offset))))
        return false;
    }
    g_ctrl_buf = std::move(buf);
    g_ctrl_batch.mem = g_ctrl_buf.data();
    g_ctrl_batch.size = g_ctrl_buf.size();
    g_ctrl_batch.pics = descs;
    g_ctrl_batch.ready = true;
    g_ctrl_ready.store(true, std::memory_order_release);
    platform::log_raw("game_image: loaded 3 controller pictures from cache");
    return true;
  });
}

bool load_heart_from_pictures_cache(u8* dst_rgba) noexcept {
  return with_pictures_cache([dst_rgba](const PicturesCache& cache) noexcept {
    const auto rec = cache.record(kPicHeartRecord, 1u << 20);
    if (!rec || rec->format != 0x79)
      return false;
    GameBuf raw = GameBuf::alloc(static_cast<usize>(rec->size), 16u);
    if (!raw || !cache.read(*rec, raw.span()))
      return false;
    decode_astc_icon_blocks(raw.data(), rec->size, rec->width, rec->height, rec->layout[0], true,
                            dst_rgba);
    return true;
  });
}

bool decode_bntx_icon(std::span<const u8> bntx, u8* dst_rgba) noexcept {
  if (bntx.size() < 0x80u)
    return false;
  if (load_le<u32>(bntx.data()) != kBntxMagic)
    return false;

  const u32 platform = load_le<u32>(bntx.data() + 0x20u);
  const u32 tex_count = load_le<u32>(bntx.data() + 0x24u);
  const u64 records_off = load_le<u64>(bntx.data() + 0x28u);
  if (tex_count == 0 || records_off + 8u > bntx.size())
    return false;

  const u64 rec = load_le<u64>(bntx.data() + records_off);
  if (rec + 0x80u > bntx.size())
    return false;
  if (load_le<u32>(bntx.data() + rec) != kBrtiMagic)
    return false;

  const u32 fmt = load_le<u32>(bntx.data() + rec + 0x1Cu);
  if (fmt != kBntxAstc4x4Unorm && fmt != kBntxAstc4x4Srgb)
    return false;

  const i32 tex_w = load_le<i32>(bntx.data() + rec + 0x24u);
  const i32 tex_h = load_le<i32>(bntx.data() + rec + 0x28u);
  const u8 layout0 = bntx[rec + 0x34u];
  const u64 data_size = load_le<u32>(bntx.data() + rec + 0x50u);  // BRTI +0x50 is u32 image size!
  const u64 levels_off = load_le<u64>(bntx.data() + rec + 0x70u);
  if (tex_w <= 0 || tex_h <= 0 || tex_w > 2048 || tex_h > 2048 || levels_off + 8u > bntx.size())
    return false;

  const u64 data_off = load_le<u64>(bntx.data() + levels_off);
  if (data_off + data_size > bntx.size())
    return false;

  decode_astc_icon_blocks(bntx.data() + data_off, data_size, tex_w, tex_h, layout0,
                          platform == kPlatformOunc, dst_rgba);
  return true;
}

void load_one_icon(GamePic pic) noexcept {
  const i32 slot = game_image_icon_slot(pic);
  if (slot < 1 || slot >= kIconAtlasSlots)
    return;
  auto& meta = g_slots[static_cast<usize>(slot)];
  if (meta.ready.load(std::memory_order_acquire) || meta.lost.load(std::memory_order_acquire))
    return;

  const usize name_idx = static_cast<usize>(pic) - kFirstRomfsIcon;
  if (name_idx >= kIconNames.size()) {
    meta.lost.store(true, std::memory_order_release);
    return;
  }

  u8* dst = g_icon_pixels.data() + static_cast<usize>(slot) * kIconBytes;
  const auto mark_ready = [&]() noexcept {
    compute_alpha_box(dst, meta.box);
    meta.ready.store(true, std::memory_order_release);
    g_atlas_version.fetch_add(1u, std::memory_order_release);
  };

  // Try SD cache first if mounted.
  auto& fs = platform::sd_fs();
  FixedString<128> cache_path(platform::kSdDir);
  cache_path.cat("/cache/icon_");
  cache_path.sink().cat(slot);
  cache_path.cat(".rgba");

  if (fs.is_mounted()) {
    if (auto n = fs.read_file(cache_path.view(), {dst, kIconBytes});
        n.has_value() && *n == kIconBytes) {
      mark_ready();
      return;
    }
  }

  // Read and decompress from RomFS.
  FixedString<128> rom_path("content:/UI/Tex/Icon/");
  rom_path.cat(kIconNames[name_idx], ".bntx.zs");
  GameBuf bntx = game::romfs_read_zs(rom_path.view());
  if (!bntx || !decode_bntx_icon(bntx.span(), dst)) {
    meta.lost.store(true, std::memory_order_release);
    return;
  }

  mark_ready();

  if (fs.is_mounted()) {
    (void)platform::ensure_dir_path(fs, platform::sd_path<"cache">());
    (void)fs.write_file(cache_path.view(), {dst, kIconBytes});
  }
}

}  // namespace

i32 game_image_icon_slot(GamePic pic) noexcept {
  if (pic == GamePic::Heart)
    return 0;
  const i32 idx = static_cast<i32>(pic);
  if (idx >= static_cast<i32>(kFirstRomfsIcon) && idx < static_cast<i32>(kGamePicCount)) {
    const i32 slot = 1 + (idx - static_cast<i32>(kFirstRomfsIcon));
    return slot < kIconAtlasSlots ? slot : -1;
  }
  return -1;
}

void game_image_frame() noexcept {
  if (g_alloc_failed)
    return;
  if (!g_init_done) {
    g_icon_pixels = GameBuf::alloc(static_cast<usize>(kIconAtlasSlots) * kIconBytes, 0x1000u);
    if (!g_icon_pixels) {
      g_alloc_failed = true;
      platform::log_raw("game_image: failed to allocate icon buffer");
      return;
    }
    std::memset(g_icon_pixels.data(), 0, g_icon_pixels.size());
    // Slot 0: Heart icon (decode authentic CollectHeartBase_00 from cache if present, else fallback).
    if (!load_heart_from_pictures_cache(g_icon_pixels.data()))
      paint_heart_icon(g_icon_pixels.data());
    compute_alpha_box(g_icon_pixels.data(), g_slots[0].box);
    g_slots[0].ready.store(true, std::memory_order_release);
    g_atlas_version.fetch_add(1u, std::memory_order_release);
    g_init_done = true;
    return;
  }

  if (!g_ctrl_tried) {
    g_ctrl_tried = true;
    load_controllers_from_pictures_cache();
    return;
  }

  // Decode 1 priority (cheat) icon per frame first, then remaining icons.
  while (g_priority_cursor < kPriorityIcons.size()) {
    const GamePic pic = kPriorityIcons[g_priority_cursor++];
    const i32 slot = game_image_icon_slot(pic);
    if (slot >= 0 && !g_slots[static_cast<usize>(slot)].ready.load(std::memory_order_relaxed)) {
      load_one_icon(pic);
      return;
    }
  }
  while (g_scan_cursor < kRomfsIconCount) {
    const GamePic pic = static_cast<GamePic>(kFirstRomfsIcon + g_scan_cursor++);
    const i32 slot = game_image_icon_slot(pic);
    if (slot >= 0 && !g_slots[static_cast<usize>(slot)].ready.load(std::memory_order_relaxed) &&
        !g_slots[static_cast<usize>(slot)].lost.load(std::memory_order_relaxed)) {
      load_one_icon(pic);
      return;
    }
  }
}

std::array<f32, 4> game_image_icon_box(GamePic pic) noexcept {
  const i32 slot = game_image_icon_slot(pic);
  if (slot < 0 || slot >= kIconAtlasSlots || g_slots[static_cast<usize>(slot)].box[2] <= 0.0f)
    return {0.0f, 0.0f, 1.0f, 1.0f};
  return g_slots[static_cast<usize>(slot)].box;
}

const u8* game_image_icon_rgba(GamePic pic) noexcept {
  const i32 slot = game_image_icon_slot(pic);
  if (slot < 0 || slot >= kIconAtlasSlots || !g_icon_pixels)
    return nullptr;
  if (!g_slots[static_cast<usize>(slot)].ready.load(std::memory_order_acquire))
    return nullptr;
  return g_icon_pixels.data() + static_cast<usize>(slot) * kIconBytes;
}

u32 game_image_atlas_version() noexcept {
  return g_atlas_version.load(std::memory_order_acquire);
}

const ControllerPicBatch* game_image_controller_batch() noexcept {
  if (!g_ctrl_ready.load(std::memory_order_acquire))
    return nullptr;
  return &g_ctrl_batch;
}

}  // namespace gz::render
