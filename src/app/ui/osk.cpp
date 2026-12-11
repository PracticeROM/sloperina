#include "app/ui/osk.hpp"

#include <array>

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/settings.hpp"
#include "platform/swkbd.hpp"

namespace gz::app::ui {

namespace {

// On-screen keyboard rows.
constexpr std::array<std::string_view, 4> kRowsLower = {{
    "1234567890",
    "qwertyuiop",
    "asdfghjkl-",
    "zxcvbnm,.",
}};

constexpr std::array<std::string_view, 4> kRowsUpper = {{
    "1234567890",
    "QWERTYUIOP",
    "ASDFGHJKL_",
    "ZXCVBNM,.",
}};

constexpr std::array<std::string_view, 5> kCmds = {{"shift", "space", "back", "del", "ok"}};

// Column clamped to the row's length (rows are not all the same width).
constexpr i32 clamp_col(i32 col, std::string_view row) noexcept {
  const i32 last = static_cast<i32>(row.size()) - 1;
  return col < last ? col : last;
}

// What each row's controls do: the text line, the key rows, the command row (none for return).
constexpr std::string_view kTextHint = "d-left/right: cursor   L: done";
constexpr std::string_view kKeyHint = "d-left/right: key   L: type it";
constexpr std::string_view kCmdHint = "L: shift / space / backspace / delete / done";

constinit OskState g_osk{};

}  // namespace

OskState& osk() noexcept { return g_osk; }

void OskState::open(std::string_view title, std::string_view initial, usize max_len,
                    SmallAction<24> on_commit) noexcept {
  title_.assign(title);
  text_.assign(initial);
  max_len_ = (max_len > 0 && max_len < 63) ? max_len : 63;
  if (text_.size() > max_len_)
    text_.assign(sv_slice(text_.view(), 0, max_len_));
  cursor_ = text_.size();
  nav_row_ = 0;  // on the text line
  key_col_ = 0;
  shift_ = false;
  on_commit_ = on_commit;
  active_ = true;
}

void OskState::replace_range(usize pos, usize len, std::string_view repl) noexcept {
  FixedString<64> next;
  next.cat(sv_slice(text_.view(), 0, pos), repl, sv_slice(text_.view(), pos + len));
  text_ = next;
}

void OskState::insert_char(char ch) noexcept {
  if (text_.size() >= max_len_)
    return;
  replace_range(cursor_, 0, std::string_view(&ch, 1));
  ++cursor_;
}

void OskState::erase_before_cursor() noexcept {
  if (cursor_ == 0 || text_.empty())
    return;
  replace_range(cursor_ - 1, 1, {});
  --cursor_;
}

void OskState::erase_at_cursor() noexcept {
  if (cursor_ >= text_.size())
    return;
  replace_range(cursor_, 1, {});
}

void OskState::move_row(i32 delta) noexcept {
  nav_row_ = (nav_row_ + delta + kTotalRows) % kTotalRows;
}

void OskState::move_cursor(i32 delta) noexcept {
  if (delta < 0 && cursor_ > 0)
    --cursor_;
  else if (delta > 0 && cursor_ < text_.size())
    ++cursor_;
}

// The picked column, kept between the key rows and the command row (a shorter row takes its last).
i32 OskState::column() const noexcept {
  const i32 n = nav_row_ == 5 ? kCmdCount : static_cast<i32>(kRowsLower[static_cast<usize>(nav_row_ - 1)].size());
  return key_col_ < n ? key_col_ : n - 1;
}

void OskState::move_col(i32 delta) noexcept {
  if (nav_row_ == 0) {
    move_cursor(delta);
  } else if (nav_row_ >= 1 && nav_row_ <= kKeyRows + 1) {
    const i32 n = nav_row_ == 5 ? kCmdCount : static_cast<i32>(kRowsLower[static_cast<usize>(nav_row_ - 1)].size());
    key_col_ = (column() + delta + n) % n;
  }
}

void OskState::type_selected_key() noexcept {
  const auto row_str = (shift_ ? kRowsUpper : kRowsLower)[static_cast<usize>(nav_row_ - 1)];
  insert_char(row_str[static_cast<usize>(clamp_col(key_col_, row_str))]);
}

OskResult OskState::confirm() noexcept {
  active_ = false;
  if (on_commit_)
    on_commit_();
  return OskResult::Confirmed;
}

OskResult OskState::update(u32 fired) noexcept {
  if (!active_)
    return OskResult::Cancelled;

  if ((fired & btn::DUp) != 0)
    move_row(-1);
  if ((fired & btn::DDown) != 0)
    move_row(1);
  if ((fired & btn::DLeft) != 0)
    move_col(-1);
  if ((fired & btn::DRight) != 0)
    move_col(1);

  if ((fired & btn::L) != 0)
    move_cursor(-1);
  if ((fired & btn::R) != 0)
    move_cursor(1);
  if ((fired & btn::Y) != 0)
    shift_ = !shift_;
  if ((fired & btn::X) != 0)
    erase_before_cursor();

  if ((fired & btn::A) != 0 && nav_row_ >= 1 && nav_row_ <= kKeyRows)
    type_selected_key();

  if ((fired & btn::Plus) != 0)
    return confirm();

  if ((fired & btn::B) != 0) {
    active_ = false;
    return OskResult::Cancelled;
  }

  return OskResult::Active;
}

OskResult OskState::update_binds(BindManager& bm) noexcept {
  if (!active_)
    return OskResult::Cancelled;

  if (bm.triggered(Command::MenuReturn) || bm.triggered(Command::MenuBack)) {
    active_ = false;
    return OskResult::Cancelled;
  }

  if (bm.repeated(Command::MenuUp))
    move_row(-1);
  if (bm.repeated(Command::MenuDown))
    move_row(1);
  if (bm.repeated(Command::MenuLeft))
    move_col(-1);
  if (bm.repeated(Command::MenuRight))
    move_col(1);

  if (bm.triggered(Command::MenuSelect)) {
    if (nav_row_ == 0) {
      return confirm();
    } else if (nav_row_ >= 1 && nav_row_ <= kKeyRows) {
      type_selected_key();
    } else if (nav_row_ == 5) {
      switch (column()) {
        case 0:
          shift_ = !shift_;
          break;
        case 1:
          insert_char(' ');
          break;
        case 2:
          erase_before_cursor();
          break;
        case 3:
          erase_at_cursor();
          break;
        case 4:
          return confirm();
      }
    } else if (nav_row_ == 6) {
      active_ = false;
      return OskResult::Cancelled;
    }
  }

  return OskResult::Active;
}

void OskState::render(render::TextPanel& panel) const noexcept {
  if (!active_)
    return;
  panel.clear(0x14161Eu);
  panel.visible = true;
  panel.is_menu = true;
  panel.show_controls = true;
  panel.scale = 2;
  panel.scale_units = core_settings().menu_scale;
  panel.menu_opacity = core_settings().menu_opacity;
  panel.page_id = 0xFFFEu;
  panel.selected_item_id = nav_row_ * 16 + (nav_row_ >= 1 && nav_row_ <= 5 ? column() : 0);
  panel.rows = 9;

  const auto& bm = binds();
  panel.bind_select = bm.bind(Command::MenuSelect);
  panel.bind_return = bm.bind(Command::MenuReturn);
  panel.bind_menu = bm.bind(Command::MenuOpen);

  // As gz's menu lays it out: the breadcrumb (the menus it was opened from, then its own title) wrapped to
  // the width of its widest line (the commands') and its hints, the rows its longest hint takes.
  constexpr std::string_view kHints[3] = {kTextHint, kKeyHint, kCmdHint};
  const usize cmds_w = 2 + std::string_view("shift space back del ok").size();
  const usize items_w = 2 + text_.size() + 1 > cmds_w ? 2 + text_.size() + 1 : cmds_w;  // the text and its _
  const MenuSystem::OverLayout lay = menu_system().over_layout(title_.view(), items_w, kHints);
  panel.set_crumb(lay.crumb.view());
  panel.title_rows = static_cast<u8>(lay.title_rows);
  panel.hint_rows = static_cast<u8>(lay.hint_rows);
  const usize nl = lay.crumb.view().find('\n');
  panel.put_text(0, 0, sv_slice(lay.crumb.view(), 0, nl == std::string_view::npos ? lay.crumb.size() : nl), 0xF5D685u);
  panel.set_row_meta(0, render::RowKind::Title, 0, false, lay.crumb.view());
  panel.set_row_meta(1, render::RowKind::Gap, 0, false, {});
  // its scroll bar over all its rows, the thumb filling it
  panel.scroll_first = 2;
  panel.scroll_visible = 7;
  panel.scroll_total = 7;
  panel.scroll_top = 0;

  // A selectable grid row; the selected one carries the cursor span.
  auto grid_row = [&](usize prow, std::string_view text, bool selected, i32 item_id,
                      usize cursor_start, usize cursor_len) {
    panel.put_text(2, prow, text, selected ? 0xFFFFFFu : 0xECE8DEu);
    panel.set_row_meta(prow, render::RowKind::Item, 0, selected, text);
    panel.row_meta[prow].grid = true;
    panel.row_meta[prow].item_id = item_id;
    if (selected) {
      panel.row_meta[prow].cursor_start = static_cast<i16>(cursor_start);
      panel.row_meta[prow].cursor_len = static_cast<i16>(cursor_len);
    }
  };

  // Row 2: the text line, the _ showing the cursor at the end.
  FixedString<64> field;
  field.cat(text_.view(), '_');
  grid_row(2, field.view(), nav_row_ == 0, 0, cursor_, 1);

  // Rows 3..6: the key rows, their keys one space apart.
  const auto& rows = shift_ ? kRowsUpper : kRowsLower;
  for (i32 r = 0; r < kKeyRows; ++r) {
    FixedString<40> line;
    const auto rstr = rows[static_cast<usize>(r)];
    for (usize c = 0; c < rstr.size(); ++c) {
      if (c > 0)
        line.push_back(' ');
      line.push_back(rstr[c]);
    }
    grid_row(static_cast<usize>(3 + r), line.view(), nav_row_ == r + 1, 1 + r,
             static_cast<usize>(clamp_col(key_col_, rstr)) * 2, 1);
  }

  // Row 7: the commands (shift space back del ok).
  FixedString<40> cmd_line;
  usize cmd_start = 0;
  usize cmd_len = 0;
  const i32 cmd_col = key_col_ < kCmdCount ? key_col_ : kCmdCount - 1;
  for (i32 i = 0; i < kCmdCount; ++i) {
    if (i > 0)
      cmd_line.push_back(' ');
    const std::string_view word = i == 0 && shift_ ? std::string_view("SHIFT") : kCmds[static_cast<usize>(i)];
    if (i == cmd_col) {
      cmd_start = cmd_line.size();
      cmd_len = word.size();
    }
    cmd_line.append(word);
  }
  grid_row(7, cmd_line.view(), nav_row_ == 5, 5, cmd_start, cmd_len);

  // Row 8: return.
  panel.put_text(2, 8, tr("return"), nav_row_ == 6 ? 0xFFFFFFu : 0xECE8DEu);
  panel.set_row_meta(8, render::RowKind::Back, 0, nav_row_ == 6, tr("return"));
  panel.row_meta[8].item_id = 6;

  panel.set_widest(cmd_line.view(), {}, kCmdHint);
  panel.cols = lay.cols;  // gz's width (the lines put above widen it as they go)
  panel.has_any_hint = true;
  const std::string_view hint = nav_row_ == 0 ? kTextHint : nav_row_ <= kKeyRows ? kKeyHint
                                : nav_row_ == 5 ? kCmdHint : std::string_view{};
  FixedString<128> h;
  auto sink = h.sink();
  bm.expand(tr(hint), sink);
  panel.set_hint(h.view());
}

void open_text_input(std::string_view title, std::string_view initial, usize max_len,
                     bool use_system_keyboard, SmallAction<24> on_commit) noexcept {
  if (use_system_keyboard) {
    FixedString<64> result;
    auto sw = platform::show_swkbd(title, initial, max_len, result);
    if (sw.has_value()) {
      g_osk.open(title, result.view(), max_len, {});
      g_osk.close();
      if (on_commit)
        on_commit();
      return;
    }
    if (sw.error() == platform::SwkbdError::Cancelled)
      return;
  }
  g_osk.open(title, initial, max_len, on_commit);
}

}  // namespace gz::app::ui
