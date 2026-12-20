#include "app/binds.hpp"

#include "app/lang.hpp"
#include "app/settings.hpp"
#include "core/string.hpp"
#include "render/ui_frame.hpp"

namespace gz::app {

namespace {

constexpr i32 kRepeatFirst = 12;
constexpr i32 kRepeatEvery = 3;
constexpr u32 kCancelBits = 0xFFFFu | (3u << 24);  // Buttons cancel chords; stick directions don't.
constexpr i32 kClearFrames = 30;
constexpr i32 kGiveUpFrames = 360;

constinit BindManager g_binds{};
// The menu rows' paths: zeros, in .bss (BindManager's other values aren't, and keep it in .data).
constinit std::array<FixedString<kRowPathMax>, kRowBindCount> g_row_paths{};
constinit std::array<u64, kRowBindCount> g_row_keys{};

}  // namespace

BindManager& binds() noexcept { return g_binds; }

FixedString<64> format_bind(u32 bind, bool translated) noexcept {
  FixedString<64> out;
  const int n = bind_length(bind);
  if (n == 0) {
    out.cat(translated ? tr("unbound") : std::string_view("unbound"));
    return out;
  }
  for (int i = 0; i < n; ++i) {
    if (i > 0)
      out.cat(" + ");
    out.cat(button_name(bind_button(bind, i)));
  }
  return out;
}

std::optional<u32> parse_bind(std::string_view text) noexcept {
  text = trim_ascii(text);
  if (text.empty() || iequals(text, "unbound") || iequals(text, "none"))
    return kBindNone;

  u32 bind = kBindNone;
  int n = 0;
  usize pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && (text[pos] == ' ' || (n > 0 && text[pos] == '+')))
      ++pos;
    if (pos >= text.size())
      break;
    const usize start = pos;
    while (pos < text.size() && text[pos] != ' ' && !(text[pos] == '+' && pos > start))
      ++pos;
    const std::string_view tok = sv_slice(text, start, pos - start);
    int found = -1;
    for (int b = 0; b < static_cast<int>(btn_idx::kCount); ++b) {
      if (iequals(tok, platform::kButtonNames[static_cast<usize>(b)])) {
        found = b;
        break;
      }
    }
    if (found < 0 || n >= static_cast<int>(kBindMax))
      return std::nullopt;
    if ((bind_to_mask(bind) & (1u << found)) == 0) {
      bind = bind_append(bind, found);
      ++n;
    }
  }
  if (n == 0)
    return std::nullopt;
  return bind;
}

void BindManager::update(u32 held_buttons) noexcept {
  const u32 pressed = held_buttons & ~prev_held_;
  const u32 released = prev_held_ & ~held_buttons;
  prev_held_ = held_buttons;
  update(held_buttons, pressed, released);
}

