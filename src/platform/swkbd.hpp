#pragma once

#include <string_view>

#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::platform {

enum class SwkbdError : u8 {
  Unavailable,
  Cancelled,
};

// Opens the Switch OS software keyboard applet (dynamically resolved from platform::sdk_module()).
// Returns Result<void, SwkbdError>:
//   - ok: user confirmed text, written as sanitized ASCII into `out`.
//   - SwkbdError::Cancelled: user dismissed the keyboard.
//   - SwkbdError::Unavailable: nn::swkbd not exported or failed fast (caller should fall back to OSK).
[[nodiscard]] Result<void, SwkbdError> show_swkbd(std::string_view header, std::string_view initial,
                                    usize max_chars, FixedString<64>& out) noexcept;

}  // namespace gz::platform
