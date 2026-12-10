#include "platform/input.hpp"

#include <array>

#include "platform/got.hpp"
#include "platform/log.hpp"
#include "platform/nn_sdk.hpp"

namespace gz::platform {

namespace {

constexpr usize kNpadStateBufBytes = 0x100;
constexpr u32 kNpadAttrConnected = 1u;
constexpr u32 kNpadNo1 = 0u;
constexpr u32 kNpadHandheld = 0x20u;
constexpr i32 kRepeatFirstDelay = 12;
constexpr i32 kRepeatInterval = 3;

constinit NpadInput g_npad_input{};
constinit u64 g_unknown_buttons_seen = 0;

template <typename StateT>
bool read_npad_style(u32 npad_id, u32& out_held, StickState& out_sticks, bool& out_connected) noexcept {
  alignas(8) std::array<u8, kNpadStateBufBytes> raw{};
  int count = 0;
  out_connected = false;
  nn::hid::detail::GetNpadStates(&count, reinterpret_cast<StateT*>(raw.data()), 1, npad_id);
  if (count < 1)
    return false;

  const auto* st = reinterpret_cast<const nn::hid::NpadFullKeyState*>(raw.data());
  if ((st->attributes & kNpadAttrConnected) == 0)
    return false;

  out_connected = true;

  // Log any unknown button bits beyond A..D-pad, stick directions, SL, SR once each.
  const u64 unknown = st->buttons & ~0x3FFFFFFull;
  if ((unknown & ~g_unknown_buttons_seen) != 0) {
    g_unknown_buttons_seen |= unknown;
    log_printf("input: buttons this module doesn't know, from NpadIdType %u: 0x%llx",
               static_cast<unsigned>(npad_id), static_cast<unsigned long long>(unknown));
  }

  out_held |= static_cast<u32>(st->buttons);
  if (st->lx || st->ly) {
    out_sticks.lx = st->lx;
    out_sticks.ly = st->ly;
  }
  if (st->rx || st->ry) {
    out_sticks.rx = st->rx;
    out_sticks.ry = st->ry;
  }

  constexpr i32 kOff = 0x3000;
  return (st->buttons & 0xFFFFu) != 0 || st->lx > kOff || st->lx < -kOff || st->ly > kOff ||
         st->ly < -kOff || st->rx > kOff || st->rx < -kOff || st->ry > kOff || st->ry < -kOff;
}

template <typename StateT>
struct HidHookSlot {
  using Fn = int (*)(StateT*, int, const u32&);
  static inline constinit Fn next = nullptr;

  static int wrapper(StateT* out, int count, const u32& id) {
    const int n = next(out, count, id);
    g_npad_input.filter_game_states(out, n < count ? n : count);
    return n;
  }
};

}  // namespace

NpadInput& npad_input() noexcept { return g_npad_input; }

void NpadInput::update() noexcept {
  const u32 prev_held = held_;
  held_ = 0;
  sticks_ = {};

  std::array<bool, 3> connected{};
  std::array<bool, 3> used{};
  used[0] = read_npad_style<nn::hid::NpadFullKeyState>(kNpadNo1, held_, sticks_, connected[0]);
  used[1] = read_npad_style<nn::hid::NpadJoyDualState>(kNpadNo1, held_, sticks_, connected[1]);
  used[2] = read_npad_style<nn::hid::NpadHandheldState>(kNpadHandheld, held_, sticks_, connected[2]);

  for (usize i = 0; i < 3; ++i) {
    const auto cur_idx = static_cast<usize>(controller_);
    if (used[i] || (!connected[cur_idx] && connected[i]))
      controller_ = static_cast<ControllerKind>(i);
  }

  pressed_ = held_ & ~prev_held;
  released_ = prev_held & ~held_;
  if (pressed_ != 0) {
    repeat_ = pressed_;
    repeat_countdown_ = kRepeatFirstDelay;
    fired_ = pressed_;
  } else if ((repeat_ & held_) != 0) {
    repeat_ &= held_;
    if (--repeat_countdown_ <= 0) {
      repeat_countdown_ = kRepeatInterval;
      fired_ = repeat_;
    } else {
      fired_ = 0;
    }
  } else {
    repeat_ = 0;
    fired_ = 0;
  }
}

void NpadInput::filter_game_states(void* states, int count) const noexcept {
  filter_npad_states(arbitrator_, states, count);
}

const char* NpadInput::hook_game(uptr main_base) noexcept {
  const char* last_err = nullptr;
  auto hook_one = [&]<typename StateT>(std::string_view sym) {
    using Slot = HidHookSlot<StateT>;
    using Fn = typename Slot::Fn;
    if (const char* err = got_hook<Fn>(main_base, sym, &Slot::wrapper, Slot::next,
                                       static_cast<Fn>(&nn::hid::GetNpadStates)))
      last_err = err;
  };

  hook_one.template operator()<nn::hid::NpadFullKeyState>(
      "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadFullKeyStateEiRKj");
  hook_one.template operator()<nn::hid::NpadHandheldState>(
      "_ZN2nn3hid13GetNpadStatesEPNS0_17NpadHandheldStateEiRKj");
  hook_one.template operator()<nn::hid::NpadJoyDualState>(
      "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyDualStateEiRKj");
  hook_one.template operator()<nn::hid::NpadJoyLeftState>(
      "_ZN2nn3hid13GetNpadStatesEPNS0_16NpadJoyLeftStateEiRKj");
  hook_one.template operator()<nn::hid::NpadJoyRightState>(
      "_ZN2nn3hid13GetNpadStatesEPNS0_17NpadJoyRightStateEiRKj");
  return last_err;
}

}  // namespace gz::platform
