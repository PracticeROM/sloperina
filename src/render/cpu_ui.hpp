#pragma once

#include <array>
#include <string_view>

#include "core/triple_buffer.hpp"
#include "core/types.hpp"
#include "render/game_image.hpp"

namespace gz::render {

inline constexpr usize kPanelCols = 64;
inline constexpr usize kPanelRows = 28;
inline constexpr i32 kGlyphPx = 8;
inline constexpr i32 kScaleOne = 16;  // 1.0x scale in 1/16th steps

// Inline menu/HUD icon codes.
namespace gfx_icon {
inline constexpr u8 kNone = 0;
inline constexpr u8 kRemove = 0x04;
inline constexpr u8 kFolder = 0x05;
inline constexpr u8 kWrench = 0x06;
inline constexpr u8 kUp = 0x07;
inline constexpr u8 kDown = 0x08;
inline constexpr u8 kAdd = 0x09;
inline constexpr u8 kRight = 0x0B;
inline constexpr u8 kLeft = 0x0C;
inline constexpr u8 kFolderAdd = 0x10;
inline constexpr u8 kFolderRemove = 0x11;
inline constexpr u8 kFolderUp = 0x12;
inline constexpr u8 kSave = 0x13;
inline constexpr u8 kSaveHere = 0x14;
inline constexpr u8 kSaveAdd = 0x15;
inline constexpr u8 kLock = 0x80;
inline constexpr u8 kUnlock = 0x81;
}  // namespace gfx_icon

struct TextCell {
  u8 ch = 0;
  u32 rgb = 0;
};

enum class RowKind : u8 {
  Normal = 0,
  Title,
  Heading,
  Item,
  Submenu,
  ToggleOn,
  ToggleOff,
  Back,
  Hint,
  Gap,
  Line,
  Caption,
  Watch,
};

struct RowMeta {
  RowKind kind = RowKind::Normal;
  u8 indent = 0;
  bool selected = false;
  bool plain = false;       // For Line/Normal: normal white vs dim
  bool is_choice = false;   // Draws < value > chevrons around value
  bool grid = false;        // Monospace grid alignment (memory viewer, OSK, watches)
  bool shifted = false;     // a line under a heading set as the items are (gz's GFX_ROW_INDENT on a line)
  u8 squeeze_from = 0;      // Narrower columns from this col onward in grid mode
  i16 cursor_start = 0;     // Sub-range cursor start char (-1 = whole row; set in TextPanel::clear)
  i16 cursor_len = 0;       // Sub-range cursor length
  i32 item_id = 0;          // Stable item index on page for cursor animation (-1 when unset)
  GamePic icon = GamePic::None;
  u8 gfx_icon = 0;
  std::array<char, 129> label{};  // gz's line: up to 128 characters
  std::array<char, 97> value{};   // a value: up to 96
  std::array<char, 24> widest{};  // the widest the value can be (a number's maximum, the longest choice)
};

struct TextPanel {
  bool visible = false;
  bool is_menu = false;
  bool show_controls = false;
  bool edit_alone = false;
  bool has_any_hint = false;
  bool has_any_check = false;
  u8 title_rows = 0;  // the breadcrumb's lines (crumb: one a '\n')
  u8 hint_rows = 0;   // the rows kept for the hint: the most any item of the menu takes
  u16 page_id = 0;
  i8 nav_dir = 0;  // +1 enter submenu, -1 back, 0 same/open
  i32 selected_item_id = 0;
  i32 x = 0;
  i32 y = 0;
  i32 scale = 0;             // Legacy integer scale (1..3) for CPU fallback (0 -> default 2)
  i32 scale_units = 0;       // NUI_SC_ONE (16) units: 0=auto, 32=2x, 40=2.5x, 48=3x
  i32 menu_opacity = 0;      // 0..100 (default 60 set in clear())
  u32 bg_rgb = 0;
  usize cols = 0;
  usize rows = 0;
  i32 scroll_first = 0;
  i32 scroll_visible = 0;
  i32 scroll_total = 0;
  i32 scroll_top = 0;
  i32 inner_first = 0;
  i32 inner_visible = 0;
  i32 inner_total = 0;
  i32 inner_top = 0;
  u32 bind_select = 0;
  u32 bind_return = 0;
  u32 bind_menu = 0;
  std::array<char, 192> crumb{};
  std::array<char, 256> hint{};
  std::array<char, 64> widest_label{};
  std::array<char, 40> widest_value{};
  std::array<char, 256> widest_hint{};
  std::array<char, 64> inner_widest{};  // a list inside: its longest line (on screen or not) ...
  u8 inner_indent = 0;                  // ... at this indent
  u8 yoff = 0;                          // gz's CPU drawing: font pixels more above its text (the HUD's 1)
  // The menu panel: the GPU UI's own words (render/gpu/ui_text.hpp kUiWords) in the menu's language.
  std::array<std::array<char, 48>, 5> ui_words{};
  bool translated = false;  // a language other than English is in use
  std::array<RowMeta, kPanelRows> row_meta{};
  std::array<TextCell, kPanelCols * kPanelRows> cells{};

