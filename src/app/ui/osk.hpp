#pragma once

#include <string_view>

#include "app/ui/menu.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "render/cpu_ui.hpp"

namespace gz::app::ui {

enum class OskResult : u8 {
  Active = 0,
  Confirmed = 1,
  Cancelled = 2,
};

// In-menu on-screen keyboard and swkbd bridge.
class OskState {
 public:
  constexpr OskState() noexcept = default;

  void open(std::string_view title, std::string_view initial, usize max_len = 63,
            SmallAction<24> on_commit = {}) noexcept;
  void close() noexcept { active_ = suspended_ = false; }
  // Open but put away with the menu (the keyboard is a menu page): not active until it reopens.
  void suspend(bool s) noexcept { suspended_ = active_ && s; }
  constexpr bool active() const noexcept { return active_ && !suspended_; }

  OskResult update_binds(BindManager& bm) noexcept;
  void render(render::TextPanel& panel) const noexcept;

  constexpr std::string_view text() const noexcept { return text_.view(); }
  constexpr std::string_view title() const noexcept { return title_.view(); }
  // The keyboard as a menu page: the row the cursor is on (0 the text line ... 6 return) and that
  // row's line.
  constexpr i32 row() const noexcept { return nav_row_; }
  constexpr bool on_return() const noexcept { return nav_row_ == kReturnRow; }
  void row_line(StringSink& out) const noexcept;
  constexpr usize cursor() const noexcept { return cursor_; }

 private:
  static constexpr i32 kKeyRows = 4;
  static constexpr i32 kTotalRows = 7;  // 0=text, 1..4=keys, 5=cmds, 6=return
  static constexpr i32 kReturnRow = 6;
  static constexpr i32 kCmdCount = 5;   // shift, space, back, del, ok

  void replace_range(usize pos, usize len, std::string_view repl) noexcept;
  void insert_char(char ch) noexcept;
  void erase_before_cursor() noexcept;
  void erase_at_cursor() noexcept;
  void move_row(i32 delta) noexcept;
  void move_col(i32 delta) noexcept;
  void move_cursor(i32 delta) noexcept;
  void type_selected_key() noexcept;
  i32 column() const noexcept;
  OskResult confirm() noexcept;

  bool active_ = false;
  bool suspended_ = false;
  bool shift_ = false;
  i32 nav_row_ = 0;  // 0=text, 1..4=key rows, 5=cmd row, 6=return
  i32 key_col_ = 0;  // the picked column, kept between rows
  usize cursor_ = 0;
  usize max_len_ = 63;
  FixedString<32> title_{};
  FixedString<64> text_{};
  SmallAction<24> on_commit_{};
};

OskState& osk() noexcept;

// Unified text input entry point: tries platform::show_swkbd() when `use_system_keyboard` is true,
// falling back cleanly to the in-menu OskState modal.
void open_text_input(std::string_view title, std::string_view initial, usize max_len,
                     bool use_system_keyboard, SmallAction<24> on_commit) noexcept;

}  // namespace gz::app::ui
