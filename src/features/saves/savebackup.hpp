#pragma once

#include <string_view>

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
inline constexpr usize kCapListN0 = 0x08;  // s32: the entries of the normal slots (slot_00..05)
inline constexpr usize kCapList0 = 0x10;   // Entry *[]
inline constexpr usize kCapListN1 = 0x48;  // the Master Quest ones (slot_06..11)
inline constexpr usize kCapList1 = 0x50;
inline constexpr u8 kCapEntryDone = 5;       // an entry's state (+0x00): read, its picture made
inline constexpr usize kCapEntrySlot = 0x04;  // s32: an entry's slot in its list (0..5)
inline constexpr usize kCapEntrySize = 0x5A0;
inline constexpr usize kCapLatest = 0x88;   // s32: the latest save's slot; -1: the newest caption's
inline constexpr usize kCapState = 0x8C;    // u8: 0 empty, 1 reading, 2 sorting, 3 busy, 4 loaded
inline constexpr usize kCapRequest = 0x8D;  // u8: bit 0, a load is asked for
inline constexpr usize kCapExists = 0x8E;   // u8: a save is in the normal list
inline constexpr u8 kCapLoaded = 4;
inline constexpr usize kCapMqMode = 0x91;  // which six slots the menus show
// From when the reading starts: 30 s of the game's frames at 60 a second.
inline constexpr u32 kReloadGiveUpFrames = 30 * 60;
inline constexpr usize kLoadListList = 0x2B0;  // the Load list screen's list (0: not built)
inline constexpr u32 kHideFrames = 3;  // rows hidden this long before their pictures are freed
inline constexpr u32 kCaptionSlots = 12;
}  // namespace caption_abi

// The game's menu screen (GameData enum 0x578D41E1): murmur3 of its name.
namespace menu_screen {
inline constexpr u32 kNone = 0xB6EEDE09u;
inline constexpr u32 kLoading = 0x9C031F08u;
inline constexpr u32 kOption = 0xA60BA395u;
inline constexpr u32 kLoad = 0x3B849E33u;
inline constexpr u32 kSave = 0x42814D01u;
inline constexpr u32 kGameOver = 0xC936EA1Cu;  // its save prompt
}  // namespace menu_screen

// Game operations used by CaptionReloader: the live game's by default (kLiveCaptionOps), or a
// host test's stubs. Every entry is non-null.
struct CaptionReloadOps {
  // The game's CaptionMgr can be used (its pointer, empty and request functions); the same for an
  // entry's empty function and the Load list. Every build has them, so in the module these say
  // whether the game is there at all; a host test may say no.
  bool (*has_caption_mgr)() noexcept = nullptr;
  bool (*has_empty_entry)() noexcept = nullptr;
  bool (*has_load_list)() noexcept = nullptr;  // its screen, hide-rows function and confirm screen
  uptr (*caption_mgr)() noexcept = nullptr;
  bool (*is_mapped)(uptr addr, usize len) noexcept = nullptr;
  void (*caption_empty)(uptr mgr) noexcept = nullptr;
  void (*caption_empty_entry)(uptr entry, i32 slot_in_list, bool mq) noexcept = nullptr;
  void (*caption_request)(uptr mgr) noexcept = nullptr;
  uptr (*find_load_list)() noexcept = nullptr;
  uptr (*find_confirm)() noexcept = nullptr;
  void (*hide_load_rows)(uptr list_obj) noexcept = nullptr;
  bool (*refresh_load_list)() noexcept = nullptr;
  u32 (*menu_screen)() noexcept = nullptr;  // as last seen on the game's thread
  bool (*copy_busy)() noexcept = nullptr;   // a save is being copied
  void (*notice)(std::string_view msg) noexcept = nullptr;
  void (*log)(const char* fmt, ...) noexcept __attribute__((format(printf, 1, 2))) = nullptr;
};

extern const CaptionReloadOps kLiveCaptionOps;

