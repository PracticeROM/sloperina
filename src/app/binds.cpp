#include "app/binds.hpp"

#include "app/settings.hpp"
#include "core/string.hpp"
#include "core/text_formats.hpp"

namespace gz::app {

namespace {

constexpr i32 kRepeatFirst = 12;
constexpr i32 kRepeatEvery = 3;
constexpr u32 kCancelBits = 0xFFFFu | (3u << 24);  // Buttons cancel chords; stick directions don't.
constexpr i32 kClearFrames = 30;
constexpr i32 kGiveUpFrames = 360;

constinit BindManager g_binds{};

}  // namespace

BindManager& binds() noexcept { return g_binds; }

FixedString<64> format_bind(u32 bind) noexcept {
  FixedString<64> out;
  const int n = bind_length(bind);
  if (n == 0) {
    out.cat("unbound");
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

  // Backwards compatibility with legacy hex bitmask format (e.g. "0x000000A0").
  if (text.size() >= 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
    if (auto hex = parse_u64(text, 16); hex.has_value())
      return mask_to_bind(static_cast<u32>(*hex));
    return std::nullopt;
  }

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
  std::array<bool, kCommandCount> active_now{};
  std::array<u32, kCommandCount> masks{};

  for (usize i = 0; i < kCommandCount; ++i) {
    CmdState& c = cmds_[i];
    const u32 b = c.bind;
    masks[i] = bind_to_mask(b);
    u8& cs = c.component_state;
    const int n = bind_length(b);
    if (!binds_enabled_ || c.disabled || n == 0) {
      cs = 0;
      continue;
    }
    if (kCommandMeta[i].any_order) {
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
      if (before != 0 && (pressed_buttons & ~masks[i] & kCancelBits) != 0) {
        cs = 0;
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
  for (usize i = 0; i < kCommandCount; ++i) {
    for (usize k = 0; active_now[i] && k < kCommandCount; ++k) {
      if (k != i && active_now[k] && masks[i] != masks[k] && (masks[i] & masks[k]) == masks[i]) {
        cmds_[i].component_state = 0;
        active_now[i] = false;
      }
    }
  }

  for (usize i = 0; i < kCommandCount; ++i) {
    CmdState& c = cmds_[i];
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

void BindManager::start_record(Command cmd) noexcept {
  recording_ = static_cast<int>(cmd);
  record_state_ = RecordState::WaitRelease;
  record_frames_ = 0;
  record_bind_ = kBindNone;
  record_chooser_ = held_now_;
  binds_enabled_ = false;
}

bool BindManager::finish_record() noexcept {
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
        if (!kCommandMeta[static_cast<usize>(recording_)].required) {
          c.bind = kBindNone;
          core_settings().dirty = true;
        }
        return finish_record();
      }
      return true;
    case RecordState::Confirm:
      if (raw_press(Command::MenuSelect, held_buttons, pressed_buttons)) {
        if (c.bind != record_bind_) {
          c.bind = record_bind_;
          core_settings().dirty = true;
        }
        return finish_record();
      }
      if (raw_press(Command::MenuBack, held_buttons, pressed_buttons) ||
          raw_press(Command::MenuReturn, held_buttons, pressed_buttons)) {
        return finish_record();
      }
      return true;
    case RecordState::WaitPress:
      if (pressed_buttons == 0) {
        if (record_frames_ < kGiveUpFrames)
          return true;
        return finish_record();
      }
      record_state_ = RecordState::Capturing;
      [[fallthrough]];
    case RecordState::Capturing:
      for (int b = 0; b < static_cast<int>(btn_idx::kCount); ++b) {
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
    return FixedString<64>("press buttons...");
  return format_bind(record_bind_);
}

std::string_view BindManager::record_hint() const noexcept {
  switch (record_state_) {
    case RecordState::WaitRelease: return "let go of everything ({bind_select} held: unbound)";
    case RecordState::WaitPress:
      return "press the new buttons in order (nothing for 6 seconds: no change)";
    case RecordState::Capturing: return "let go of them all when done";
    default: return "{bind_select}: keep this bind   {bind_back}: cancel (no change)";
  }
}

void BindManager::expand(std::string_view text, StringSink& out) const noexcept {
  usize i = 0;
  while (i < text.size()) {
    if (text[i] == '{') {
      const usize end = text.find('}', i + 1);
      if (end != std::string_view::npos) {
        const std::string_view key = sv_slice(text, i + 1, end - (i + 1));
        bool matched = false;
        for (usize c = 0; c < kCommandCount; ++c) {
          if (kCommandMeta[c].key == key) {
            const auto fmt = format_bind(cmds_[c].bind);
            out.cat(fmt.view());
            matched = true;
            break;
          }
        }
        if (matched) {
          i = end + 1;
          continue;
        }
      }
    }
    out.push_back(text[i++]);
  }
}

}  // namespace gz::app
