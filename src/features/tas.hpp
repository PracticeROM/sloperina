#pragma once

#include <array>
#include <span>
#include <string_view>

#include "app/feature.hpp"
#include "core/containers.hpp"
#include "core/string.hpp"
#include "platform/fs.hpp"
#include "platform/input.hpp"

namespace gz::features {

class TasFeature final : public app::Feature {
 public:
  std::string_view name() const noexcept override { return "tas"; }
  void on_frame(bool menu_open) noexcept override;
  void on_input(platform::InputArbitrator& arb) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;

 private:
  struct Frame {
    u32 buttons = 0;
    platform::StickState sticks{};
  };

  static constexpr usize kBatchFrames = 16;
  static constexpr usize kNameMax = 40;
  static constexpr usize kFileCountMax = 40;
  static constexpr usize kHeaderSize = 16;
  static constexpr usize kFrameSize = 20;

  void refresh_page() noexcept;
  void fill_page(app::MenuBuilder& b) noexcept;
  void begin_name() noexcept;
  void start_recording() noexcept;
  void stop_recording() noexcept;
  void start_playback(usize file_index) noexcept;
  bool flush_recording() noexcept;
  bool read_playback_batch() noexcept;
  bool list_files() noexcept;
  bool make_path(std::string_view name, FixedString<128>& path) const noexcept;
  static bool valid_name(std::string_view name) noexcept;
  static void encode_frame(const Frame& frame, std::span<u8, kFrameSize> out) noexcept;
  static Frame decode_frame(std::span<const u8, kFrameSize> in) noexcept;
  static void write_u32(u8* out, u32 value) noexcept;
  static u32 read_u32(const u8* in) noexcept;

  u16 page_id_ = 0xFFFFu;
  std::array<FixedString<kNameMax + 1>, kFileCountMax> files_{};
  usize file_count_ = 0;
  FixedString<kNameMax + 1> pending_name_{};
  FixedString<128> current_path_{};
  FixedVec<Frame, kBatchFrames> batch_{};
  usize playback_batch_pos_ = 0;
  u32 recording_frames_ = 0;
  u32 playback_frames_ = 0;
  u32 playback_index_ = 0;
  Frame playback_frame_{};
  bool prepared_ = false;
  bool recording_ = false;
  bool playback_ = false;
  bool defer_one_frame_ = false;
  bool menu_open_ = false;
};

extern TasFeature g_tas;

}  // namespace gz::features
