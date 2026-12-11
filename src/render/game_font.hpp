#pragma once

#include <span>
#include <string_view>

#include "core/types.hpp"

namespace gz::render {

enum class FontFace : u8 {
  Regular = 0,
  Bold = 1,
  Glyphs = 2,  // External.Nin_Ounce_NVN2.bfotf.zs (Switch button glyphs U+E040..U+E090)
  Count = 3,
};

// External font button glyph codepoints.
namespace glyph {
inline constexpr u32 kBtnA = 0xE040u;
inline constexpr u32 kBtnB = 0xE041u;
inline constexpr u32 kBtnX = 0xE042u;
inline constexpr u32 kBtnY = 0xE043u;
inline constexpr u32 kBtnL = 0xE044u;
inline constexpr u32 kBtnR = 0xE045u;
inline constexpr u32 kBtnZL = 0xE046u;
inline constexpr u32 kBtnZR = 0xE047u;
inline constexpr u32 kBtnPower = 0xE048u;
inline constexpr u32 kDpad = 0xE049u;
inline constexpr u32 kHome = 0xE04Au;
inline constexpr u32 kPlus = 0xE04Bu;
inline constexpr u32 kMinus = 0xE04Cu;
inline constexpr u32 kLStickDown = 0xE050u;
inline constexpr u32 kRStickDown = 0xE051u;
inline constexpr u32 kLStickPress = 0xE056u;
inline constexpr u32 kRStickPress = 0xE057u;
inline constexpr u32 kLStick = 0xE05Eu;
inline constexpr u32 kRStick = 0xE05Fu;
inline constexpr u32 kDpadUp = 0xE060u;
inline constexpr u32 kDpadDown = 0xE061u;
inline constexpr u32 kDpadLeft = 0xE062u;
inline constexpr u32 kDpadRight = 0xE063u;
inline constexpr u32 kDpadUpDown = 0xE064u;
inline constexpr u32 kDpadLeftRight = 0xE065u;
inline constexpr u32 kGear = 0xE067u;
inline constexpr u32 kArrowRight = 0xE087u;
inline constexpr u32 kArrowLeft = 0xE088u;
inline constexpr u32 kArrowUp = 0xE089u;
inline constexpr u32 kArrowDown = 0xE08Au;
inline constexpr u32 kClose = 0xE08Fu;
inline constexpr u32 kTriforce = 0xE090u;
}  // namespace glyph

// Maps a button index (platform::btn_idx::*) to its External font codepoint (0 if none, e.g. SL/SR).
u32 button_index_to_glyph(int button_index) noexcept;

struct RasterGlyph {
  const u8* bitmap = nullptr;  // 1-byte alpha coverage, w * h
  i32 w = 0;
  i32 h = 0;
  i32 xoff = 0;
  i32 yoff = 0;
  i32 advance = 0;
  i32 advance64 = 0;  // in 1/64 pixel, as the pen moves
  u32 key = 0;
};

bool game_font_load() noexcept;
bool game_font_ready() noexcept;
// Loads Nintendo's fonts (Clarimo UD PE Regular and DemiBold, and External's button glyphs): all of
// them or none (the panels are then drawn in gz's style).
// Render thread: a cached antialiased glyph (pixel heights 1..255). nullptr when the face has no
// such character, or the cache is full (it starts again at the next game_font_begin_draw); a glyph
// stays valid until then.
const RasterGlyph* game_font_glyph(FontFace face, u32 codepoint, i32 pixel_height) noexcept;
// Render thread: before a frame's drawing (the cache may start afresh here), and after it: false
// when a glyph was left out for want of room.
void game_font_begin_draw() noexcept;
bool game_font_draw_complete() noexcept;
i32 game_font_ascent(FontFace face, i32 pixel_height) noexcept;
i32 game_font_kern(FontFace face, u32 prev_cp, u32 cp, i32 pixel_height) noexcept;
// The kerning between two characters in 1/64 pixel.
i32 game_font_kern64(FontFace face, u32 prev_cp, u32 cp, i32 pixel_height) noexcept;
// The size to draw text `height` pixels high (ascent plus descent) in, as gz picks it: a whole em, then
// in this API's pixel heights (the same number for these faces, whose ascent plus descent is an em).
i32 game_font_em_for_height(FontFace face, i32 height) noexcept;

}  // namespace gz::render
