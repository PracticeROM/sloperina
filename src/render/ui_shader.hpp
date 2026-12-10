#pragma once


#include "core/types.hpp"

namespace gz::render {

enum class UiProgram : int {
  Solid = 0,
  Texture = 1,
  Count = 2,
};

struct UiShaderStage {
  const u8* control = nullptr;
  u32 control_size = 0;
  const u8* code = nullptr;
  u32 code_size = 0;
};

struct UiShaderProgram {
  UiShaderStage vertex{};
  UiShaderStage fragment{};
};

// Loads the game's MergeShader BFSHA9 from RomFS ("content:/Layout2Shader/...") and extracts
// the solid and textured UI NVN shader programs. Safe to call on the game thread.
bool ui_shader_load() noexcept;
const UiShaderProgram* ui_shader_program(UiProgram which) noexcept;

}  // namespace gz::render