// The game's Load list after a restore (findings/gamedata.md). The game reads the saves' captions
// (location, date, picture) into its CaptionMgr once, at start-up; its Load list shows those. After
// a restore they're emptied here and read again: only the changed slots' entries when that's
// known, else all of them through the game's request. Only with no save being copied, the captions
// settled, and none of the game's screens up that show them (its Load and Save lists draw the
// entries' pictures, which emptying frees). An open Load list (not under "Load this save?") has
// its rows hidden first, with the game's input held, and is refreshed at the end.
class CaptionReloader {
 public:
  enum class Step : u8 { Idle, Waiting, Hiding, Asking, Reading };

  constexpr CaptionReloader() noexcept = default;

  // nullptr restores the live game's operations.
  void set_ops(const CaptionReloadOps* ops) noexcept { ops_ = ops ? ops : &kLiveCaptionOps; }
  const CaptionReloadOps& ops() const noexcept { return *ops_; }
  void reset() noexcept;

  // Reads the captions again: `changed_slots` (bit n: slot_NN) when `changed_known`, else all.
  void request(bool changed_known = false, u32 changed_slots = 0) noexcept;
  void tick() noexcept;

  bool active() const noexcept { return step_ != Step::Idle; }
  Step step() const noexcept { return step_; }
  bool holding_input() const noexcept { return hold_input_; }

  // Test helper: as if reading had gone on for `frames` frames.
  void force_reading_frames_for_test(u32 frames) noexcept;

 private:
  void stop(const char* how) noexcept;
  bool captions_settled(const u8* m) const noexcept;
  bool captions_shown() const noexcept;
  uptr open_load_list() const noexcept;
  bool start_partial(u8* m) noexcept;
  void start_reading(u8* m) noexcept;
  void start_timing() noexcept;
  void time_reading(const u8* m) noexcept;
  void log_timing() const noexcept;
  // The entries of list `l` (0 normal, 1 Master Quest) when readable: their count (-1: not).
  i32 list_entries(const u8* m, int l, i32 max_n, const u8* const*& entries) const noexcept;

  static constexpr usize kTimedEntries = 12;

  const CaptionReloadOps* ops_ = &kLiveCaptionOps;
  Step step_ = Step::Idle;
  u32 frames_ = 0;
  u32 hidden_frames_ = 0;
  bool changed_known_ = false;
  u16 changed_slots_ = 0;
  bool in_place_ = false;
  bool hold_input_ = false;
  // How the reading went, for the log: the frame (from the request) each entry was done, and the
  // state turned 2, 4.
  i16 entry_done_at_[kTimedEntries]{};
  i16 sorting_at_ = -1;
  i16 loaded_at_ = -1;
};

// save / memfile management > save management. Every save the game makes, autosave or from the save
// screen, ends in a commit of its save mount: main's GOT slots for nn::fs::CommitSaveData and
// nn::fs::Commit are hooked, and once the game's commit has succeeded the whole mount is copied to
// a new folder on the SD card. The copy runs inside the hook, so the game can't write the save
// again until it's done, on whatever thread the game saves from: nothing there logs or draws
// (on_frame reports on the game's thread). A hard save can instead become the next numbered
// archive. From the menu: archive now makes the same copy whenever asked; restore copies an
// archive back into the save mount, committing after each file through the sdk's CommitSaveData
// (not main's hooked slot, so it isn't backed up as a new save), after first archiving what the
// mount held. In save-archives/, a folder whose name starts with '#' is an archive, any other a
// folder of them.
class SaveBackupFeature final : public app::Feature {
 public:
  static constexpr usize kSaveBackupsKept = 100;
  static constexpr i32 kNumberMax = 999;
  static constexpr usize kFolderLen = 128;  // a folder path in save-archives/

  constexpr SaveBackupFeature() noexcept = default;

  std::string_view name() const noexcept override { return "savebackup"; }
  const char* on_module_init(uptr main_base) noexcept override;
  void on_input(platform::InputArbitrator& arb) noexcept override;
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_savebackup(std::string_view args, StringSink& out) noexcept;

  // A commit of `mount` by the game (from the commit hook, on the thread that saved).
  void on_commit(platform::IFileSystem& fs, const char* mount) noexcept;

