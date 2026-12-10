#pragma once

// Switch NpadButton bit layout & packed chord ("bind") primitives.
//
// Pure constexpr Layer 1 vocabulary shared by input (platform/), rendering of button glyphs and
// input displays (render/), and command binding (app/binds). Kept free of nn:: declarations so
// render units can include it without pulling in platform/nn_sdk.hpp.

#include <array>
#include <concepts>
#include <string_view>

#include "core/types.hpp"

namespace gz::platform {

// Bit positions within nn::hid::NpadButton.
namespace btn_idx {
inline constexpr u8 A = 0, B = 1, X = 2, Y = 3, L3 = 4, R3 = 5, L = 6, R = 7, ZL = 8, ZR = 9;
inline constexpr u8 Plus = 10, Minus = 11, DLeft = 12, DUp = 13, DRight = 14, DDown = 15;
inline constexpr u8 LsLeft = 16, LsUp = 17, LsRight = 18, LsDown = 19;
inline constexpr u8 RsLeft = 20, RsUp = 21, RsRight = 22, RsDown = 23;
inline constexpr u8 SL = 24, SR = 25;
inline constexpr usize kCount = 26;
}  // namespace btn_idx

// Single-bit button masks, derived from btn_idx so the two can never disagree.
namespace btn {
inline constexpr u32 A = 1u << btn_idx::A;
inline constexpr u32 B = 1u << btn_idx::B;
inline constexpr u32 X = 1u << btn_idx::X;
inline constexpr u32 Y = 1u << btn_idx::Y;
inline constexpr u32 L3 = 1u << btn_idx::L3;
inline constexpr u32 R3 = 1u << btn_idx::R3;
inline constexpr u32 L = 1u << btn_idx::L;
inline constexpr u32 R = 1u << btn_idx::R;
inline constexpr u32 ZL = 1u << btn_idx::ZL;
inline constexpr u32 ZR = 1u << btn_idx::ZR;
inline constexpr u32 Plus = 1u << btn_idx::Plus;
inline constexpr u32 Minus = 1u << btn_idx::Minus;
inline constexpr u32 DLeft = 1u << btn_idx::DLeft;
inline constexpr u32 DUp = 1u << btn_idx::DUp;
inline constexpr u32 DRight = 1u << btn_idx::DRight;
inline constexpr u32 DDown = 1u << btn_idx::DDown;
inline constexpr u32 LsLeft = 1u << btn_idx::LsLeft;
inline constexpr u32 LsUp = 1u << btn_idx::LsUp;
inline constexpr u32 LsRight = 1u << btn_idx::LsRight;
inline constexpr u32 LsDown = 1u << btn_idx::LsDown;
inline constexpr u32 RsLeft = 1u << btn_idx::RsLeft;
inline constexpr u32 RsUp = 1u << btn_idx::RsUp;
inline constexpr u32 RsRight = 1u << btn_idx::RsRight;
inline constexpr u32 RsDown = 1u << btn_idx::RsDown;
inline constexpr u32 SL = 1u << btn_idx::SL;
inline constexpr u32 SR = 1u << btn_idx::SR;
}  // namespace btn

inline constexpr std::array<std::string_view, btn_idx::kCount> kButtonNames = {{
    "A",       "B",       "X",        "Y",       "L3",      "R3",     "L",        "R",
    "ZL",      "ZR",      "plus",     "minus",   "d-left",  "d-up",   "d-right",  "d-down",
    "ls-left", "ls-up",   "ls-right", "ls-down", "rs-left", "rs-up",  "rs-right", "rs-down",
    "SL",      "SR",
}};

constexpr std::string_view button_name(int button_index) noexcept {
  if (button_index < 0 || button_index >= static_cast<int>(btn_idx::kCount))
    return {};
  return kButtonNames[static_cast<usize>(button_index)];
}

// A bind packs up to kBindMax button indices (in press order) into one byte each; unused bytes
// hold kBindEnd, so kBindNone (all 0xFF) is the empty chord.
inline constexpr usize kBindMax = 4;
inline constexpr u8 kBindEnd = 0xFFu;
inline constexpr u32 kBindNone = 0xFFFFFFFFu;

template <std::same_as<u8>... Idx>
  requires(sizeof...(Idx) >= 1 && sizeof...(Idx) <= kBindMax)
constexpr u32 pack_bind(Idx... idx) noexcept {
  u32 bind = kBindNone;
  int n = 0;
  ((bind = (bind & ~(0xFFu << (8 * n))) | (static_cast<u32>(idx) << (8 * n)), ++n), ...);
  return bind;
}

constexpr int bind_button(u32 bind, int i) noexcept {
  return static_cast<int>((bind >> (8 * i)) & 0xFFu);
}

constexpr int bind_length(u32 bind) noexcept {
  int n = 0;
  while (n < static_cast<int>(kBindMax) &&
         bind_button(bind, n) < static_cast<int>(btn_idx::kCount)) {
    ++n;
  }
  return n;
}

// Appends button index `b` as the next component of `bind` (no-op if already full).
constexpr u32 bind_append(u32 bind, int b) noexcept {
  const int n = bind_length(bind);
  if (n >= static_cast<int>(kBindMax))
    return bind;
  return (bind & ~(0xFFu << (8 * n))) | (static_cast<u32>(b) << (8 * n));
}

constexpr u32 bind_to_mask(u32 bind) noexcept {
  u32 mask = 0;
  for (int i = 0, n = bind_length(bind); i < n; ++i)
    mask |= 1u << bind_button(bind, i);
  return mask;
}

constexpr u32 mask_to_bind(u32 mask) noexcept {
  u32 bind = kBindNone;
  for (int b = 0; b < static_cast<int>(btn_idx::kCount); ++b) {
    if ((mask & (1u << b)) != 0)
      bind = bind_append(bind, b);
  }
  return bind;
}

static_assert(pack_bind(btn_idx::R, btn_idx::DLeft) == 0xFFFF0C07u);
static_assert(bind_length(kBindNone) == 0 && bind_length(pack_bind(btn_idx::A)) == 1);
static_assert(bind_to_mask(pack_bind(btn_idx::R, btn_idx::A)) == (btn::R | btn::A));
static_assert(mask_to_bind(btn::L | btn::L3) == pack_bind(btn_idx::L3, btn_idx::L));

}  // namespace gz::platform
