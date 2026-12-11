#pragma once

#include <array>
#include <string_view>

namespace gz::render {
struct TextPanel;
}

namespace gz::render::gpu {

// In a menu row's value: what follows here is drawn after the value's chevrons (a number's
// "/ max").
inline constexpr char kValueAfter = '\x1F';

// The words the GPU UI draws itself (the watches' header, the menu's controls bar, a
// command with no buttons).
inline constexpr std::array<std::string_view, 5> kUiWords = {"watches", "select", "return", "close", "unbound"};

// Their translations are made on the game thread, into the menu panel of the frame being built
// (the language table is loaded and freed there); the render thread reads them from the frame it
// draws, never from the table. `fn` gives a text's translation, or the text.
using UiTranslate = std::string_view (*)(std::string_view en) noexcept;
void set_ui_translator(UiTranslate fn) noexcept;
// Game thread: kUiWords translated into `panel`.
void translate_ui_words(TextPanel& panel) noexcept;
// Render thread: the panel whose words ui_tr gives (the frame being drawn), or none: English.
void use_ui_words(const TextPanel* panel) noexcept;
// One of kUiWords in the language of the frame being drawn; any other text as it is.
std::string_view ui_tr(std::string_view en) noexcept;
// The frame being drawn is in a language other than English.
bool ui_translated() noexcept;

}  // namespace gz::render::gpu
