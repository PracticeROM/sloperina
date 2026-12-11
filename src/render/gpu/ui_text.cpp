#include "render/gpu/ui_text.hpp"

#include "core/types.hpp"

namespace gz::render::gpu {

namespace {

constinit UiTranslate g_ui_tr = nullptr;

}  // namespace

void set_ui_translator(UiTranslate fn) noexcept { g_ui_tr = fn; }

std::string_view ui_tr(std::string_view en) noexcept { return g_ui_tr ? g_ui_tr(en) : en; }

}  // namespace gz::render::gpu