void BindManager::update(u32 held_buttons, u32 pressed_buttons, u32 released_buttons) noexcept {
  held_now_ = held_buttons;
  std::array<bool, kBindSlotCount> active_now{};
  std::array<u32, kBindSlotCount> masks{};

  for (usize i = 0; i < kBindSlotCount; ++i) {
    CmdState& c = cmds_[i];
    const u32 b = c.bind;
    masks[i] = bind_to_mask(b);
    u8& cs = c.component_state;
    c.cancelled_now = false;
    const int n = bind_length(b);
    if (!binds_enabled_ || c.disabled || n == 0) {
      cs = 0;
      continue;
    }
    if (i < kCommandCount && kCommandMeta[i].any_order) {
      const bool all = (held_buttons & masks[i]) == masks[i];
      active_now[i] = all && (c.active_frames > 0 || (pressed_buttons & masks[i]) != 0);
      cs = active_now[i] ? 1u : 0u;
      continue;
    }
    const u8 before = cs;
    int j = 0;
    for (; j < n; ++j) {
      const u32 bit = 1u << bind_button(b, j);
      const u8 csm = static_cast<u8>(1u << j);
      if ((cs & csm) != 0) {
        if ((held_buttons & bit) != 0)
          continue;
        if ((cs & ~((1u << (j + 1)) - 1u)) != 0)
          cs = 0;
        else
          cs = static_cast<u8>(cs & ~csm);
        break;
      }
      if ((released_buttons & bit) != 0) {
        cs = 0;
        break;
      }
      if (before != 0 && (pressed_buttons & ~masks[i] & kCancelBits) != 0) {  // something else meanwhile
        cs = 0;
        c.cancelled_now = true;
        break;
      }
      if ((pressed_buttons & bit) != 0)
        cs = static_cast<u8>(cs | csm);
      else
        break;
    }
    active_now[i] = (cs != 0 && j == n);
  }

  // Subset suppression: a bind whose buttons are a strict subset of another active bind gives way.
  for (usize i = 0; i < kBindSlotCount; ++i) {
    for (usize k = 0; active_now[i] && k < kBindSlotCount; ++k) {
      if (k != i && active_now[k] && masks[i] != masks[k] && (masks[i] & masks[k]) == masks[i]) {
        cmds_[i].component_state = 0;
        active_now[i] = false;
        cmds_[i].cancelled_now = true;
      }
    }
  }

  for (usize i = 0; i < kBindSlotCount; ++i) {
    CmdState& c = cmds_[i];
    // Its buttons still down: something ended it, not letting go.
    if (!active_now[i] && c.active_frames > 0 && c.component_state == 0 && masks[i] != 0 &&
        (held_buttons & masks[i]) == masks[i])
      c.cancelled_now = true;
    c.active_frames = active_now[i] ? (c.active_frames + 1) : 0;
    c.pressed_now = (c.active_frames == 1);
    c.repeat_now = c.pressed_now || (c.active_frames > kRepeatFirst &&
                                     ((c.active_frames - kRepeatFirst) % kRepeatEvery) == 1);
    if (c.fired > 0)
      --c.fired;
  }
}

bool BindManager::raw_press(Command cmd, u32 held_buttons, u32 pressed_buttons) const noexcept {
  const u32 m = mask(cmd);
  return m != 0 && (held_buttons & m) == m && (pressed_buttons & m) != 0;
}

void BindManager::set_row(usize row, u32 bind, std::string_view path, u64 key) noexcept {
  if (row >= kRowBindCount)
    return;
  if (recording_ == static_cast<int>(kCommandCount + row))  // its buttons would land on another row
    cancel_record();
  const bool keep = !path.empty() && path.size() < kRowPathMax && bind != kBindNone;
  cmds_[kCommandCount + row].bind = keep ? bind : kBindNone;
  g_row_paths[row].assign(keep ? path : std::string_view{});
  g_row_keys[row] = keep ? key : 0;
  ++rows_version_;
}

void BindManager::set_row_key(usize row, u64 key) noexcept {
  if (row < kRowBindCount && !g_row_paths[row].empty() && g_row_keys[row] != key) {
    g_row_keys[row] = key;
    ++rows_version_;
  }
}

u64 BindManager::row_key(usize row) const noexcept { return row < kRowBindCount ? g_row_keys[row] : 0; }

int BindManager::row_of_key(u64 key) const noexcept {
  for (usize r = 0; key != 0 && r < kRowBindCount; ++r) {
    if (g_row_keys[r] == key && !g_row_paths[r].empty())
      return static_cast<int>(r);
  }
  return -1;
}

int BindManager::free_row() const noexcept {
  for (usize r = 0; r < kRowBindCount; ++r) {
    if (g_row_paths[r].empty())
      return static_cast<int>(r);
  }
  return -1;
}

std::string_view BindManager::row_path(usize row) const noexcept {
  return row < kRowBindCount ? g_row_paths[row].view() : std::string_view{};
}


void BindManager::start_record_row(usize row) noexcept {
  if (row < kRowBindCount && !g_row_paths[row].empty())
    start_record_slot(kCommandCount + row);
}

int BindManager::start_record_new_row(std::string_view path, u64 key) noexcept {
  if (recording_ >= 0)  // its slot given back first, if it was a new row's
    cancel_record();
  const int row = free_row();
  if (row < 0 || path.empty() || path.size() >= kRowPathMax)
    return -1;
  const usize r = static_cast<usize>(row);
  cmds_[kCommandCount + r].bind = kBindNone;  // held by the recording until it ends
  g_row_paths[r].assign(path);
  g_row_keys[r] = key;
  start_record_slot(kCommandCount + r);
  return row;
}

