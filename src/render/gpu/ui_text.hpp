#pragma once

#include <string_view>

namespace gz::render::gpu {

// In a menu row's value: what follows here is drawn after the value's chevrons (a number's
// "/ max").
inline constexpr char kValueAfter = '\x1F';

// The words the GPU UI draws itself (the watches' header), in the menu's language: `fn` gives a
// text's translation, or the text.
using UiTranslate = std::string_view (*)(std::string_view en) noexcept;
void set_ui_translator(UiTranslate fn) noexcept;
std::string_view ui_tr(std::string_view en) noexcept;

}  // namespace gz::render::gpu
