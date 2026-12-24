#include "features/tas.hpp"

#include <algorithm>

#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {
constexpr std::string_view kTasDir = platform::sd_path<"tas">();
constexpr std::string_view kExtension = ".tas";
constexpr std::array<u8, 4> kMagic = {'S', 'L', 'T', '1'};
constexpr usize kNameLength = 40;
}

constinit TasFeature g_tas{};

void TasFeature::write_u32(u8* out, u32 value) noexcept {
  for (usize i = 0; i < 4; ++i)
    out[i] = static_cast<u8>(value >> (i * 8));
}

u32 TasFeature::read_u32(const u8* in) noexcept {
  u32 value = 0;
  for (usize i = 0; i < 4; ++i)
    value |= static_cast<u32>(in[i]) << (i * 8);
  return value;
}

void TasFeature::encode_frame(const Frame& frame, std::span<u8, kFrameSize> out) noexcept {
  write_u32(out.data(), frame.buttons);
  const std::array<i32, 4> values = {frame.sticks.lx, frame.sticks.ly, frame.sticks.rx, frame.sticks.ry};
  for (usize i = 0; i < values.size(); ++i)
    write_u32(out.data() + 4 + i * 4, static_cast<u32>(values[i]));
}

TasFeature::Frame TasFeature::decode_frame(std::span<const u8, kFrameSize> in) noexcept {
  Frame frame{};
  frame.buttons = read_u32(in.data());
  frame.sticks.lx = static_cast<i32>(read_u32(in.data() + 4));
  frame.sticks.ly = static_cast<i32>(read_u32(in.data() + 8));
  frame.sticks.rx = static_cast<i32>(read_u32(in.data() + 12));
  frame.sticks.ry = static_cast<i32>(read_u32(in.data() + 16));
  return frame;
}

bool TasFeature::valid_name(std::string_view name) noexcept {
  if (name.empty() || name.size() > kNameLength || name == "." || name == "..")
    return false;
  for (char c : name) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
          c == ' ' || c == '_' || c == '-'))
      return false;
  }
  return true;
}

bool TasFeature::make_path(std::string_view name, FixedString<128>& path) const noexcept {
  if (!valid_name(name))
    return false;
  path.clear();
  auto out = path.sink();
  out.append(kTasDir);
  out.push_back('/');
  out.append(name);
  out.append(kExtension);
  return true;
}

bool TasFeature::list_files() noexcept {
  file_count_ = 0;
  auto dir = platform::sd_fs().open_scoped_dir(kTasDir, platform::OpenDirMode::Files);
  if (!dir.has_value())
    return false;
  std::array<platform::DirEntry, 24> entries{};
  for (;;) {
    const auto got = dir->read(entries);
    if (!got.has_value())
      return false;
    if (*got == 0)
      break;
    for (usize i = 0; i < *got && file_count_ < files_.size(); ++i) {
      const auto filename = entries[i].name_view();
      if (entries[i].type != platform::DirEntryType::File || !filename.ends_with(kExtension))
        continue;
      const auto stem = filename.substr(0, filename.size() - kExtension.size());
      if (valid_name(stem))
        files_[file_count_++].assign(stem);
    }
  }
  std::sort(files_.begin(), files_.begin() + file_count_,
            [](const auto& a, const auto& b) { return a.view() < b.view(); });
  return true;
}

void TasFeature::refresh_page() noexcept {
  if (page_id_ != 0xFFFFu)
    app::menu_system().rebuild_page(page_id_, [this](app::MenuBuilder& b) noexcept { fill_page(b); });
}

