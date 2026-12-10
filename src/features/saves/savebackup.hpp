#pragma once

#include <atomic>
#include <string_view>
#include <variant>

#include "app/feature.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::platform {
class IFileSystem;
}

namespace gz::features {

// Caption manager layout constants (shared with host unit tests).
namespace caption_abi {
inline constexpr usize kCapSize = 0x98;
inline constexpr usize kCapListN0 = 0x08;
inline constexpr usize kCapList0 = 0x10;
inline constexpr usize kCapListN1 = 0x48;
inline constexpr usize kCapList1 = 0x50;
inline constexpr u8 kCapEntryDone = 5;
inline constexpr usize kCapEntrySlot = 0x04;
inline constexpr usize kCapEntrySize = 0x5A0;
inline constexpr usize kCapLatest = 0x88;
inline constexpr usize kCapState = 0x8C;
inline constexpr usize kCapRequest = 0x8D;
inline constexpr usize kCapExists = 0x8E;
inline constexpr u8 kCapLoaded = 4;
inline constexpr usize kCapMqMode = 0x91;
inline constexpr u32 kReloadGiveUpFrames = 30 * kGameFps;
inline constexpr usize kLoadListList = 0x2B0;
inline constexpr u32 kHideFrames = 3;
}  // namespace caption_abi

// Game operations used by CaptionReloader: the live game's by default (kLiveCaptionOps), or a
// host test's stubs. Every entry is non-null.
struct CaptionReloadOps {
  uptr (*caption_mgr)() noexcept = nullptr;
  bool (*is_mapped)(uptr addr, usize len) noexcept = nullptr;
  void (*caption_empty)(uptr mgr) noexcept = nullptr;
  void (*caption_empty_entry)(uptr entry, i32 slot_in_list, bool mq) noexcept = nullptr;
  void (*caption_request)(uptr mgr) noexcept = nullptr;
  uptr (*find_load_list)() noexcept = nullptr;
  uptr (*find_confirm)() noexcept = nullptr;
  void (*hide_load_rows)(uptr list_obj) noexcept = nullptr;
  bool (*refresh_load_list)() noexcept = nullptr;
  bool (*on_load_screen)() noexcept = nullptr;
  bool (*game_busy)() noexcept = nullptr;
  void (*on_notice)(std::string_view msg) noexcept = nullptr;
};

extern const CaptionReloadOps kLiveCaptionOps;

class CaptionReloader {
 public:
  constexpr CaptionReloader() noexcept = default;

  // nullptr restores the live game's operations.
  void set_ops(const CaptionReloadOps* ops) noexcept { ops_ = ops ? ops : &kLiveCaptionOps; }
  void reset() noexcept;

  void request(bool changed_known = false, u32 changed_slots = 0) noexcept;
  void tick() noexcept;

  bool active() const noexcept { return !std::holds_alternative<Idle>(state_); }
  bool holding_input() const noexcept { return hold_input_; }

  // Test helper to simulate timeout expiry.
  void force_reading_frames_for_test(u32 frames) noexcept;

 private:
  struct Idle {};
  struct Waiting {};
  struct Hiding {
    u32 frames = 0;
  };
  struct Asking {};
  struct Reading {
    u32 frames = 0;
  };

  void abort_reload() noexcept;
  bool start_empty_and_ask(uptr mgr) noexcept;

  const CaptionReloadOps* ops_ = &kLiveCaptionOps;
  std::variant<Idle, Waiting, Hiding, Asking, Reading> state_{Idle{}};
  bool changed_known_ = false;
  u32 changed_slots_ = 0;
  bool in_place_ = false;
  bool hold_input_ = false;
};

// save / memfile management > save management: after the game's saves, copies of its save folder
// in save-backups/ (the newest 100 kept), or a hard save as the next numbered archive; archives
// made from the menu in save-archives/ and folders made in it; restoring one in place of the save.
// In save-archives/, a folder whose name starts with '#' is an archive, any other a folder of them.
class SaveBackupFeature final : public app::Feature {
 public:
  static constexpr usize kSaveBackupsKept = 100;
  static constexpr i32 kNumberMax = 999;

  constexpr SaveBackupFeature() noexcept = default;

