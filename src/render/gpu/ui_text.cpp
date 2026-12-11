#include "render/gpu/ui_text.hpp"

#include "core/string.hpp"
#include "core/types.hpp"
#include "render/cpu_ui.hpp"

namespace gz::render::gpu {

namespace {

constinit UiTranslate g_ui_tr = nullptr;
constinit const TextPanel* g_words = nullptr;  // the render thread's (and the held presents', under the present lock)

}  // namespace

void set_ui_translator(UiTranslate fn) noexcept { g_ui_tr = fn; }

void translate_ui_words(TextPanel& panel) noexcept {
  for (usize i = 0; i < kUiWords.size(); ++i)
    copy_to_array(panel.ui_words[i], g_ui_tr ? g_ui_tr(kUiWords[i]) : kUiWords[i]);
}

void use_ui_words(const TextPanel* panel) noexcept { g_words = panel; }

bool ui_translated() noexcept { return g_words && g_words->translated; }

std::string_view ui_tr(std::string_view en) noexcept {
  for (usize i = 0; i < kUiWords.size(); ++i) {
    if (kUiWords[i] != en)
      continue;
    if (g_words && g_words->ui_words[i][0])
      return std::string_view(g_words->ui_words[i].data());
    return en;
  }
  return en;
}

}  // namespace gz::render::gpu