void TasFeature::fill_page(app::MenuBuilder& b) noexcept {
  b.label("Record and play controller inputs from the SD card.", true)
      .label("Recordings include buttons and both analog sticks.", true)
      .blank();
  if (recording_) {
    b.action("stop recording", [this]() noexcept { stop_recording(); })
        .hint("save recording to the SD card");
    b.dynamic_value("frames", [this](StringSink& out) noexcept { out.cat(recording_frames_); });
    return;
  }
  if (prepared_) {
    b.action("start recording: ", [this]() noexcept { start_recording(); })
        .value([this](StringSink& out) noexcept { out.append(pending_name_.view()); })
        .hint("close the menu and begin recording");
  } else {
    b.action("new recording", [this]() noexcept { begin_name(); })
        .hint("choose a name for a new TAS recording");
  }
  if (playback_)
    b.action("stop playback", [this]() noexcept {
      playback_ = false;
      app::menu_system().set_open(false);
      render::post_notice("TAS playback stopped");
    });
  b.blank().heading("recordings");
  for (usize i = 0; i < file_count_; ++i)
    b.action(files_[i].view(), [this, i]() noexcept { start_playback(i); });
  if (file_count_ == 0)
    b.label("none found", true);
  b.action("refresh list", [this]() noexcept { (void)list_files(); refresh_page(); });
}

void TasFeature::on_menu(app::MenuBuilder& root) noexcept {
  auto tas = root.submenu("tas");
  page_id_ = tas.page_id();
  tas.on_enter([this]() noexcept {
    (void)platform::ensure_dir_path(platform::sd_fs(), kTasDir);
    (void)list_files();
    refresh_page();
  });
  fill_page(tas);
}

void TasFeature::begin_name() noexcept {
  app::ui::open_text_input("TAS recording name", "", kNameMax, app::core_settings().system_keyboard,
                           [this]() noexcept {
    const auto name = app::ui::osk().text();
    if (!valid_name(name)) {
      render::post_notice("name must use letters, numbers, spaces, _ or -");
      return;
    }
    FixedString<128> path;
    if (!make_path(name, path))
      return;
    auto& fs = platform::sd_fs();
    (void)fs.delete_file(path.view());
    std::array<u8, kHeaderSize> header{};
    std::copy(kMagic.begin(), kMagic.end(), header.begin());
    write_u32(header.data() + 8, kFrameSize);
    write_u32(header.data() + 12, 1);
    if (!fs.is_mounted() || !fs.write_file(path.view(), header).has_value()) {
      render::post_notice("couldn't create TAS file on SD");
      return;
    }
    pending_name_.assign(name);
    prepared_ = true;
    refresh_page();
  });
}

void TasFeature::start_recording() noexcept {
  if (!prepared_)
    return;
  (void)make_path(pending_name_.view(), current_path_);
  recording_frames_ = 0;
  batch_.clear();
  playback_ = false;
  recording_ = true;
  prepared_ = false;
  defer_one_frame_ = true;
  app::menu_system().set_open(false);
  render::post_notice("TAS recording started");
}

bool TasFeature::flush_recording() noexcept {
  if (batch_.empty())
    return true;
  std::array<u8, kBatchFrames * kFrameSize> bytes{};
  for (usize i = 0; i < batch_.size(); ++i)
    encode_frame(batch_[i], std::span<u8, kFrameSize>(bytes.data() + i * kFrameSize, kFrameSize));
  const auto result = platform::append_file(
      platform::sd_fs(), current_path_.view(), std::span<const u8>(bytes.data(), batch_.size() * kFrameSize));
  batch_.clear();
  return result.has_value();
}

void TasFeature::stop_recording() noexcept {
  if (!recording_)
    return;
  const bool frames_ok = flush_recording();
  auto file = platform::sd_fs().open_scoped_file(current_path_.view(), platform::OpenMode::Write);
  std::array<u8, kHeaderSize> header{};
  std::copy(kMagic.begin(), kMagic.end(), header.begin());
  write_u32(header.data() + 4, recording_frames_);
  write_u32(header.data() + 8, kFrameSize);
  write_u32(header.data() + 12, 1);
  const bool header_ok = file.has_value() && file->write_at(0, header).has_value();
  recording_ = false;
  (void)list_files();
  refresh_page();
  render::post_notice(frames_ok && header_ok ? "TAS recording saved" : "TAS save failed (see SD card)");
}

