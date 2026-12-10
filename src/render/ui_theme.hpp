#pragma once

#include "core/types.hpp"

namespace gz::render::theme {

// Warm Zelda UI palette shared between GPU UI and host native_ui preview.
inline constexpr u32 kBandDarkRgb = 0x0A0908u;
inline constexpr u32 kTitleRgb = 0xF5D685u;
inline constexpr u32 kCrumbRgb = 0xC4B284u;
inline constexpr u32 kNormalRgb = 0xECE8DEu;
inline constexpr u32 kSelectedRgb = 0xFFFFFFu;
inline constexpr u32 kDimRgb = 0x969187u;
inline constexpr u32 kLogRgb = 0xCDC8BEu;
inline constexpr u32 kFaintRgb = 0x5A5752u;
inline constexpr u32 kCheckOnRgb = 0xF5D685u;
inline constexpr u32 kNoticeRgb = 0xFFE090u;
inline constexpr u32 kPauseRgb = 0xFAF5EBu;

// Host native_ui preview ARGB/RGBA colors & spacing.
inline constexpr u32 kPreviewBgRgba = 0xD8111319u;
inline constexpr u32 kPreviewBorderRgba = 0xCCE6D7AFu;
inline constexpr u32 kPreviewSelBgRgba = 0x55E6D7AFu;
inline constexpr u32 kPreviewSelLineRgba = 0xFFEFE4C4u;
inline constexpr u32 kPreviewTitleRgba = 0xFFFFDF8Eu;
inline constexpr u32 kPreviewHeadingRgba = 0xFFB8C7D9u;
inline constexpr u32 kPreviewHintRgba = 0xFFA4A8B4u;
inline constexpr u32 kPreviewToggleOnRgba = 0xFF7BE882u;
inline constexpr u32 kPreviewToggleOffRgba = 0xFFB0B4BEu;

inline constexpr i32 kCornerMarginPx = 24;
inline constexpr i32 kMenuPadPx = 14;
inline constexpr i32 kMenuIndentPx = 14;
inline constexpr i32 kWatchPadPx = 10;
inline constexpr i32 kWatchPanelW = 340;

}  // namespace gz::render::theme