  // A dated copy of `mount` in save-backups/ (" - <location_label>" after the date when
  // backup_location), then the oldest past kSaveBackupsKept deleted.
  bool mirror_now(platform::IFileSystem& fs, std::string_view mount = "save",
                  std::string_view location_label = {}) noexcept;
  // A copy of `mount` where new archives go: "#<next number> - <name> - <date>" (no name: the
  // save's location); the next number then goes up by one. Reported by on_frame.
  bool archive_now(platform::IFileSystem& fs, std::string_view custom_name = {},
                   std::string_view mount = "save") noexcept;
  // A dated copy of `mount` in save-backups/, then every file of `src_dir` but the top-level
  // options copied into it, committing each; then the game's Load list read again.
  bool restore_from(platform::IFileSystem& fs, std::string_view src_dir,
                    std::string_view mount = "save") noexcept;

  // The next archive's number in archive_folder: the highest there + 1 until it is set.
  i32 next_number(platform::IFileSystem& fs) noexcept;
  void set_next_number(i32 number) noexcept;
  // Where archive now puts them; a path that isn't a good folder is made "".
  void set_archive_folder(std::string_view rel) noexcept;
  std::string_view archive_folder() const noexcept { return archive_folder_.view(); }
  // The save's location as the save screen names it, e.g. "Temple of Time", or "".
  std::string_view location_name() const noexcept;

  CaptionReloader& caption_reloader() noexcept { return reloader_; }
  // The restore's commit (the sdk's CommitSaveData by default): a test's stand-in.
  void set_commit_for_test(u32 (*commit)(const char* mount) noexcept) noexcept;

  bool auto_backup = false;
  bool backup_location = false;
  i32 backup_kinds = 2;  // 0 = autosaves, 1 = hard saves, 2 = both
  bool hard_numbered = true;

 private:
  enum class Kind : u8 { Auto, Hard, Options, Manual, Restore };

  bool make_backup(platform::IFileSystem& fs, std::string_view mount, Kind kind, u32 screen,
                   std::string_view dir_path, std::string_view folder, bool trim,
                   std::string_view location) noexcept;
  void back_up(platform::IFileSystem& fs, std::string_view mount, Kind kind, u32 screen) noexcept;
  bool archive_into(platform::IFileSystem& fs, std::string_view rel, std::string_view name,
                    std::string_view mount) noexcept;
  bool restore_locked(platform::IFileSystem& fs, std::string_view from, std::string_view name,
                      std::string_view mount) noexcept;
  void report_frame() noexcept;
  void format_status(StringSink& out) const noexcept;
  const char* unavailable(platform::IFileSystem& fs) const noexcept;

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
  void folder_button(i32 part) noexcept;
  void build_archive_pages() noexcept;

  CaptionReloader reloader_{};
  const char* hook_error_ = "not hooked yet";

  i32 next_number_ = 0;  // archive now's next number; 0: not looked for yet (shared with saving)
  u32 reported_ = 0;
  u32 skips_reported_ = 0;
  Kind last_kind_ = Kind::Auto;
  Kind last_skip_kind_ = Kind::Auto;
  u32 last_screen_ = 0;
  u32 last_skip_screen_ = 0;
  i32 last_files_ = 0;
  i64 last_bytes_ = 0;
  u64 last_ms_ = 0;
  bool last_numbered_ = false;  // the last backup was a hard save's numbered archive
  Kind last_auto_kind_ = Kind::Auto;
  bool last_auto_any_ = false;
  i32 last_auto_number_ = 0;
  u64 last_auto_ms_ = 0;

  FixedString<kFolderLen> archive_folder_{};

  u16 save_page_ = 0xFFFFu;
  u16 manage_page_ = 0xFFFFu;
  u16 named_page_ = 0xFFFFu;
  u16 automatic_page_ = 0xFFFFu;
  u16 archive_page_ = 0xFFFFu;
  u16 delete_page_ = 0xFFFFu;
  usize archive_open_ = 0;
  bool archive_from_named_ = true;
  i32 armed_ = -1;
  usize named_count_ = 0;
  usize named_folders_ = 0;
  i32 folder_part_ = 0;  // the named archives' button picked
};

extern constinit SaveBackupFeature g_savebackup;
inline SaveBackupFeature& savebackup_feature() noexcept { return g_savebackup; }

}  // namespace gz::features
