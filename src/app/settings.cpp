#include "app/settings.hpp"

#include <array>
#include <optional>
#include <span>

#include "app/binds.hpp"
#include "app/feature.hpp"
#include "core/binary.hpp"
#include "core/containers.hpp"
#include "core/string.hpp"
#include "core/text_formats.hpp"
#include "platform/log.hpp"

namespace gz::app {

namespace {

constinit CoreSettings g_core_settings{};

class LoadVisitor final : public SettingsVisitor {
 public:
  constexpr explicit LoadVisitor(std::span<const IniEntry> entries) noexcept : entries_(entries) {}

  bool is_loading() const noexcept override { return true; }

  void visit(std::string_view key, bool& value) noexcept override {
    auto val = find_value(key);
    if (!val.has_value())
      return;
    if (*val == "1" || iequals(*val, "true") || iequals(*val, "on"))
      value = true;
    else if (*val == "0" || iequals(*val, "false") || iequals(*val, "off"))
      value = false;
  }

  void visit(std::string_view key, i32& value) noexcept override {
    auto val = find_value(key);
    if (!val.has_value())
      return;
    if (auto parsed = parse_i64(*val, 0); parsed.has_value())
      value = static_cast<i32>(*parsed);
  }

  void visit(std::string_view key, u32& value) noexcept override {
    auto val = find_value(key);
    if (!val.has_value())
      return;
    if (auto parsed = parse_u64(*val, 0); parsed.has_value())
      value = static_cast<u32>(*parsed);
  }

  void visit_bind(std::string_view key, u32& bind_value) noexcept override {
    auto val = find_value(key);
    if (!val.has_value())
      return;
    if (auto parsed = parse_bind(*val); parsed.has_value())
      bind_value = *parsed;
  }

  void visit_string(std::string_view key, FixedString<64>& value) noexcept override {
    if (auto val = find_value(key); val.has_value())
      value.assign(*val);
  }

  void visit_long_string(std::string_view key, FixedString<320>& value) noexcept override {
    if (auto val = find_value(key); val.has_value())
      value.assign(*val);
  }

 private:
  std::optional<std::string_view> find_value(std::string_view key) const noexcept {
    // Search backwards so later duplicate keys override earlier ones.
    for (usize i = entries_.size(); i-- > 0;) {
      if (entries_[i].key == key)
        return entries_[i].value;
    }
    return std::nullopt;
  }

  std::span<const IniEntry> entries_;
};

class SaveVisitor final : public SettingsVisitor {
 public:
  constexpr explicit SaveVisitor(std::span<char> buf) noexcept : sink_(buf) {}

  bool is_loading() const noexcept override { return false; }

  void visit(std::string_view key, bool& value) noexcept override {
    write_key(key, value ? "1" : "0");
  }

  void visit(std::string_view key, i32& value) noexcept override {
    sink_.cat(key, '=', value, '\n');
  }

  void visit(std::string_view key, u32& value) noexcept override {
    sink_.cat(key, "=0x", Hex{value, 8}, '\n');
  }

  void visit_bind(std::string_view key, u32& bind_value) noexcept override {
    write_key(key, format_bind(bind_value).view());
  }

  void visit_string(std::string_view key, FixedString<64>& value) noexcept override {
    write_key(key, value.view());
  }

  void visit_long_string(std::string_view key, FixedString<320>& value) noexcept override {
    write_key(key, value.view());
  }

  usize written() const noexcept { return sink_.size(); }

 private:
  void write_key(std::string_view key, std::string_view value) noexcept {
    sink_.cat(key, '=', value, '\n');
  }