void BindManager::free_unbound_row() noexcept {
  const int slot = recording_;
  if (slot >= static_cast<int>(kCommandCount) && cmds_[static_cast<usize>(slot)].bind == kBindNone) {
    const usize r = static_cast<usize>(slot) - kCommandCount;
    g_row_paths[r].clear();
    g_row_keys[r] = 0;
    ++rows_version_;
  }
}

void BindManager::start_record_slot(usize slot) noexcept {
  if (slot >= kBindSlotCount)
    return;
  if (recording_ >= 0 && recording_ != static_cast<int>(slot))  // one at a time: a new row's slot given back
    cancel_record();
  recording_ = static_cast<int>(slot);
  record_state_ = RecordState::WaitRelease;
  record_frames_ = 0;
  record_bind_ = kBindNone;
  record_chooser_ = held_now_;
  binds_enabled_ = false;
}

void BindManager::cancel_record() noexcept {
  free_unbound_row();
  recording_ = -1;
  record_state_ = RecordState::Idle;
  binds_enabled_ = true;
}

bool BindManager::finish_record(std::string_view how) noexcept {
  const usize slot = static_cast<usize>(recording_);
  const auto name = format_bind(cmds_[slot].bind);
  std::string_view label;
  if (slot >= kCommandCount) {  // a menu row: its path names it
    if (how.empty())  // its buttons changed
      ++rows_version_;
    label = g_row_paths[slot - kCommandCount].view();
  } else {
    label = tr(kCommandMeta[slot].label);
  }
  render::post_noticef("%.*s: %.*s%.*s", static_cast<int>(label.size()), label.data(),
                       static_cast<int>(name.size()), name.c_str(), static_cast<int>(how.size()), how.data());
  free_unbound_row();  // after the notice: it names the row by its path
  recording_ = -1;
  record_state_ = RecordState::Idle;
  binds_enabled_ = true;
  return false;  // record_frame's "recording continues" result
}

bool BindManager::record_frame(u32 held_buttons, u32 pressed_buttons) noexcept {
  if (recording_ < 0)
    return false;
  CmdState& c = cmds_[static_cast<usize>(recording_)];
  ++record_frames_;
  switch (record_state_) {
    case RecordState::WaitRelease:
      if (held_buttons == 0) {
        record_state_ = RecordState::WaitPress;
        record_frames_ = 0;
      } else if (record_chooser_ != 0 && (held_buttons & record_chooser_) == record_chooser_ &&
                 record_frames_ >= kClearFrames) {
        if (recording_ < static_cast<int>(kCommandCount) && kCommandMeta[static_cast<usize>(recording_)].required)
          return finish_record(tr(" (needed: kept)"));
        c.bind = kBindNone;
        return finish_record("");
      }
      return true;
    case RecordState::Confirm:  // select (as bound now) keeps it, back or return leaves the old one
      if (raw_press(Command::MenuSelect, held_buttons, pressed_buttons)) {
        c.bind = record_bind_;
        return finish_record("");
      }
      if (raw_press(Command::MenuBack, held_buttons, pressed_buttons) ||
          raw_press(Command::MenuReturn, held_buttons, pressed_buttons)) {
        return finish_record(tr(" (cancelled: no change)"));
      }
      return true;
    case RecordState::WaitPress:
      if (pressed_buttons == 0) {
        if (record_frames_ < kGiveUpFrames)
          return true;
        return finish_record(tr(" (nothing pressed: no change)"));
      }
      record_state_ = RecordState::Capturing;
      [[fallthrough]];
    case RecordState::Capturing:
      for (int b = 0; b < static_cast<int>(btn_idx::kCount); ++b) {
        if (bind_length(record_bind_) >= static_cast<int>(kBindMax))
          break;
        if ((pressed_buttons & (1u << b)) != 0 && (bind_to_mask(record_bind_) & (1u << b)) == 0)
          record_bind_ = bind_append(record_bind_, b);
      }
      if (held_buttons == 0)
        record_state_ = RecordState::Confirm;
      return true;
    case RecordState::Idle:
      break;
  }
  return false;
}

