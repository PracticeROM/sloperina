#include "render/game_font.hpp"

#include <array>
#include <bit>
#include <string_view>
#include <atomic>
#include <cstring>

#include "core/binary.hpp"
#include "core/jump.hpp"
#include "game/romfs.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"

namespace gz::render {

namespace {

constexpr usize kScratchSize = 128u << 10;
constexpr usize kArenaSize = 384u << 10;
constexpr usize kMaxCachedGlyphs = 512;
constexpr u32 kScrambleMagic = 0x7F9A0218u;

constinit GameBuf g_scratch{};
constinit usize g_scratch_used = 0;
constinit gz_jump_buf_t g_tt_jump{};
constinit bool g_tt_armed = false;

void* tt_alloc(usize n) noexcept {
  n = (n + 15u) & ~usize{15u};
  if (!g_scratch || g_scratch_used + n > kScratchSize || n > kScratchSize) {
    if (g_tt_armed)
      GZ_JUMP_BACK(g_tt_jump);
    return nullptr;
  }
  void* p = g_scratch.data() + g_scratch_used;
  g_scratch_used += n;
  return p;
}

inline double tt_sqrt(double v) noexcept {
#if defined(__aarch64__)
  double r;
  __asm__("fsqrt %d0, %d1" : "=w"(r) : "w"(v > 0.0 ? v : 0.0));
  return r;
#else
  return __builtin_sqrt(v > 0.0 ? v : 0.0);
#endif
}

}  // namespace

}  // namespace gz::render

#define STBTT_ifloor(x) ((int)__builtin_floor(x))
#define STBTT_iceil(x) ((int)__builtin_ceil(x))
#define STBTT_sqrt(x) gz::render::tt_sqrt(x)
#define STBTT_pow(x, y) __builtin_pow(x, y)
#define STBTT_fmod(x, y) __builtin_fmod(x, y)
#define STBTT_cos(x) __builtin_cos(x)
#define STBTT_acos(x) __builtin_acos(x)
#define STBTT_fabs(x) __builtin_fabs(x)
#define STBTT_malloc(x, u) ((void)(u), gz::render::tt_alloc(x))
#define STBTT_free(x, u) ((void)(u), (void)(x))
#define STBTT_assert(x) ((void)0)
#define STBTT_strlen(x) std::strlen(x)
#define STBTT_memcpy __builtin_memcpy
#define STBTT_memset __builtin_memset
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "third_party/stb_truetype.h"
#pragma GCC diagnostic pop