  StringSink sink_;
};

void visit_all_settings(SettingsVisitor& v) noexcept {
  v.visit("settings_version", g_core_settings.settings_version);
  v.visit("menu_scale", g_core_settings.menu_scale);
  v.visit("menu_opacity", g_core_settings.menu_opacity);
  v.visit("lang_index", g_core_settings.lang_index);
  v.visit("frame_advance", g_core_settings.frame_advance);
  v.visit("frame_advance_in_pause", g_core_settings.frame_advance_in_pause);
  v.visit("pause_display", g_core_settings.pause_display);
  v.visit("fa_buffer_input", g_core_settings.fa_buffer_input);
  v.visit("remote_control", g_core_settings.remote_control);
  v.visit("system_keyboard", g_core_settings.system_keyboard);
  v.visit("hide_in_game_menus", g_core_settings.hide_in_game_menus);
  v.visit("hide_over_item_wheel", g_core_settings.hide_over_item_wheel);
  v.visit("hide_world_over_item_wheel", g_core_settings.hide_world_over_item_wheel);
  v.visit("watches_while_exploring", g_core_settings.watches_while_exploring);
  v.visit("input_display_while_exploring", g_core_settings.input_display_while_exploring);
  v.visit("watch_box_header", g_core_settings.watch_box_header);
  for (usize i = 0; i < kCommandCount; ++i) {
    u32 b = binds().bind(kCommandMeta[i].id);
    v.visit_bind(kCommandMeta[i].key, b);
    if (v.is_loading())
      binds().set_bind(kCommandMeta[i].id, b);
  }
  for_each_feature([&](Feature& f) { f.on_settings(v); });
}

constinit u32 g_log_flush_countdown = 0;
constinit i64 g_log_file_offset = 0;
constinit bool g_log_file_created = false;

// settings.ini is read and written through these (.bss, not ~14 KiB of game-thread stack).
constinit std::array<char, 8192> g_settings_io{};
constinit FixedVec<IniEntry, 192> g_ini_entries{};

}  // namespace

CoreSettings& core_settings() noexcept { return g_core_settings; }

Result<void, platform::FsError> load_settings(platform::IFileSystem& fs) noexcept {
  const auto buf = bytes_of(g_settings_io.data(), g_settings_io.size());
  bool migrated = false;
  auto n = fs.read_file(kSettingsPath, buf);
  if (!n.has_value()) {
    n = fs.read_file(kLegacySettingsPath, buf);
    if (!n.has_value())
      return Err(n.error());
    migrated = true;
  }

  const std::string_view text(g_settings_io.data(), *n);
  auto& entries = g_ini_entries;
  entries.clear();
  LineTokenizer tok(text);
  while (auto line = tok.next()) {
    if (auto entry = parse_ini_line(*line); entry.has_value())
      (void)entries.push_back(*entry);
  }
  LoadVisitor lv(entries.span());
  visit_all_settings(lv);
  g_core_settings.dirty = migrated;
  return {};
}

Result<void, platform::FsError> save_settings(platform::IFileSystem& fs) noexcept {
  auto dir = fs.create_dir(kSettingsDir);
  if (!dir.has_value())
    return Err(dir.error());

  SaveVisitor sv(g_settings_io);
  visit_all_settings(sv);

  auto wr = fs.write_file(
      kSettingsPath,
      bytes_of(std::as_const(g_settings_io).data(), sv.written()));
  if (!wr.has_value())
    return Err(wr.error());
  g_core_settings.dirty = false;
  return {};
}

void settings_log_frame(platform::IFileSystem& fs) noexcept {
  if (g_log_flush_countdown > 0) {
    --g_log_flush_countdown;
    return;
  }
  g_log_flush_countdown = 30;
  std::array<char, 2048> chunk{};
  const usize n = platform::log_take_pending(chunk);
  if (n == 0)
    return;
  if (!fs.is_mounted() && !fs.mount())
    return;
  if (!g_log_file_created) {
    (void)fs.create_dir(kSettingsDir);
    (void)fs.delete_file(kLogFilePath);
    if (!fs.create_file(kLogFilePath, 0).has_value())
      return;
    g_log_file_created = true;
    g_log_file_offset = 0;
  }
  auto sf = fs.open_scoped_file(kLogFilePath,
                                platform::OpenMode::Write | platform::OpenMode::AllowAppend);
  if (!sf.has_value())
    return;
  const auto bytes = bytes_of(std::as_const(chunk).data(), n);
  if (sf->write_at(g_log_file_offset, bytes, true).has_value())
    g_log_file_offset += static_cast<i64>(n);
}

}  // namespace gz::app