FixedString<64> BindManager::record_text() const noexcept {
  if (record_state_ < RecordState::Capturing)
    return FixedString<64>(tr("press the buttons, in order"));
  return format_bind(record_bind_);
}

std::string_view BindManager::record_hint() const noexcept {
  switch (record_state_) {
    case RecordState::WaitRelease: return "let go of everything (L held: unbound)";
    case RecordState::WaitPress:
      return "press the new buttons in order (nothing for 6 seconds: no change)";
    case RecordState::Capturing: return "let go of them all when done";
    default: return "L: keep this bind   B: cancel (no change)";
  }
}

namespace {

// The menu's default words in hints, and the commands now bound in their place (two: "d-left/right").
struct MenuWord {
  std::string_view word;
  Command first;
  Command second;  // Command::Count: none
};

constexpr std::array<MenuWord, 11> kMenuWords = {{
    {"d-left/right", Command::MenuLeft, Command::MenuRight},
    {"d-l/r", Command::MenuLeft, Command::MenuRight},
    {"d-up/down", Command::MenuUp, Command::MenuDown},
    {"d-u/d", Command::MenuUp, Command::MenuDown},
    {"R + d-left", Command::MenuReturn, Command::Count},
    {"d-left", Command::MenuLeft, Command::Count},
    {"d-right", Command::MenuRight, Command::Count},
    {"d-up", Command::MenuUp, Command::Count},
    {"d-down", Command::MenuDown, Command::Count},
    {"L", Command::MenuSelect, Command::Count},
    {"B", Command::MenuBack, Command::Count},
}};

constexpr bool word_char(char c) noexcept {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
         c == '/' || c == '_';
}

// The command whose key is `key`: settings.ini's "bind_<key>" without "bind_" (the menu's text),
// or the whole key; any case.
int command_of_key(std::string_view key) noexcept {
  for (usize c = 0; c < kCommandCount; ++c) {
    if (iequals(key, kCommandMeta[c].bare_key()) || iequals(key, kCommandMeta[c].key))
      return static_cast<int>(c);
  }
  return -1;
}

}  // namespace

void BindManager::expand(std::string_view text, StringSink& out) const noexcept {
  auto changed = [this](Command c) noexcept {
    const usize i = std::to_underlying(c);
    return i < kCommandCount && cmds_[i].bind != kCommandMeta[i].default_bind;
  };
  bool any_menu = false;
  for (usize c = std::to_underlying(Command::MenuReturn); c <= std::to_underlying(Command::MenuSelect); ++c)
    any_menu |= changed(static_cast<Command>(c));
  usize i = 0;
  while (i < text.size()) {
    if (text[i] == '{') {  // {key}
      const usize end = text.find('}', i + 1);
      if (end != std::string_view::npos) {
        const int found = command_of_key(sv_slice(text, i + 1, end - (i + 1)));
        if (found >= 0) {
          out.cat(format_bind(cmds_[static_cast<usize>(found)].bind).view());
          i = end + 1;
          continue;
        }
      }
    }
    if (any_menu && (i == 0 || !word_char(text[i - 1]))) {  // a menu word, whole
      const MenuWord* matched = nullptr;
      for (const MenuWord& w : kMenuWords) {
        const usize n = w.word.size();
        if (text.size() - i >= n && sv_slice(text, i, n) == w.word &&
            (i + n >= text.size() || !word_char(text[i + n]))) {
          matched = &w;
          break;
        }
      }
      if (matched) {
        if (changed(matched->first) || changed(matched->second)) {
          out.cat(format_bind(bind(matched->first)).view());
          if (matched->second != Command::Count) {
            out.push_back('/');
            out.cat(format_bind(bind(matched->second)).view());
          }
        } else {
          out.cat(matched->word);  // as it is
        }
        i += matched->word.size();
        continue;
      }
    }
    out.push_back(text[i++]);
  }
}

}  // namespace gz::app