bool TasFeature::read_playback_batch() noexcept {
  batch_.clear();
  if (playback_index_ >= playback_frames_)
    return false;
  const usize count = std::min<usize>(batch_.capacity(), playback_frames_ - playback_index_);
  std::array<u8, kBatchFrames * kFrameSize> bytes{};
  auto file = platform::sd_fs().open_scoped_file(current_path_.view(), platform::OpenMode::Read);
  if (!file.has_value())
    return false;
  const i64 offset = static_cast<i64>(kHeaderSize + playback_index_ * kFrameSize);
  const auto read = file->read_at(offset, std::span<u8>(bytes.data(), count * kFrameSize));
  if (!read.has_value() || *read != count * kFrameSize)
    return false;
  for (usize i = 0; i < count; ++i)
    batch_.push_back(decode_frame(std::span<const u8, kFrameSize>(bytes.data() + i * kFrameSize, kFrameSize)));
  playback_batch_pos_ = 0;
  return true;
}

void TasFeature::start_playback(usize file_index) noexcept {
  if (file_index >= file_count_ || recording_)
    return;
  if (!make_path(files_[file_index].view(), current_path_))
    return;
  auto file = platform::sd_fs().open_scoped_file(current_path_.view(), platform::OpenMode::Read);
  if (!file.has_value()) {
    render::post_notice("couldn't open TAS file");
    return;
  }
  std::array<u8, kHeaderSize> header{};
  const auto read = file->read_at(0, header);
  const auto size = file->size();
  if (!read.has_value() || *read != header.size() || !size.has_value() ||
      !std::equal(kMagic.begin(), kMagic.end(), header.begin()) ||
      read_u32(header.data() + 8) != kFrameSize || read_u32(header.data() + 12) != 1) {
    render::post_notice("invalid TAS file");
    return;
  }
  playback_frames_ = read_u32(header.data() + 4);
  const u64 expected = kHeaderSize + static_cast<u64>(playback_frames_) * kFrameSize;
  if (*size < static_cast<i64>(expected) || playback_frames_ == 0) {
    render::post_notice("empty or truncated TAS file");
    return;
  }
  playback_index_ = 0;
  playback_batch_pos_ = 0;
  batch_.clear();
  playback_frame_ = {};
  playback_ = true;
  recording_ = false;
  prepared_ = false;
  defer_one_frame_ = true;
  app::menu_system().set_open(false);
  render::post_notice("TAS playback started");
}

void TasFeature::on_frame(bool menu_open) noexcept {
  if (defer_one_frame_)
    return;
  menu_open_ = menu_open;
  if (playback_ && menu_open_)
    return;
  if (recording_) {
    if (menu_open)
      return;
    const auto& inp = platform::npad_input();
    if (batch_.full() && !flush_recording()) {
      recording_ = false;
      render::post_notice("TAS recording stopped: SD write failed");
      return;
    }
    if (batch_.push_back(Frame{.buttons = inp.held(), .sticks = inp.sticks()}))
      ++recording_frames_;
    if (batch_.full() && !flush_recording()) {
      recording_ = false;
      render::post_notice("TAS recording stopped: SD write failed");
    }
    return;
  }
  if (!playback_)
    return;
  if (playback_batch_pos_ >= batch_.size() && !read_playback_batch()) {
    playback_ = false;
    render::post_notice("TAS playback finished");
    return;
  }
  playback_frame_ = batch_[playback_batch_pos_++];
  ++playback_index_;
}

void TasFeature::on_input(platform::InputArbitrator& arb) noexcept {
  arb.replace_active = false;
  if (defer_one_frame_) {
    arb.block_game = true;
    defer_one_frame_ = false;
    return;
  }
  if (menu_open_)
    return;
  if (!playback_ || playback_index_ == 0)
    return;
  arb.replace_active = true;
  arb.replace_buttons = playback_frame_.buttons;
  arb.replace_sticks = playback_frame_.sticks;
}

}  // namespace gz::features