  void clear(u32 bg = 0x14161Eu) noexcept;
  void put_text(usize col, usize row, std::string_view text, u32 rgb = 0xFFFFFFu) noexcept;
  void set_row_meta(usize row, RowKind kind, u8 indent, bool selected, std::string_view label,
                    std::string_view value = {}) noexcept;
  void set_crumb(std::string_view text) noexcept;
  void set_hint(std::string_view text) noexcept;
  void set_widest(std::string_view label, std::string_view value, std::string_view hint_text) noexcept;
};

enum class UiStyle : u8 {
  Native = 0,
  Classic = 1,
};

enum class PanelCorner : u8 {
  TopLeft = 0,
  TopRight = 1,
  BottomLeft = 2,
  BottomRight = 3,
  TopCentre = 4,
  BottomCentre = 5,
  Custom = 6,
};

enum class InputDisplayStyle : u8 {
  Row = 0,
  Pro = 1,
  Minimal = 2,
};

enum class InputDisplaySize : u8 {
  Small = 0,
  Medium = 1,
  Large = 2,
};

enum class InputDisplayAttach : u8 {
  AboveWatches = 0,
  BelowWatches = 1,
  Free = 2,
};

struct WatchRow {
  std::array<char, 16> label{};
  std::array<char, 41> value{};  // 40 characters, as gz's "%.40s"
  u32 rgb = 0;
  bool locked = false;
};

struct WatchFrame {
  bool visible = false;
  bool show_header = false;
  PanelCorner corner = PanelCorner::TopLeft;
  i32 x = 0;
  i32 y = 0;
  usize count = 0;
  std::array<WatchRow, 26> rows{};  // gz's 26 rows, the header taking the first
};

struct LogNoticeEntry {
  std::array<char, 96> text{};
  u32 rgb = 0;
  u16 age_frames = 0;
  u16 max_frames = 0;
};

struct LogFrame {
  usize count = 0;
  std::array<LogNoticeEntry, 8> entries{};
};

struct InputDisplayFrame {
  bool visible = false;
  bool show_background = false;
  bool show_lstick = false;
  bool show_rstick = false;
  bool show_buttons = false;
  InputDisplayStyle style = InputDisplayStyle::Row;
  InputDisplaySize size = InputDisplaySize::Small;
  InputDisplayAttach attach = InputDisplayAttach::AboveWatches;
  PanelCorner corner = PanelCorner::TopLeft;
  i32 x = 0;
  i32 y = 0;
  u32 buttons = 0;
  i32 lx = 0;
  i32 ly = 0;
  i32 rx = 0;
  i32 ry = 0;
  u8 controller = 0;  // 0=Pro, 1=Grip, 2=Console
};

struct GuideFrame {
  bool visible = false;
  f32 alpha = 0.0f;
  std::array<char, 192> text{};
};

struct PauseIconState {
  bool visible = false;
  bool stepping = false;
};

struct SplashState {
  bool visible = false;
  f32 alpha = 0.0f;
  std::array<char, 64> title{};
  std::array<char, 64> date{};
  std::array<char, 64> url{};
  std::array<char, 96> prompt{};
};

struct CpuUiFrame {
  UiStyle style = UiStyle::Native;
  f32 opacity = 0.0f;
  i32 scale_units = 0;
  TextPanel menu{};
  TextPanel notice{};
  WatchFrame watches{};
  LogFrame log_notices{};
  InputDisplayFrame input_display{};
  GuideFrame guide{};
  PauseIconState pause_icon{};
  SplashState splash{};
};

// Publishes text panels from the game thread to the NVN render thread without locks.
TripleBuffer<CpuUiFrame>& cpu_ui_channel() noexcept;

// Bottom-right on-screen status notices.
//
// With a translator set, post_notice shows `text(msg)` and post_noticef formats with `fmt(fmt)`,
// which must return a NUL-terminated string with the same conversions as its argument.
struct NoticeTranslator {
  std::string_view (*text)(std::string_view en) noexcept = nullptr;
  std::string_view (*fmt)(std::string_view en) noexcept = nullptr;
};
void set_notice_translator(NoticeTranslator t) noexcept;
void post_notice(std::string_view msg, u32 rgb = 0xCDC8BEu) noexcept;
void post_noticef(const char* fmt, ...) noexcept;
void tick_notices(LogFrame& out) noexcept;
bool has_active_notices() noexcept;
// Notices posted so far (the menu's own notice for a change is left out when the change posted
// one).
u32 notice_count() noexcept;

// The menu panel's rows (gz's grid) that fit under the HUD's D-pad at the menu's scale, found by
// the render thread; 0 until it has drawn.
i32 menu_rows_fit() noexcept;
// Something has been drawn on screen (until then the menu goes to the log as text).
bool drawn_on_screen() noexcept;
void set_drawn_on_screen() noexcept;
void set_menu_rows_fit(i32 rows) noexcept;

// Where the renderer really drew a panel placed by hand (PanelCorner::Custom), in thousandths of
// the visible area, after keeping it whole on screen; -1 until it has drawn it there since the
// reset. The renderer sets it, moving the panel in the menu follows it.
enum class MovedPanel : u8 { Watches, InputDisplay };
struct PanelPlace {
  i32 x = -1;
  i32 y = -1;
};
PanelPlace panel_drawn_at(MovedPanel panel) noexcept;
void set_panel_drawn_at(MovedPanel panel, i32 x, i32 y) noexcept;
void reset_panel_drawn_at(MovedPanel panel) noexcept;

// Rasterizes `panel` into `dst` (sized >= pixel_w * pixel_h * bpp) in the given NVN format.
// Returns {pixel_w, pixel_h} or {0, 0} if unsupported/empty.
struct RasterSize {
  i32 w = 0;
  i32 h = 0;
};
RasterSize rasterize_panel(const TextPanel& panel, int nvn_format, u8* dst, usize dst_bytes) noexcept;

// gz's style: what the CPU draws when the GPU UI is off or failed, in gz's 8x8 font and colours.
inline constexpr u32 kGzNormalRgb = 0xFFFFFFu;
inline constexpr u32 kGzTitleRgb = 0xA0C8FFu;
inline constexpr u32 kGzLogRgb = 0xC0C0C0u;
inline constexpr u32 kGzFaintRgb = 0x505058u;
inline constexpr u32 kGzBgRgb = 0x181820u;
inline constexpr i32 kGzMarginFontPx = 8;  // panels keep this far (font pixels, scaled) from the edges
inline constexpr i32 kGzMenuXPermille = 35;
inline constexpr i32 kGzMenuYPermille = 345;
inline constexpr i32 kGzWatchLabelW = 12;
inline constexpr i32 kGzCellH = 10;  // a row of gz's grid: the 8-pixel glyph and 2 of spacing

// The watches as gz's panel: a caption row, then each watch's label in 12 cells, a space, its value.
void gz_watches_panel(const WatchFrame& watches, i32 scale, TextPanel& out) noexcept;
// The notices: newest at the bottom, each line right-aligned.
void gz_log_panel(const LogFrame& log, i32 scale, TextPanel& out) noexcept;
// gz's start-up splash, in the log's place while it shows: its lines left-aligned in their colours.
void gz_splash_panel(const SplashState& splash, i32 scale, TextPanel& out) noexcept;
// The input display as gz's row: the sticks (-100..100), then every button in a slot of its own,
// shown while it's held.
void gz_input_panel(const InputDisplayFrame& input, i32 scale, TextPanel& out) noexcept;
// `count` pixels of one colour in an NVN format.
void fill_pixels(u8* dst, i32 count, int nvn_format, u32 rgb) noexcept;
// gz's pixel scale for a picture `height` lines high (1..3 pixels per font pixel).
i32 gz_auto_scale(i32 height) noexcept;
// The top-left of a w x h panel in a w x h area: in its corner `margin` from the edges, or (Custom)
// at x, y thousandths of the area kept whole on screen.
struct PanelPos {
  i32 x = 0;
  i32 y = 0;
};
PanelPos gz_place(PanelCorner corner, i32 x_permille, i32 y_permille, i32 w, i32 h, i32 area_w, i32 area_h,
                  i32 margin) noexcept;

}  // namespace gz::render
