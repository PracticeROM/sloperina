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
#include "platform/time.hpp"

namespace gz::render {

namespace {

constexpr usize kScratchSize = 128u << 10;
constexpr usize kArenaSize = 384u << 10;
constexpr usize kCacheSlots = 2048;  // a power of two
constexpr usize kCacheFull = kCacheSlots * 3 / 4;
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
// The glyph cache (render thread): open addressing by face, size and character. It's flushed only
// between draws (game_font_begin_draw), so a glyph handed out stays valid for the rest of a draw.
struct GlyphSlot {
  u32 codepoint = 0;
  u16 px = 0;
  u8 face = 0;
  u8 state = 0;  // 0 empty, 1 a glyph, 2 the face has none
  RasterGlyph glyph{};
};
constinit std::array<GlyphSlot, kCacheSlots> g_cache{};
constinit usize g_cached = 0;
constinit bool g_flush_next = false;  // full: start afresh at the next draw
constinit bool g_draw_short = false;  // this draw asked for a glyph the cache had no room for

void flush_cache() noexcept {
  for (auto& slot : g_cache)
    slot.state = 0;
  g_arena_used = 0;
  g_cached = 0;
  g_flush_next = false;
}

usize slot_of(int face, i32 px, u32 cp) noexcept {
  const u32 h = cp * 2654435761u ^ static_cast<u32>(px) * 40503u ^ static_cast<u32>(face) * 0x9E3779B9u;
  return (h ^ h >> 15) & (kCacheSlots - 1);
}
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
  const u64 start = platform::monotonic_ticks();
  if (!g_scratch)
    g_scratch = GameBuf::alloc(kScratchSize, 16);
  if (!g_arena)
    g_arena = GameBuf::alloc(kArenaSize, 16);
  bool ok = g_scratch && g_arena;
  if (!ok)
    platform::log_printf("game fonts: no memory for the glyphs");
  for (int i = 0; ok && i < 3; ++i) {
    GameBuf d = game::romfs_read_zs(kFaceFiles[i]);
    g_scratch_used = 0;
    if (!d) {
      ok = false;  // romfs logged why
    } else if (!unscramble_bfotf(d.data(), d.size()) ||
               !stbtt_InitFont(&g_faces[i], d.data() + 8, stbtt_GetFontOffsetForIndex(d.data() + 8, 0))) {
      platform::log_printf("game fonts: %s isn't a font this module can read", kFaceFiles[i]);
      ok = false;
    } else {
      g_face_data[i] = std::move(d);
      g_face_loaded[i] = true;
    }
  }
  game::romfs_release();  // the zstd dictionary is only needed for loading
  if (!ok) {
    for (int i = 0; i < 3; ++i) {
      g_face_data[i] = GameBuf{};
      g_face_loaded[i] = false;
    }
    g_arena = GameBuf{};
    g_scratch = GameBuf{};
    return false;
  }
  flush_cache();
  g_ready.store(true, std::memory_order_release);
  platform::log_printf("game fonts: Clarimo UD PE and the button glyphs loaded (%u ms)",
                       static_cast<unsigned>((platform::monotonic_ticks() - start) * 1000u /
                                             platform::tick_frequency()));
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

i32 game_font_kern64(FontFace face, u32 prev_cp, u32 cp, i32 pixel_height) noexcept {
  if (!game_font_ready() || prev_cp == 0 || cp == 0 || pixel_height <= 0)
    return 0;
  const int fi = loaded_face(face);
  if (fi < 0)
    return 0;
  const f32 scale = stbtt_ScaleForPixelHeight(&g_faces[fi], static_cast<f32>(pixel_height));
  const int k = stbtt_GetCodepointKernAdvance(&g_faces[fi], static_cast<int>(prev_cp),
                                              static_cast<int>(cp));
  return k ? static_cast<i32>(static_cast<f32>(k) * scale * 64.0f) : 0;
}

i32 game_font_em_for_height(FontFace face, i32 height) noexcept {
  if (!game_font_ready() || height <= 0)
    return height;
  const int fi = loaded_face(face);
  if (fi < 0)
    return height;
  // ScaleForPixelHeight maps ascent - descent to height; ScaleForMappingEmToPixels(1) is 1 / units per em
  const f32 by_height = stbtt_ScaleForPixelHeight(&g_faces[fi], static_cast<f32>(height));
  const f32 per_unit = stbtt_ScaleForMappingEmToPixels(&g_faces[fi], 1.0f);
  const f32 em = by_height / per_unit;
  // the size the glyphs are asked for in: the faces' ascent plus descent is their em
  const f32 to_px = stbtt_ScaleForMappingEmToPixels(&g_faces[fi], 1.0f) /
                    stbtt_ScaleForPixelHeight(&g_faces[fi], 1.0f);
  return static_cast<i32>(static_cast<f32>(static_cast<i32>(em)) * to_px + 0.5f);
}

const RasterGlyph* game_font_glyph(FontFace face, u32 codepoint, i32 pixel_height) noexcept {
  if (!game_font_ready() || pixel_height <= 0 || pixel_height > 255)
    return nullptr;
  const int fi = loaded_face(face);
  if (fi < 0)
    return nullptr;
  usize i = slot_of(fi, pixel_height, codepoint);
  for (usize probe = 0; probe < kCacheSlots; ++probe, i = (i + 1) & (kCacheSlots - 1)) {
    const GlyphSlot& s = g_cache[i];
    if (s.state && s.codepoint == codepoint && s.px == pixel_height && s.face == fi)
      return s.state == 1 ? &s.glyph : nullptr;
    if (!s.state)
      break;
  }
  if (g_flush_next || g_cached >= kCacheFull) {  // full: start again with the next draw
    g_flush_next = true;
    g_draw_short = true;
    return nullptr;
  }
  GlyphSlot& s = g_cache[i];
  stbtt_fontinfo* info = &g_faces[fi];
  const f32 scale = stbtt_ScaleForPixelHeight(info, static_cast<f32>(pixel_height));
  const int index = stbtt_FindGlyphIndex(info, static_cast<int>(codepoint));
  s.codepoint = codepoint;
  s.px = static_cast<u16>(pixel_height);
  s.face = static_cast<u8>(fi);
  s.state = 2;
  ++g_cached;
  if (!index)
    return nullptr;
  int adv = 0, lsb = 0, x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  stbtt_GetGlyphHMetrics(info, index, &adv, &lsb);
  stbtt_GetGlyphBitmapBox(info, index, scale, scale, &x0, &y0, &x1, &y1);
  const i32 w = x1 - x0;
  const i32 h = y1 - y0;
  const usize bytes = (static_cast<usize>(w > 0 ? w : 0) * static_cast<usize>(h > 0 ? h : 0) + 15u) &
                      ~usize{15u};
  if (g_arena_used + bytes > kArenaSize) {
    g_flush_next = true;
    g_draw_short = true;
    s.state = 0;
    --g_cached;
    return nullptr;
  }
  u8* coverage = g_arena.data() + g_arena_used;
  if (w > 0 && h > 0) {
    g_scratch_used = 0;
    if (GZ_JUMP_SET(g_tt_jump) != 0) {  // stb ran out of scratch: a glyph this complex stays missing
      g_tt_armed = false;
      static constinit bool warned = false;
      if (!warned)
        platform::log_printf("game fonts: glyph U+%04X at %d px is too complex to draw",
                             static_cast<unsigned>(codepoint), static_cast<int>(pixel_height));
      warned = true;
      return nullptr;  // the slot stays "none"
    }
    g_tt_armed = true;
    stbtt_MakeGlyphBitmap(info, coverage, w, h, w, scale, scale, index);
    g_tt_armed = false;
  }
  g_arena_used += bytes;
  s.glyph = RasterGlyph{.bitmap = w > 0 && h > 0 ? coverage : nullptr,
                        .w = w > 0 ? w : 0,
                        .h = h > 0 ? h : 0,
                        .xoff = x0,
                        .yoff = y0,
                        .advance = static_cast<i32>(static_cast<f32>(adv) * scale + 0.5f),
                        .advance64 = static_cast<i32>(static_cast<f32>(adv) * scale * 64.0f + 0.5f),
                        .key = (static_cast<u32>(fi) << 28) | (static_cast<u32>(pixel_height) << 20) |
                               (codepoint & 0xFFFFFu)};
  s.state = 1;
  return &s.glyph;
}

void game_font_begin_draw() noexcept {
  if (g_flush_next || g_cached >= kCacheFull || g_arena_used > kArenaSize * 3 / 4)
    flush_cache();
  g_draw_short = false;
}

bool game_font_draw_complete() noexcept { return !g_draw_short; }

}  // namespace gz::render