namespace gz::render {

namespace {

constexpr const char* kFaceFiles[3] = {
    "content:/Font2/Scalable/ClarimoUDPE-Regular.Nin_Ounce_NVN2.bfotf.zs",
    "content:/Font2/Scalable/ClarimoUDPE-DemiBold.Nin_Ounce_NVN2.bfotf.zs",
    "content:/Font2/Scalable/External.Nin_Ounce_NVN2.bfotf.zs",
};

constinit stbtt_fontinfo g_faces[3]{};
constinit GameBuf g_face_data[3]{};
constinit bool g_face_loaded[3]{};
constinit GameBuf g_arena{};
constinit usize g_arena_used = 0;
constinit std::array<RasterGlyph, kMaxCachedGlyphs> g_cache{};
constinit usize g_cache_count = 0;
constinit std::atomic<bool> g_ready{false};

u32 load_be32(const u8* p) noexcept { return std::byteswap(load_le<u32>(p)); }

// Loaded face for `face`, or -1.
int loaded_face(FontFace face) noexcept {
  const int fi = std::to_underlying(face);
  return (fi >= 0 && fi < 3 && g_face_loaded[fi]) ? fi : -1;
}

// BFOTF: big-endian words XORed with a key derived from the header. XORing each word's raw bytes
// with the byte-swapped key does the same in place, with no per-word endian conversion.
bool unscramble_bfotf(u8* data, usize size) noexcept {
  if (size < 16)
    return false;
  const u32 key = load_be32(data + 4) ^ static_cast<u32>(size - 8);
  if ((load_be32(data) ^ key) != kScrambleMagic)
    return false;
  const u32 raw_key = std::byteswap(key);
  for (usize i = 8; i + 4 <= size; i += 4) {
    const u32 w = load_le<u32>(data + i) ^ raw_key;
    std::memcpy(data + i, &w, sizeof(w));
  }
  return true;
}

}  // namespace

bool game_font_load() noexcept {
  if (g_ready.load(std::memory_order_acquire))
    return true;
  if (!g_scratch)
    g_scratch = GameBuf::alloc(kScratchSize, 16);
  if (!g_arena)
    g_arena = GameBuf::alloc(kArenaSize, 16);
  if (!g_scratch || !g_arena)
    return false;

  for (int i = 0; i < 3; ++i) {
    GameBuf d = game::romfs_read_zs(kFaceFiles[i]);
    if (!d || !unscramble_bfotf(d.data(), d.size())) {
      if (i < 2) {
        platform::log_raw("game_font: failed to load ClarimoUDPE BFOTF");
        return false;
      }
      platform::log_raw("game_font: External button glyph font unavailable (continuing)");
      continue;
    }
    g_scratch_used = 0;
    if (!stbtt_InitFont(&g_faces[i], d.data() + 8, 0)) {
      if (i < 2) {
        platform::log_raw("game_font: stbtt_InitFont failed");
        return false;
      }
      continue;
    }
    g_face_data[i] = std::move(d);
    g_face_loaded[i] = true;
  }

  g_arena_used = 0;
  g_cache_count = 0;
  g_ready.store(true, std::memory_order_release);
  platform::log_raw(g_face_loaded[2] ? "game_font: loaded ClarimoUDPE + External button glyphs"
                                     : "game_font: loaded ClarimoUDPE Regular + DemiBold");
  return true;
}

bool game_font_ready() noexcept { return g_ready.load(std::memory_order_acquire); }

u32 button_index_to_glyph(int button_index) noexcept {
  static constexpr std::array<u32, 24> kGlyphs = {{
      glyph::kBtnA,        glyph::kBtnB,        glyph::kBtnX,         glyph::kBtnY,
      glyph::kLStickPress, glyph::kRStickPress, glyph::kBtnL,         glyph::kBtnR,
      glyph::kBtnZL,       glyph::kBtnZR,       glyph::kPlus,         glyph::kMinus,
      glyph::kDpadLeft,    glyph::kDpadUp,      glyph::kDpadRight,    glyph::kDpadDown,
      glyph::kLStick,      glyph::kLStick,      glyph::kLStick,       glyph::kLStickDown,
      glyph::kRStick,      glyph::kRStick,      glyph::kRStick,       glyph::kRStickDown,
  }};
  if (button_index < 0 || button_index >= static_cast<int>(kGlyphs.size()))
    return 0u;
  return kGlyphs[static_cast<usize>(button_index)];
}

i32 game_font_ascent(FontFace face, i32 pixel_height) noexcept {
  if (!game_font_ready())
    return pixel_height;
  const int fi = loaded_face(face);
  if (fi < 0)
    return pixel_height;
  const f32 scale = stbtt_ScaleForPixelHeight(&g_faces[fi], static_cast<f32>(pixel_height));
  int asc = 0, desc = 0, gap = 0;
  stbtt_GetFontVMetrics(&g_faces[fi], &asc, &desc, &gap);
  return static_cast<i32>(static_cast<f32>(asc) * scale + 0.5f);
}

i32 game_font_kern(FontFace face, u32 prev_cp, u32 cp, i32 pixel_height) noexcept {
  if (!game_font_ready() || prev_cp == 0 || cp == 0 || pixel_height <= 0)
    return 0;
  const int fi = loaded_face(face);
  if (fi < 0)
    return 0;
  const f32 scale = stbtt_ScaleForPixelHeight(&g_faces[fi], static_cast<f32>(pixel_height));
  const int k = stbtt_GetCodepointKernAdvance(&g_faces[fi], static_cast<int>(prev_cp),
                                              static_cast<int>(cp));
  return static_cast<i32>(static_cast<f32>(k) * scale);
}

const RasterGlyph* game_font_glyph(FontFace face, u32 codepoint, i32 pixel_height) noexcept {
  if (!game_font_ready() || pixel_height <= 0)
    return nullptr;
  const int fi = loaded_face(face);
  if (fi < 0)
    return nullptr;
  const u32 key = (static_cast<u32>(fi) << 28) |
                  ((static_cast<u32>(pixel_height) & 0xFFu) << 20) |
                  (codepoint & 0xFFFFFu);

  for (usize i = 0; i < g_cache_count; ++i) {
    if (g_cache[i].key == key)
      return &g_cache[i];
  }

  if (g_cache_count >= kMaxCachedGlyphs || g_arena_used + 4096u > kArenaSize) {
    g_cache_count = 0;
    g_arena_used = 0;
  }

  const f32 scale = stbtt_ScaleForPixelHeight(&g_faces[fi], static_cast<f32>(pixel_height));
  int adv = 0, lsb = 0;
  stbtt_GetCodepointHMetrics(&g_faces[fi], static_cast<int>(codepoint), &adv, &lsb);

  int x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  stbtt_GetCodepointBitmapBox(&g_faces[fi], static_cast<int>(codepoint), scale, scale, &x0, &y0,
                              &x1, &y1);
  const i32 bw = x1 - x0;
  const i32 bh = y1 - y0;

  RasterGlyph& g = g_cache[g_cache_count++];
  g = {};
  g.key = key;
  g.advance = static_cast<i32>(static_cast<f32>(adv) * scale + 0.5f);
  g.xoff = x0;
  g.yoff = y0;
  g.w = bw > 0 ? bw : 0;
  g.h = bh > 0 ? bh : 0;

  if (bw > 0 && bh > 0) {
    const usize bytes = static_cast<usize>(bw) * static_cast<usize>(bh);
    if (g_arena_used + bytes <= kArenaSize) {
      u8* dst = g_arena.data() + g_arena_used;
      g_scratch_used = 0;
      g_tt_armed = true;
      if (GZ_JUMP_SET(g_tt_jump) == 0) {
        stbtt_MakeCodepointBitmap(&g_faces[fi], dst, bw, bh, bw, scale, scale,
                                  static_cast<int>(codepoint));
        g_tt_armed = false;
        g.bitmap = dst;
        g_arena_used += (bytes + 15u) & ~usize{15u};
      } else {
        g_tt_armed = false;
        g.w = 0;
        g.h = 0;
      }
    }
  }
  return &g;
}

}  // namespace gz::render
