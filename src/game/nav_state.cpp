#include "game/nav_state.hpp"

#include "game/env.hpp"
#include "game/offsets.hpp"

namespace gz::game {

namespace {

constexpr u32 kUiMgrScreenCountOff = 0x08;
constexpr u32 kUiMgrScreensOff = 0x10;
constexpr u32 kUiMaxScreens = 256;
constexpr std::string_view kWheelName = "ShortCut_00";

constexpr std::string_view kDialogName = "MessageDialog_00";
constexpr std::string_view kMsgPrefix = "EventFlowMsg/";

constinit uptr g_cached_wheel = 0;
constinit uptr g_cached_dialog = 0;

template <usize N>
bool read_cstr(uptr addr, FixedString<N>& out) noexcept {
  out.clear();
  if (addr < 0x1000u)
    return false;
  const auto& env = active_env();
  auto p = env.ptr<char>(addr);
  for (usize i = 0; i + 1 < N; ++i) {
    auto ch = p.read_at<char>(static_cast<u32>(i));
    if (!ch.has_value())
      break;
    if (*ch == '\0')
      break;
    out.push_back(*ch);
  }
  return !out.empty();
}

bool screen_is_named(uptr screen_addr, std::string_view want) noexcept {
  const auto& env = active_env();
  auto name_ptr = env.ptr<void>(screen_addr).read_at<uptr>(off::kUiScreenName);
  if (!name_ptr.has_value())
    return false;
  FixedString<40> name;
  return read_cstr(*name_ptr, name) && name.view() == want;
}

uptr find_screen_by_name(std::string_view want) noexcept {
  const auto& env = active_env();
  if (!env)
    return 0;
  auto mgr = env.singleton(env.build->ui_mgr_ptr);
  if (!mgr.has_value())
    return 0;
  auto count = mgr->read_at<u32>(kUiMgrScreenCountOff);
  auto screens = mgr->follow<void>(kUiMgrScreensOff);
  if (!count.has_value() || !screens.has_value())
    return 0;
  const u32 n = *count < kUiMaxScreens ? *count : kUiMaxScreens;
  for (u32 i = 0; i < n; ++i) {
    auto scr = screens->read_at<uptr>(i * 8u);
    if (scr.has_value() && *scr >= 0x1000u && screen_is_named(*scr, want))
      return *scr;
  }
  return 0;
}

uptr cached_screen(uptr& cache, std::string_view want) noexcept {
  if (cache != 0 && screen_is_named(cache, want))
    return cache;
  cache = find_screen_by_name(want);
  return cache;
}

}  // namespace

i32 wheel_phase() noexcept {
  const auto& env = active_env();
  if (!env)
    return -1;
  const uptr scr = cached_screen(g_cached_wheel, kWheelName);
  if (!scr)
    return -1;
  return env.ptr<void>(scr)
      .read_at<u32>(off::kUiScreenPhase)
      .transform([](u32 v) { return static_cast<i32>(v >> 16); })
      .value_or(-1);
}

bool read_dialog(Dialog& out) noexcept {
  out = Dialog{};
  const auto& env = active_env();
  if (!env)
    return false;
  const uptr scr = cached_screen(g_cached_dialog, kDialogName);
  if (!scr)
    return false;
  auto w = env.ptr<void>(scr);
  auto raw = w.read_at<u32>(off::kMsgDlgState);
  auto cursor = w.read_at<u32>(off::kMsgDlgCursor);
  if (!raw.has_value() || !cursor.has_value())
    return false;
  out.raw = static_cast<i32>(*raw);
  switch (*raw) {
    case 12: out.state = DialogState::Closed; break;
    case 2: out.state = DialogState::Typing; break;
    case 3: out.state = DialogState::Waiting; break;
    case 6: out.state = DialogState::Turning; break;
    case 5: out.state = DialogState::ChoiceOpening; break;
    case 4: out.state = DialogState::Choice; break;
    default: out.state = DialogState::Other; break;
  }
  if (out.state == DialogState::Choice)
    out.cursor = static_cast<i32>(*cursor & 0xFFu);
  if (out.state == DialogState::Closed)
    return true;
  FixedString<112> full;
  if (auto m = w.read_at<uptr>(off::kMsgDlgMessage); m.has_value() && read_cstr(*m, full)) {
    std::string_view s = full.view();
    if (s.starts_with(kMsgPrefix))
      s.remove_prefix(kMsgPrefix.size());
    out.msg.assign(s);
  }
  return true;
}

std::string_view dialog_state_name(DialogState state) noexcept {
  switch (state) {
    case DialogState::Closed: return "closed";
    case DialogState::Typing: return "typing";
    case DialogState::Waiting: return "waiting";
    case DialogState::Turning: return "turning";
    case DialogState::ChoiceOpening: return "choices";
    case DialogState::Choice: return "choice";
    case DialogState::Other: return "other";
    case DialogState::Unknown: break;
  }
  return "?";
}

}  // namespace gz::game