  std::string_view name() const noexcept override { return "savebackup"; }
  const char* on_module_init(uptr main_base) noexcept override;
  void on_input(platform::InputArbitrator& arb) noexcept override;
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_savebackup(std::string_view args, StringSink& out) noexcept;

  u32 commit_count() const noexcept { return commits_.load(std::memory_order_relaxed); }
  void note_commit() noexcept { commits_.fetch_add(1u, std::memory_order_relaxed); }

  // A dated copy of `src_root` in save-backups/ (" - <location_label>" after the date when
  // backup_location), then the oldest past kSaveBackupsKept deleted.
  bool mirror_now(platform::IFileSystem& fs, std::string_view src_root = "save:/",
                  std::string_view location_label = {}) noexcept;
  // A copy of `src_root` where new archives go: "#<next number> - <name> - <date>" (no name: the
  // save's location); the next number then goes up by one.
  bool archive_now(platform::IFileSystem& fs, std::string_view custom_name = {},
                   std::string_view src_root = "save:/") noexcept;
  // A dated copy of `dst_root` in save-backups/, then every file of `src_dir` but the options
  // copied into it, committing each; then the game's Load list read again.
  bool restore_from(platform::IFileSystem& fs, std::string_view src_dir,
                    std::string_view dst_root = "save:/") noexcept;
  void prune_backups(platform::IFileSystem& fs, usize keep = kSaveBackupsKept) noexcept;

  // The next archive's number in archive_folder: the highest there + 1 until it is set.
  i32 next_number(platform::IFileSystem& fs) noexcept;
  void set_next_number(i32 number) noexcept;
  // The save's location as the save screen names it, e.g. "Temple of Time", or "".
  std::string_view location_name() const noexcept;

  CaptionReloader& caption_reloader() noexcept { return reloader_; }

  bool auto_backup = false;
  bool backup_location = false;
  i32 backup_kinds = 2;  // 0 = autosaves, 1 = hard saves, 2 = both
  bool hard_numbered = true;
  // Where archive now puts them: a folder in save-archives/ ("a/b"; "": save-archives/ itself).
  FixedString<64> archive_folder{};

 private:
  enum class Kind : u8 { Auto, Hard, Options, Manual, Restore };

  bool make_backup(platform::IFileSystem& fs, std::string_view src_root, std::string_view dir,
                   std::string_view folder, Kind kind, bool trim) noexcept;
  bool archive_into(platform::IFileSystem& fs, std::string_view rel, std::string_view name,
                    std::string_view src_root) noexcept;
  void back_up(bool hard) noexcept;
  void format_status(StringSink& out) const noexcept;

  // Lists of one folder at a time, for the menu.
  usize list_named() noexcept;
  usize list_automatic() noexcept;
  bool browse_into(usize i) noexcept;
  void browse_up() noexcept;
  void archive_here() noexcept;
  bool make_folder(std::string_view typed) noexcept;
  bool delete_folder() noexcept;
  bool restore(usize i) noexcept;
  bool delete_archive(usize i) noexcept;

  void fill_named() noexcept;
  void fill_automatic() noexcept;
  void open_archive(usize i, bool from_named) noexcept;
  void archive_action(i32 action) noexcept;
  void build_archive_pages() noexcept;

  std::atomic<u32> commits_{0};
  u32 last_seen_commits_ = 0;
  bool internal_commit_ = false;
  CaptionReloader reloader_{};
  const char* hook_error_ = nullptr;

  i32 next_number_ = 0;
  u32 reports_ = 0;
  bool last_failed_ = false;
  Kind last_kind_ = Kind::Auto;
  Kind last_auto_kind_ = Kind::Auto;
  i32 last_auto_number_ = 0;
  u64 last_auto_ms_ = 0;

  u16 save_page_ = 0xFFFFu;
  u16 named_page_ = 0xFFFFu;
  u16 automatic_page_ = 0xFFFFu;
  u16 archive_page_ = 0xFFFFu;
  u16 delete_page_ = 0xFFFFu;
  usize archive_open_ = 0;
  bool archive_from_named_ = true;
  i32 armed_ = -1;
  usize named_count_ = 0;
  usize named_folders_ = 0;
};

extern constinit SaveBackupFeature g_savebackup;
inline SaveBackupFeature& savebackup_feature() noexcept { return g_savebackup; }

}  // namespace gz::features
