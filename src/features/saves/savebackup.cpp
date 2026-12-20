#include "features/saves/savebackup.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <new>
#include <utility>

#include "app/binds.hpp"
#include "app/lang.hpp"
#include "app/remote_args.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "core/binary.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/pouch.hpp"
#include "game/save_commit.hpp"
#include "game/safety_mgr.hpp"
#include "platform/fs.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "platform/time.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {

using caption_abi::kCaptionSlots;

constexpr std::string_view kBackupsRoot = platform::sd_path<"save-backups">();
constexpr std::string_view kArchivesRoot = platform::sd_path<"save-archives">();  // never trimmed
constexpr std::array<std::string_view, 3> kBackupKindLabels = {
    {"autosaves", "hard saves", "both"}};

constexpr u32 kMaxDepth = 4;  // save mount: slot_NN/ inside its root
constexpr usize kCopyChunk = 64u * 1024u;
constexpr usize kPathLen = 256;
constexpr usize kStampLen = 96;  // "2026-11-15_21-30-05 - Inside Ganondorf's Castle", with room
constexpr usize kListed = 128;
constexpr usize kNameMax = 30;
constexpr u64 kSameSaveMs = 3000;
constexpr std::string_view kRestoreSkip = "option.sav";  // the options: left as they are
constexpr u32 kSaveLocationHash = 0xF74E0E8Eu;
constexpr u32 kMenuScreenHash = 0x578D41E1u;

constexpr std::array<const char*, 5> kKindNames = {
    {"autosave", "hard save", "options", "manual", "before restore"}};  // not menu text

struct Location {
  std::string_view key;
  std::string_view name;
};

// The save caption's location (String64 0xF74E0E8E, kept in caption.sav), e.g. "TimeTemple", and
// its English name from the game's LocationMsg/Location.msbt (EUen).
constexpr std::array<Location, 36> kLocations = {{
    {"BottomOfTheWell", "Bottom of the Well"},  // not menu text
    {"DeathMountainCrater", "Death Mountain Crater"},  // not menu text
    {"DeathMountainTrail", "Death Mountain Trail"},  // not menu text
    {"DesertColossus", "Evil Desert Colossus"},  // not menu text
    {"DodongoCavern", "Dodongo Cavern"},  // not menu text
    {"DreamWorld", "Hall of Fallen Foes"},  // not menu text
    {"FireTemple", "Fire Temple"},  // not menu text
    {"ForestTemple", "Forest Temple"},  // not menu text
    {"GanonCastle", "Ganondorf's Castle"},  // not menu text
    {"GerudoFortress", "Gerudo Fortress"},  // not menu text
    {"GerudoTrainingGround", "Gerudo Proving Grounds"},  // not menu text
    {"GerudoValley", "Gerudo Valley"},  // not menu text
    {"GoronCity", "Goron City"},  // not menu text
    {"Graveyard", "Graveyard"},  // not menu text
    {"HountedWasteland", "Mirage Desert"},  // not menu text
    {"HyruleCastle", "Hyrule Castle"},  // not menu text
    {"HyruleField", "Hyrule Field"},  // not menu text
    {"IceCavern", "Ice Cavern"},  // not menu text
    {"IngoRanch", "Ingo Ranch"},  // not menu text
    {"InsideGanonCastle", "Inside Ganondorf's Castle"},  // not menu text
    {"InsideJabuJabuBelly", "Lord Jabu-Jabu's Belly"},  // not menu text
    {"InsideTheDekuTree", "Great Deku Tree"},  // not menu text
    {"KakarikoVillage", "Kakariko Village"},  // not menu text
    {"KokiriForest", "Kokiri Forest"},  // not menu text
    {"LakeHylia", "Lake Hylia"},  // not menu text
    {"LonLonRanch", "Lon Lon Ranch"},  // not menu text
    {"LostWood", "Lost Woods"},  // not menu text
    {"Market", "Hyrule Castle Town"},  // not menu text
    {"SacredForestMeadow", "Sacred Grove"},  // not menu text
    {"ShadowTemple", "Shadow Temple"},  // not menu text
    {"SpiritTemple", "Spirit Temple"},  // not menu text
    {"TimeTemple", "Temple of Time"},  // not menu text
    {"WaterTemple", "Water Temple"},  // not menu text
    {"ZoraDomain", "Zora Domain"},  // not menu text
    {"ZoraFountain", "Zora Fountain"},  // not menu text
    {"ZoraRiver", "Zora River"},  // not menu text
}};

using Stamp = FixedString<kStampLen>;
using Path = FixedString<kPathLen>;

// --- the copy's working state (one copy at a time: busy_) ----------------------------------------

alignas(8) constinit std::array<u8, kCopyChunk> g_chunk{};
alignas(8) constinit std::array<u8, 4096> g_compare_chunk{};
// One directory entry per depth, raw so they stay in .bss (DirEntry's defaults aren't all zero).
alignas(8) constinit std::array<std::array<u8, sizeof(platform::DirEntry)>, kMaxDepth + 1> g_entries{};
constinit i32 g_files_copied = 0;
constinit i64 g_bytes_copied = 0;
constinit FixedString<320> g_error{};
// While restoring: the mount to commit after each file (else empty), and the top-level file not
// copied.
constinit FixedString<32> g_commit_mount{};
constinit bool g_skip_options = false;
constinit u32 (*g_commit)(const char* mount) noexcept = nullptr;

// Shared with the thread that saves.
constinit std::atomic<i32> g_busy{0};  // a copy is running
constinit std::atomic<u32> g_menu_screen{menu_screen::kNone};  // as last seen on the game's thread
constinit std::atomic<u32> g_reports{0};  // copies finished: on_frame reports each new one
constinit std::atomic<u32> g_skips{0};    // commits not backed up

bool take_busy() noexcept { return g_busy.exchange(1, std::memory_order_acquire) == 0; }
void drop_busy() noexcept { g_busy.store(0, std::memory_order_release); }

// The game's save mount, as its commits name it ("save" in 1.1.1, before any commit this session).
constinit FixedString<32> g_save_mount("save");
// What the last backup did, for on_frame and the menu.
constinit FixedString<32> g_last_mount{};
constinit Stamp g_last_stamp{};
constinit FixedString<320> g_last_error{};
constinit Path g_last_auto{};  // the last automatic backup's folder (its path)
// The location as last seen on the game's thread: the copy may run on another.
constinit FixedString<64> g_location_key{};

// The last list (named or automatic): its folder, then its entries, folders first.
constinit Path g_list_path{};
constinit std::array<Stamp, kListed> g_list_names{};
constinit usize g_list_count = 0;
constinit usize g_list_dirs = 0;
constinit std::array<Stamp, kListed> g_scan{};  // next number's look at a folder
// The named archives' folder looked at ("": save-archives/ itself).
constinit FixedString<SaveBackupFeature::kFolderLen> g_browsing{};

u32 sdk_commit(const char* mount) noexcept { return game::sdk_commit_save_data(mount); }

void join(Path& out, std::string_view dir, std::string_view name) noexcept {
  out.clear();
  auto s = out.sink();
  s.cat(dir);
  if (!dir.empty() && dir.back() != '/')
    s.push_back('/');
  s.cat(name);
}

// The copy's first error: "<what> <path> (<why>)".
void fail(std::string_view what, std::string_view path, std::string_view why) noexcept {
  if (g_error.empty())
    g_error.cat(what, ' ', path, " (", why, ')');
}

void fail_code(std::string_view what, std::string_view path, u32 r) noexcept {
  FixedString<16> code("0x");  // not menu text
  code.cat(Hex{r, 0, false});
  fail(what, path, code.view());
}

// Are the two files the same (both missing counts)? false if either can't be read.
bool same_file(platform::IFileSystem& fs, std::string_view a, std::string_view b) noexcept {
  auto fa = fs.open_scoped_file(a, platform::OpenMode::Read);
  auto fb = fs.open_scoped_file(b, platform::OpenMode::Read);
  if (!fa.has_value() || !fb.has_value())
    return !fa.has_value() && !fb.has_value();
  const auto size_a = fa->size();
  const auto size_b = fb->size();
  if (!size_a.has_value() || !size_b.has_value() || *size_a != *size_b)
    return false;
  for (i64 at = 0; at < *size_a;) {
    const usize want = *size_a - at < static_cast<i64>(g_compare_chunk.size())
                           ? static_cast<usize>(*size_a - at)
                           : g_compare_chunk.size();
    const auto got_a = fa->read_at(at, {g_chunk.data(), want});
    const auto got_b = fb->read_at(at, {g_compare_chunk.data(), want});
    if (!got_a.has_value() || !got_b.has_value() || *got_a != want || *got_b != want ||
        std::memcmp(g_chunk.data(), g_compare_chunk.data(), want) != 0)
      return false;
    at += static_cast<i64>(want);
  }
  return true;
}

void copy_file(platform::IFileSystem& fs, std::string_view from, std::string_view to) noexcept {
  auto in = fs.open_scoped_file(from, platform::OpenMode::Read);
  if (!in.has_value()) {
    fail_code("couldn't open", from, fs.last_result());  // not menu text
    return;
  }
  const auto got_size = in->size();
  if (!got_size.has_value()) {  // not copied as an empty file
    fail_code("couldn't read", from, fs.last_result());  // not menu text
    return;
  }
  const i64 size = *got_size;
  (void)fs.delete_file(to);
  if (auto made = fs.create_file(to, size); !made.has_value()) {
    fail_code("couldn't make", to, fs.last_result());  // not menu text
    return;
  }
  auto out = fs.open_scoped_file(to, platform::OpenMode::Write);
  if (!out.has_value()) {
    fail_code("couldn't make", to, fs.last_result());  // not menu text
    return;
  }
  for (i64 at = 0; at < size;) {
    const usize want = size - at < static_cast<i64>(kCopyChunk) ? static_cast<usize>(size - at)
                                                                : kCopyChunk;
    const auto got = in->read_at(at, {g_chunk.data(), want});
    if (!got.has_value() || *got == 0) {
      fail_code("couldn't read", from, fs.last_result());  // not menu text
      break;
    }
    const bool last = at + static_cast<i64>(*got) >= size;
    if (auto w = out->write_at(at, {g_chunk.data(), *got}, last); !w.has_value()) {
      fail_code("couldn't write", to, fs.last_result());  // not menu text
      break;
    }
    at += static_cast<i64>(*got);
    g_bytes_copied += static_cast<i64>(*got);
  }
  out->close();
  in->close();
  ++g_files_copied;
  if (!g_commit_mount.empty()) {
    if (const u32 r = g_commit(g_commit_mount.c_str()); r != 0)
      fail_code("couldn't commit", to, r);  // not menu text
  }
}

void copy_tree(platform::IFileSystem& fs, std::string_view from, std::string_view to,
               u32 depth) noexcept {
  auto dir = fs.open_scoped_dir(from, platform::OpenDirMode::All);
  if (!dir.has_value()) {
    fail_code("couldn't list", from, fs.last_result());  // not menu text
    return;
  }
  auto* entry = ::new (static_cast<void*>(g_entries[depth].data())) platform::DirEntry{};
  Path child_from{};
  Path child_to{};
  while (true) {
    const auto n = dir->read({entry, 1});
    if (!n.has_value() || *n != 1)
      break;
    const std::string_view name = entry->name_view();
    if (name.empty() || entry->is_dot_entry())
      continue;
    if (depth == 0 && g_skip_options && name == kRestoreSkip)
      continue;
    join(child_from, from, name);
    join(child_to, to, name);
    if (entry->type == platform::DirEntryType::Directory) {
      if (depth >= kMaxDepth) {
        fail_code("too deep:", child_from.view(), 0);  // not menu text
        continue;
      }
      (void)fs.create_dir(child_to.view());
      copy_tree(fs, child_from.view(), child_to.view(), depth + 1);
    } else {
      copy_file(fs, child_from.view(), child_to.view());
    }
  }
}

constexpr usize kMaxBackupFolders = 512;  // listed when trimming
constinit std::array<Stamp, kMaxBackupFolders> g_folder_names{};

// Deletes the oldest backups (their names sort by date) past `keep`, of the first
// kMaxBackupFolders listed; one that can't be deleted counts as gone.
void trim_backups(platform::IFileSystem& fs, usize keep) noexcept {
  if (!fs.can_delete_tree())
    return;
  auto dir = fs.open_scoped_dir(kBackupsRoot, platform::OpenDirMode::All);
  if (!dir.has_value())
    return;
  usize n = 0;
  platform::DirEntry e{};
  while (n < kMaxBackupFolders) {
    auto got = dir->read({&e, 1});
    if (!got.has_value() || *got == 0)
      break;
    const std::string_view sv = e.name_view();
    if (e.type == platform::DirEntryType::Directory && !e.is_dot_entry() && sv.size() < kStampLen)
      g_folder_names[n++].assign(sv);
  }
  dir->close();
  for (; n > keep; --n) {
    usize oldest = 0;
    for (usize i = 1; i < n; ++i)
      if (g_folder_names[i].view() < g_folder_names[oldest].view())
        oldest = i;
    Path path{};
    join(path, kBackupsRoot, g_folder_names[oldest].view());
    (void)fs.delete_tree(path.view());
    g_folder_names[oldest] = g_folder_names[n - 1];
  }
}

// `text` appended with nothing a folder name can't hold.
void append_clean(StringSink& out, std::string_view text) noexcept {
  for (const char c : text) {
    const bool bad = c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
                     c == '<' || c == '>' || c == '|';
    if (!out.push_back(bad ? '_' : c))
      break;
  }
}

// A name typed with the keyboard as a folder's: what it can't hold made '_', spaces and dots off
// the end (Windows drops them), spaces off the start, cut to kNameMax.
FixedString<kNameMax + 1> clean_name(std::string_view typed) noexcept {
  FixedString<kNameMax + 1> raw{};
  {
    auto s = raw.sink();
    append_clean(s, typed);
  }
  std::string_view v = raw.view();
  while (!v.empty() && (v.back() == ' ' || v.back() == '.'))
    v.remove_suffix(1);
  while (!v.empty() && v.front() == ' ')
    v.remove_prefix(1);
  return FixedString<kNameMax + 1>(v);
}

// A named archive's number ("#12 - ..."), or 0.
i32 archive_number(std::string_view name) noexcept {
  if (name.empty() || name.front() != '#')
    return 0;
  i32 n = 0;
  for (usize i = 1; i < name.size() && name[i] >= '0' && name[i] <= '9' && n < 100000; ++i)
    n = n * 10 + (name[i] - '0');
  return n;
}

// `dir`'s folders into `names`, greatest name first (the newest backup; the highest-numbered
// archive, as their numbers are written with leading zeros); past `names.size()`, the least go.
usize list_dir(platform::IFileSystem& fs, std::string_view dir, std::span<Stamp> names) noexcept {
  auto d = fs.open_scoped_dir(dir, platform::OpenDirMode::All);
  if (!d.has_value())
    return 0;
  usize n = 0;
  platform::DirEntry e{};
  while (true) {
    auto got = d->read({&e, 1});
    if (!got.has_value() || *got == 0)
      break;
    const std::string_view name = e.name_view();
    if (e.type != platform::DirEntryType::Directory || name.empty() || e.is_dot_entry() ||
        name.size() >= kStampLen)
      continue;
    usize at = n;
    while (at > 0 && name > names[at - 1].view())
      --at;
    if (at >= names.size())
      continue;
    for (usize i = std::min(n, names.size() - 1); i > at; --i)
      names[i] = names[i - 1];
    names[at].assign(name);
    if (n < names.size())
      ++n;
  }
  return n;
}

// save-archives/<rel>
Path archive_path(std::string_view rel) noexcept {
  Path out{};
  if (rel.empty())
    out.assign(kArchivesRoot);
  else
    join(out, kArchivesRoot, rel);
  return out;
}

// The folders of a full path under save-archives/, made one by one (each fails harmlessly if it's
// there).
void make_archive_dirs(platform::IFileSystem& fs, std::string_view dir) noexcept {
  (void)fs.create_dir(platform::kSdDir);
  (void)fs.create_dir(kArchivesRoot);
  for (usize i = kArchivesRoot.size() + 1; i < dir.size(); ++i)
    if (dir[i] == '/')
      (void)fs.create_dir(sv_slice(dir, 0, i));
  (void)fs.create_dir(dir);
}

// Whether `rel` is a folder path made here: '/'-separated names, none empty, ".", ".." or
// starting '#', with nothing a name can't hold.
bool good_folder(std::string_view rel) noexcept {
  if (rel.size() >= SaveBackupFeature::kFolderLen)
    return false;
  while (!rel.empty()) {
    const usize slash = rel.find('/');
    const std::string_view part = sv_slice(rel, 0, slash);
    if (part.empty() || part == "." || part == ".." || part.front() == '#')
      return false;
    for (const char c : part)
      if (c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
          c == '|')
        return false;
    if (slash == std::string_view::npos)
      break;
    rel = sv_slice(rel, slash + 1);
    if (rel.empty())
      return false;
  }
  return true;
}

// The highest archive number in a folder (relative to save-archives/) + 1.
i32 number_after_highest(platform::IFileSystem& fs, std::string_view rel) noexcept {
  const auto dir = archive_path(rel);
  const usize n = list_dir(fs, dir.view(), g_scan);
  i32 highest = 0;
  for (const Stamp& name : std::span(g_scan).first(n))
    highest = std::max(highest, archive_number(name.view()));
  return highest + 1;
}

// A numbered archive's folder name: "#007 - <label> - DD-MM-YYYY HH-MM" (no label: "#007 -
// <date>").
Stamp archive_name(i32 number, std::string_view label) noexcept {
  Stamp out{};
  auto s = out.sink();
  s.cat('#', Pad{number, 3, '0'});
  if (!label.empty()) {
    s.cat(" - ");
    append_clean(s, label);
  }
  if (const auto cal = platform::now_calendar(); cal.has_value()) {
    s.cat(" - ", Pad{cal->day, 2, '0'}, '-', Pad{cal->month, 2, '0'}, '-', Pad{cal->year, 4, '0'},
          ' ', Pad{cal->hour, 2, '0'}, '-', Pad{cal->minute, 2, '0'});
  }
  return out;
}

// Lists `path` into the last list: its folders A to Z, then its archives, greatest name first.
usize list_folder(platform::IFileSystem& fs, std::string_view path, bool busy) noexcept {
  g_list_path.assign(path);
  g_list_count = 0;
  g_list_dirs = 0;
  if (!fs.is_mounted() || busy)
    return 0;
  const usize n = list_dir(fs, path, g_scan);
  for (usize i = n; i-- > 0;)
    if (g_scan[i].view().front() != '#')
      g_list_names[g_list_count++] = g_scan[i];
  g_list_dirs = g_list_count;
  for (usize i = 0; i < n; ++i)
    if (g_scan[i].view().front() == '#')
      g_list_names[g_list_count++] = g_scan[i];
  return g_list_count;
}

// The folder's path, as it's shown: "save-archives/a/b".
void folder_text(StringSink& out, std::string_view rel) noexcept {
  out.cat("save-archives");
  if (!rel.empty())
    out.cat('/', rel);
}

// Goes back until `page` is on screen.
void back_to(u16 page) noexcept {
  auto& ms = app::menu_system();
  while (ms.current_page() != page && ms.page_stack().size() > 1)
    ms.go_back();
}

// --- the game's side of the caption reload -------------------------------------------------------

bool live_env_valid() noexcept { return game::active_env().valid(); }

uptr live_caption_mgr() noexcept {
  const auto env = game::active_env();
  if (!env.valid() || !env.build->caption_mgr_ptr)
    return 0;
  const uptr p = env.read_ptr(env.main_base + env.build->caption_mgr_ptr);
  return p >= 0x1000u ? p : 0;
}

bool live_is_mapped(uptr addr, usize len) noexcept {
  const auto env = game::active_env();
  return env.mem != nullptr && addr >= 0x1000u &&
         env.mem->is_mapped(addr, len, platform::MemPerm::ReadWrite);
}

void live_caption_empty(uptr mgr) noexcept {
  const auto env = game::active_env();
  if (env.valid())
    (void)env.call<void(uptr)>(env.build->caption_empty, mgr);
}

void live_caption_empty_entry(uptr entry, i32 slot_in_list, bool mq) noexcept {
  const auto env = game::active_env();
  if (env.valid())
    (void)env.call<void(uptr, i32, bool)>(env.build->caption_empty_entry, entry, slot_in_list, mq);
}

void live_caption_request(uptr mgr) noexcept {
  const auto env = game::active_env();
  if (env.valid())
    (void)env.call<void(uptr)>(env.build->caption_request, mgr);
}

uptr live_find_screen(game::ReqOff game::BuildOffsets::*vt) noexcept {
  const auto env = game::active_env();
  return (env.valid() && env.build->*vt) ? game::ui_find_screen(env.build->*vt) : 0;
}

uptr live_find_load_list() noexcept { return live_find_screen(&game::BuildOffsets::vt_load_list); }

uptr live_find_confirm() noexcept {
  return live_find_screen(&game::BuildOffsets::vt_save_load_confirm);
}

void live_hide_load_rows(uptr list_obj) noexcept {
  const auto env = game::active_env();
  if (env.valid())
    (void)env.call<void(uptr)>(env.build->load_list_hide_rows, list_obj);
}

bool live_refresh_load_list() noexcept {
  const auto env = game::active_env();
  if (!env.valid() || !env.build->vt_load_list)
    return false;
  return game::ui_refresh_now(env.build->vt_load_list);
}

u32 live_menu_screen() noexcept { return g_menu_screen.load(std::memory_order_acquire); }
bool live_copy_busy() noexcept { return g_busy.load(std::memory_order_acquire) != 0; }

void live_notice(std::string_view msg) noexcept { render::post_notice(msg); }

}  // namespace

constinit const CaptionReloadOps kLiveCaptionOps = {
    .has_caption_mgr = live_env_valid,
    .has_empty_entry = live_env_valid,
    .has_load_list = live_env_valid,
    .caption_mgr = live_caption_mgr,
    .is_mapped = live_is_mapped,
    .caption_empty = live_caption_empty,
    .caption_empty_entry = live_caption_empty_entry,
    .caption_request = live_caption_request,
    .find_load_list = live_find_load_list,
    .find_confirm = live_find_confirm,
    .hide_load_rows = live_hide_load_rows,
    .refresh_load_list = live_refresh_load_list,
    .menu_screen = live_menu_screen,
    .copy_busy = live_copy_busy,
    .notice = live_notice,
    .log = platform::log_printf,
};

// --- CaptionReloader ----------------------------------------------------------------------------

void CaptionReloader::reset() noexcept {
  step_ = Step::Idle;
  frames_ = hidden_frames_ = 0;
  changed_known_ = false;
  changed_slots_ = 0;
  in_place_ = false;
  hold_input_ = false;
}

void CaptionReloader::request(bool changed_known, u32 changed_slots) noexcept {
  changed_known_ = changed_known;
  changed_slots_ = static_cast<u16>(changed_slots);
  if (!ops_->has_caption_mgr())
    return;
  step_ = Step::Waiting;
  frames_ = 0;
}

void CaptionReloader::force_reading_frames_for_test(u32 frames) noexcept {
  step_ = Step::Reading;
  frames_ = frames;
}

void CaptionReloader::stop(const char* how) noexcept {
  ops_->log("save restore: the game's Load list %s (%u frames)", how, frames_);
  step_ = Step::Idle;
  in_place_ = false;
  hold_input_ = false;
}

i32 CaptionReloader::list_entries(const u8* m, int l, i32 max_n,
                                  const u8* const*& entries) const noexcept {
  const i32 n = load_le<i32>(m + (l ? caption_abi::kCapListN1 : caption_abi::kCapListN0));
  const uptr list = load_le<uptr>(m + (l ? caption_abi::kCapList1 : caption_abi::kCapList0));
  entries = reinterpret_cast<const u8* const*>(list);
  if (n < 0 || n > max_n || (n && !ops_->is_mapped(list, static_cast<usize>(n) * 8u)))
    return -1;
  return n;
}

// What the game's WaitCaptionMgrStable waits for: empty, or loaded with every entry done.
bool CaptionReloader::captions_settled(const u8* m) const noexcept {
  const u8 state = m[caption_abi::kCapState];
  if (state == 0)
    return true;
  if (state != caption_abi::kCapLoaded)
    return false;
  for (int l = 0; l < 2; ++l) {
    const u8* const* entries = nullptr;
    const i32 n = list_entries(m, l, 16, entries);
    if (n < 0)
      return false;
    for (i32 i = 0; i < n; ++i) {
      const uptr e = reinterpret_cast<uptr>(entries[i]);
      if (!e || !ops_->is_mapped(e, 4) || entries[i][0] != caption_abi::kCapEntryDone)
        return false;
    }
  }
  return true;
}

// One of the game's screens that show the captions (or save) is up.
bool CaptionReloader::captions_shown() const noexcept {
  const u32 screen = ops_->menu_screen();
  return screen == menu_screen::kLoad || screen == menu_screen::kSave ||
         screen == menu_screen::kLoading || screen == menu_screen::kGameOver;
}

// The pause screen's Load list, open and refreshable in place (not under "Load this save?"), or 0.
uptr CaptionReloader::open_load_list() const noexcept {
  if (!ops_->has_load_list())
    return 0;
  const uptr screen = ops_->find_load_list();
  if (!screen || ops_->find_confirm())
    return 0;
  if (!ops_->is_mapped(screen + caption_abi::kLoadListList, 8))
    return 0;
  return load_le<uptr>(reinterpret_cast<const u8*>(screen + caption_abi::kLoadListList)) ? screen
                                                                                         : 0;
}

void CaptionReloader::start_timing() noexcept {
  frames_ = 0;
  for (auto& at : entry_done_at_)
    at = -1;
  sorting_at_ = loaded_at_ = -1;
}

void CaptionReloader::time_reading(const u8* m) noexcept {
  usize k = 0;
  for (int l = 0; l < 2; ++l) {
    const u8* const* entries = nullptr;
    const i32 n = list_entries(m, l, 6, entries);
    if (n < 0)
      continue;
    for (i32 i = 0; i < n && k < kTimedEntries; ++i, ++k) {
      const uptr e = reinterpret_cast<uptr>(entries[i]);
      if (entry_done_at_[k] < 0 && e && ops_->is_mapped(e, 4) &&
          entries[i][0] == caption_abi::kCapEntryDone)
        entry_done_at_[k] = static_cast<i16>(frames_);
    }
  }
  if (sorting_at_ < 0 && m[caption_abi::kCapState] == 2)
    sorting_at_ = static_cast<i16>(frames_);
  if (loaded_at_ < 0 && m[caption_abi::kCapState] == caption_abi::kCapLoaded)
    loaded_at_ = static_cast<i16>(frames_);
}

void CaptionReloader::log_timing() const noexcept {
  FixedString<160> line(
      "save restore: timing (frames, 0 extra updates a frame): slots done at");  // not menu text
  for (const i16 at : entry_done_at_)
    line.cat(' ', static_cast<i32>(at));
  ops_->log("%s; sorting at %d, loaded at %d", line.c_str(), sorting_at_, loaded_at_);
}

// Only the changed slots' entries emptied, and the CaptionMgr set reading (its state 1 reads what
// isn't done); false (nothing changed) if that can't be done: the whole list then.
bool CaptionReloader::start_partial(u8* m) noexcept {
  if (!changed_known_ || !ops_->has_empty_entry() ||
      m[caption_abi::kCapState] != caption_abi::kCapLoaded)
    return false;
  std::array<uptr, kCaptionSlots> entry{};
  for (u32 slot = 0; slot < kCaptionSlots; ++slot) {
    if (!(changed_slots_ & (1u << slot)))
      continue;
    // The list's entry for that slot: by the slot it holds (+0x04), as the lists are sorted once
    // read.
    const int list = slot >= kCaptionSlots / 2;
    const i32 index = static_cast<i32>(slot % (kCaptionSlots / 2));
    const u8* const* entries = nullptr;
    const i32 n = list_entries(m, list, static_cast<i32>(kCaptionSlots / 2), entries);
    if (n < 0)
      return false;
    for (i32 i = 0; i < n && !entry[slot]; ++i) {
      const uptr e = reinterpret_cast<uptr>(entries[i]);
      if (e && ops_->is_mapped(e, caption_abi::kCapEntrySize) &&
          load_le<i32>(entries[i] + caption_abi::kCapEntrySlot) == index)
        entry[slot] = e;
    }
    if (!entry[slot])
      return false;  // (checked for all before any is emptied)
  }
  int read = 0;
  for (u32 slot = 0; slot < kCaptionSlots; ++slot) {
    if (!entry[slot])
      continue;
    ops_->caption_empty_entry(entry[slot], static_cast<i32>(slot % (kCaptionSlots / 2)),
                              slot >= kCaptionSlots / 2);
    ++read;
  }
  m[caption_abi::kCapExists] = 0;                  // set again as the entries are gone through
  store_le<i32>(m + caption_abi::kCapLatest, -1);  // the newest restored save is the latest
  m[caption_abi::kCapRequest] |= 1u;               // as a request leaves it (state 2 clears it)
  m[caption_abi::kCapState] = 1;                   // reading
  step_ = Step::Reading;
  start_timing();
  ops_->log("save restore: the game's Load list: %d changed slot(s) being read again (mask %03x)",
            read, static_cast<unsigned>(changed_slots_));
  return true;
}

// The captions emptied, the game's request to read them next.
void CaptionReloader::start_reading(u8* m) noexcept {
  if (start_partial(m))
    return;
  // The 1.0.0 empty routine also clears the list's Master Quest selector: kept, as 1.1.1 does.
  const u8 mq_mode = m[caption_abi::kCapMqMode];
  ops_->caption_empty(reinterpret_cast<uptr>(m));  // every entry emptied: state 0, for the request
  m[caption_abi::kCapMqMode] = mq_mode;
  store_le<i32>(m + caption_abi::kCapLatest, -1);  // the newest restored save is the latest
  step_ = Step::Asking;
  start_timing();
}

void CaptionReloader::tick() noexcept {
  if (step_ == Step::Idle)
    return;
  ++frames_;
  const uptr mgr = ops_->caption_mgr();
  if (!mgr || !ops_->is_mapped(mgr, caption_abi::kCapSize)) {
    stop("wasn't reloaded: its CaptionMgr wasn't found");  // not menu text
    ops_->notice("restart the game to see the restored save in its Load screen");
    return;
  }
  auto* m = reinterpret_cast<u8*>(mgr);
  if (frames_ > caption_abi::kReloadGiveUpFrames) {
    ops_->log("save restore: CaptionMgr state %u, request %u",
              static_cast<unsigned>(m[caption_abi::kCapState]),
              static_cast<unsigned>(m[caption_abi::kCapRequest]));
    stop("didn't reload in time");  // not menu text
    ops_->notice("restart the game to see the restored save in its Load screen");
    return;
  }
  if (step_ == Step::Waiting) {
    // waiting doesn't count towards giving up, unless it holds the game's controller (asked again
    // while the open list was being read): that hold ends in time even if the list never comes back
    if (!hold_input_)
      frames_ = 0;
    if (ops_->copy_busy() || !captions_settled(m))
      return;
    if (changed_known_ && !changed_slots_ && m[caption_abi::kCapState] == caption_abi::kCapLoaded) {
      stop("needn't be read again: no slot's caption changed");  // not menu text
      return;
    }
    if (captions_shown()) {
      const uptr screen = ops_->menu_screen() == menu_screen::kLoad ? open_load_list() : 0;
      if (!screen)
        return;  // the Save list, a save, game over, "Load this save?": once it's gone
      ops_->hide_load_rows(
          load_le<uptr>(reinterpret_cast<const u8*>(screen + caption_abi::kLoadListList)));
      hold_input_ = true;
      in_place_ = true;
      hidden_frames_ = 0;
      step_ = Step::Hiding;
      ops_->log("save restore: the open Load list's rows hidden, to read it again");
      return;
    }
    start_reading(m);
  }
  if (step_ == Step::Hiding) {
    if (++hidden_frames_ < caption_abi::kHideFrames)
      return;
    start_reading(m);
  }
  if (step_ == Step::Asking) {  // until the game's own request takes (its save reader free)
    ops_->caption_request(mgr);
    if (!(m[caption_abi::kCapRequest] & 1u))
      return;
    ops_->log("save restore: the game's Load list is being read again");
    step_ = Step::Reading;
    return;
  }
  time_reading(m);
  if (m[caption_abi::kCapState] == caption_abi::kCapLoaded && captions_settled(m)) {
    log_timing();
    if (in_place_) {  // its rows back, bound to the new captions (if it's still open)
      const bool refreshed = open_load_list() && ops_->refresh_load_list();
      ops_->log("save restore: the open Load list %s", refreshed ? "refreshed" : "had closed");
    }
    stop("is up to date");  // not menu text
    ops_->notice("the game's Load list now shows the restored save");
  }
}

constinit SaveBackupFeature g_savebackup{};

namespace {

void on_save_commit(const char* mount) noexcept {
  g_savebackup.on_commit(platform::sd_fs(), mount);
}

// The named archives' buttons, one row of icons, each said in the hint: up a folder, new folder,
// archive now, save new archives here, delete this folder (up and delete not at the top). Picked
// with left/right, pressed with select.
enum FolderButton : u8 { kFolderUp, kFolderNew, kFolderArchive, kFolderHere, kFolderDelete };
constexpr usize kFolderButtons = 5;
constexpr std::array<std::string_view, kFolderButtons> kFolderButtonHints = {{
    "up a folder: to the one this is in",
    "new folder: L names a folder, made in this one",
    "archive now: L names it, then copies the save into this folder (its next number)",
    "save new archives here: L, and archive now and numbered hard saves put them in this folder",
    "delete this folder: asks first, then deletes it and every archive and folder in it",
}};
constexpr std::string_view kHereNowHint = "save new archives here: they go here now";
constexpr std::array<char, kFolderButtons> kFolderIcons = {{
    static_cast<char>(render::gfx_icon::kFolderUp),
    static_cast<char>(render::gfx_icon::kFolderAdd),
    static_cast<char>(render::gfx_icon::kSaveAdd),
    static_cast<char>(render::gfx_icon::kSave),
    static_cast<char>(render::gfx_icon::kFolderRemove),
}};
constexpr char kWideRest = '\x03';  // the second cell of a two-cell icon
constexpr usize kDeleteNoItem = 4;  // the delete page's: three lines of warning, a blank, then no

constinit FixedVec<FolderButton, kFolderButtons> g_folder_buttons{};
constinit std::array<std::string_view, kFolderButtons> g_folder_hints{};
constinit FixedString<160> g_path_text{};
constinit std::array<FixedString<160>, 3> g_delete_text{};

// New archives go to the folder looked at.
bool archives_go_here() noexcept { return g_savebackup.archive_folder() == g_browsing.view(); }

std::string_view folder_button_hint(usize part) noexcept {
  const FolderButton b = g_folder_buttons[part < g_folder_buttons.size() ? part : 0];
  return b == kFolderHere && archives_go_here() ? kHereNowHint : kFolderButtonHints[b];
}

}  // namespace

const char* SaveBackupFeature::on_module_init(uptr main_base) noexcept {
  g_commit = sdk_commit;
  hook_error_ = game::hook_game_save_commits(main_base, on_save_commit);
  return hook_error_;
}

void SaveBackupFeature::set_commit_for_test(u32 (*commit)(const char* mount) noexcept) noexcept {
  g_commit = commit;
  hook_error_ = nullptr;
}

void SaveBackupFeature::on_input(platform::InputArbitrator& arb) noexcept {
  arb.hold_game = reloader_.holding_input();  // let go once the Load list has been read again
}

std::string_view SaveBackupFeature::location_name() const noexcept {
  for (const Location& l : kLocations)
    if (g_location_key.view() == l.key)
      return l.name;
  return g_location_key.view();
}

// --- copying ------------------------------------------------------------------------------------

// Copies the mount to a new folder: `folder` in `dir_path` (made if need be), or (none) a dated one
// in save-backups/ (" - <location>" after the date when backup_location), then (trim) deletes the
// oldest backups past kSaveBackupsKept. The caller holds busy. False: it failed (the error is in
// g_last_error).
bool SaveBackupFeature::make_backup(platform::IFileSystem& fs, std::string_view mount, Kind kind,
                                    u32 screen, std::string_view dir_path,
                                    std::string_view folder, bool trim,
                                    std::string_view location) noexcept {
  last_kind_ = kind;
  last_screen_ = screen;
  const u64 start = platform::monotonic_ms();
  Stamp stamp("undated");  // not menu text
  if (!folder.empty()) {
    stamp.assign(folder);
  } else {
    if (const auto cal = platform::now_calendar(); cal.has_value()) {
      stamp.clear();
      stamp.cat(Pad{cal->year, 4, '0'}, '-', Pad{cal->month, 2, '0'}, '-', Pad{cal->day, 2, '0'},
                '_', Pad{cal->hour, 2, '0'}, '-', Pad{cal->minute, 2, '0'}, '-',
                Pad{cal->second, 2, '0'});
    }
    if (backup_location && !location.empty()) {
      FixedString<64> suffix(" - ");
      auto s = suffix.sink();
      append_clean(s, location);
      stamp.cat(suffix.view());
    }
  }
  const std::string_view dir = folder.empty() ? kBackupsRoot : dir_path;
  FixedString<40> root(mount);
  root.cat(":/");
  (void)fs.create_dir(platform::kSdDir);
  if (!folder.empty())
    make_archive_dirs(fs, dir);
  else
    (void)fs.create_dir(dir);
  Path to{};
  join(to, dir, stamp.view());
  // Two saves in one second (an autosave, then the save screen's), or an archive of the same
  // number and name in the same minute: the later one replaces it.
  if (fs.can_delete_tree())
    (void)fs.delete_tree(to.view());
  g_error.clear();
  g_files_copied = 0;
  g_bytes_copied = 0;
  g_commit_mount.clear();
  g_skip_options = false;
  // one already there (not deleted) fails too, with nn::fs's "path already exists": the copy isn't
  // mixed into it. Asked of the folder itself: last_result() is shared with every thread's SD calls.
  constexpr u32 kPathAlreadyExists = 0x402;
  if (fs.open_scoped_dir(to.view(), platform::OpenDirMode::All).has_value())
    fail_code("couldn't make", to.view(), kPathAlreadyExists);  // not menu text
  else if (auto made = fs.create_dir(to.view()); !made.has_value())
    fail_code("couldn't make", to.view(), fs.last_result());  // not menu text
  else
    copy_tree(fs, root.view(), to.view(), 0);
  if (trim)
    trim_backups(fs, kSaveBackupsKept);

  g_last_mount.assign(mount);
  g_last_stamp = stamp;
  g_last_error = g_error;
  last_files_ = g_files_copied;
  last_bytes_ = g_bytes_copied;
  last_ms_ = platform::monotonic_ms() - start;
  g_reports.fetch_add(1, std::memory_order_release);
  return g_error.empty();
}

void SaveBackupFeature::on_commit(platform::IFileSystem& fs, const char* mount) noexcept {
  const std::string_view m = mount ? std::string_view(mount) : std::string_view{};
  if (mount && m.size() <= g_save_mount.capacity() && m != g_save_mount.view())
    g_save_mount.assign(m);  // in practice always "save": set once, if at all
  if (!auto_backup || !fs.is_mounted() || !mount || m.size() >= g_last_mount.capacity())
    return;
  const u32 screen = g_menu_screen.load(std::memory_order_acquire);
  const Kind kind = screen == menu_screen::kNone || screen == menu_screen::kLoading ? Kind::Auto
                    : screen == menu_screen::kOption                                ? Kind::Options
                                                                                    : Kind::Hard;
  const bool wanted = kind == Kind::Auto   ? backup_kinds != 1
                      : kind == Kind::Hard ? backup_kinds != 0
                                           : false;
  if (!wanted) {
    last_skip_kind_ = kind;
    last_skip_screen_ = screen;
    g_skips.fetch_add(1, std::memory_order_release);
    return;
  }
  if (!take_busy())
    return;  // another thread's commit is being copied: that copy is as new
  back_up(fs, m, kind, screen);
  drop_busy();
}

// A save the game committed (busy held): a dated backup, or a hard save as the next numbered
// archive where archive now puts them, as soon as that number's known (on_frame looks for it). A
// hard save commits twice, about a quarter of a second apart: a backup of the same kind that soon
// after the last replaces it, so each save is one folder (a numbered one keeps its number).
void SaveBackupFeature::back_up(platform::IFileSystem& fs, std::string_view mount, Kind kind,
                                u32 screen) noexcept {
  const u64 now = platform::monotonic_ms();
  const bool same_save =
      kind == last_auto_kind_ && last_auto_any_ && now - last_auto_ms_ < kSameSaveMs;
  bool numbered = kind == Kind::Hard && hard_numbered;
  i32 number = 0;
  Stamp name{};
  Path dir{};
  if (numbered) {
    number = same_save && last_auto_number_
                 ? last_auto_number_
                 : std::atomic_ref<i32>(next_number_).load(std::memory_order_acquire);
    numbered = number > 0;
  }
  if (numbered) {
    name = archive_name(number, location_name());
    dir = archive_path(archive_folder_.view());
  }
  const bool made =
      numbered ? make_backup(fs, mount, kind, screen, dir.view(), name.view(), false, {})
               : make_backup(fs, mount, kind, screen, {}, {}, true, location_name());
  if (made) {
    Path path{};
    join(path, numbered ? dir.view() : kBackupsRoot, g_last_stamp.view());
    if (same_save && fs.can_delete_tree() && g_last_auto.view() != path.view())
      (void)fs.delete_tree(g_last_auto.view());  // the same save's first commit
    if (numbered && !(same_save && last_auto_number_ == number))
      std::atomic_ref<i32>(next_number_).store(number + 1, std::memory_order_release);
    g_last_auto = path;
    last_auto_any_ = true;
    last_auto_ms_ = now;
    last_auto_kind_ = kind;
    last_auto_number_ = numbered ? number : 0;
    last_numbered_ = numbered;
  }
}

bool SaveBackupFeature::mirror_now(platform::IFileSystem& fs, std::string_view mount,
                                   std::string_view location_label) noexcept {
  if (!take_busy())
    return false;
  const bool ok = make_backup(fs, mount, Kind::Auto, g_menu_screen.load(std::memory_order_acquire),
                              {}, {}, true, location_label);
  drop_busy();
  return ok;
}

void SaveBackupFeature::report_frame() noexcept {
  const u32 skipped = g_skips.load(std::memory_order_acquire);
  if (skipped != skips_reported_) {
    skips_reported_ = skipped;
    platform::log_printf("save backup: skipped a commit (%s, menu screen %08x)",
                         kKindNames[std::to_underlying(last_skip_kind_)], last_skip_screen_);
  }
  const bool busy = g_busy.load(std::memory_order_acquire) != 0;
  if (!busy) {
    if (auto gd = game::active_gamedata(); gd.has_value())
      if (auto key = gd->get_str(kSaveLocationHash); key.has_value())
        g_location_key.assign(key->view());
  }
  const u32 now = g_reports.load(std::memory_order_acquire);
  if (now == reported_ || busy)
    return;
  reported_ = now;
  const char* kind = kKindNames[std::to_underlying(last_kind_)];
  if (!g_last_error.empty()) {
    platform::log_printf("save backup %s (%s, menu screen %08x) from %s: %d files, then %s",
                         g_last_stamp.c_str(), kind, last_screen_, g_last_mount.c_str(),
                         last_files_, g_last_error.c_str());
    render::post_notice("save backup failed (see the log)");
  } else {
    platform::log_printf("save backup %s (%s, menu screen %08x) from %s: %d files, %lld bytes, "
                         "%u ms",
                         g_last_stamp.c_str(), kind, last_screen_, g_last_mount.c_str(),
                         last_files_, static_cast<long long>(last_bytes_),
                         static_cast<unsigned>(last_ms_));
    render::post_notice(last_kind_ == Kind::Manual || (last_kind_ == Kind::Hard && last_numbered_)
                            ? "save archived"
                            : "save backed up");
  }
}

void SaveBackupFeature::on_frame(bool /*menu_open*/) noexcept {
  // Also when off: archive now and restore tell the kinds apart the same way.
  if (auto gd = game::active_gamedata(); gd.has_value())
    if (auto screen = gd->get_enum(kMenuScreenHash); screen.has_value())
      g_menu_screen.store(*screen, std::memory_order_release);
  reloader_.tick();
  // The next number for a hard save's archive, found on this thread before a save needs it (a save
  // may come on another; looking needs the folder's list).
  if (auto_backup && hard_numbered && !std::atomic_ref<i32>(next_number_).load())
    (void)next_number(platform::sd_fs());
  report_frame();
}

void SaveBackupFeature::format_status(StringSink& out) const noexcept {
  if (hook_error_)
    app::trf(out, "unavailable: %s", hook_error_);  // hook_error_: not menu text
  else if (!platform::sd_fs().is_mounted())
    out.cat(app::tr("no SD card access"));
  else if (!reported_)
    out.cat(app::tr("no backup yet this session"));
  else if (!g_last_error.empty())
    app::trf(out, "last: %s failed (see the log)", g_last_stamp.c_str());
  else
    app::trf(out, "last: %s (%s)", g_last_stamp.c_str(),
             FixedString<16>(app::tr(kKindNames[std::to_underlying(last_kind_)])).c_str());
}

// --- from the menu: archive now, the archives' folders, restore ----------------------------------
// Named archives live in save-archives/ and in folders made in it (any depth, kFolderLen for the
// path). Paths here are relative to save-archives/, "" for it.

// Why the menu can't archive or restore now, or nullptr.
const char* SaveBackupFeature::unavailable(platform::IFileSystem& fs) const noexcept {
  if (hook_error_)
    return "save backups are unavailable (see the log)";
  if (!fs.is_mounted())
    return "no SD card access";
  if ((g_commit == sdk_commit && !game::sdk_commit_save_data_found()) || !fs.can_delete_tree())
    return "the game's save functions weren't found";
  return nullptr;
}

i32 SaveBackupFeature::next_number(platform::IFileSystem& fs) noexcept {
  std::atomic_ref<i32> next(next_number_);
  if (!next.load(std::memory_order_acquire) && fs.is_mounted() &&
      !g_busy.load(std::memory_order_acquire))
    next.store(number_after_highest(fs, archive_folder_.view()), std::memory_order_release);
  const i32 n = next.load(std::memory_order_acquire);
  return n ? n : 1;
}

void SaveBackupFeature::set_next_number(i32 number) noexcept {
  std::atomic_ref<i32>(next_number_)
      .store(std::clamp(number, 1, kNumberMax), std::memory_order_release);
}

void SaveBackupFeature::set_archive_folder(std::string_view rel) noexcept {
  archive_folder_.assign(good_folder(rel) ? rel : std::string_view{});
  std::atomic_ref<i32>(next_number_).store(0, std::memory_order_release);  // looked for again there
}

// Archive now into folder `rel`: where new archives go (its next number, then up one), or another
// (numbered from its own highest).
bool SaveBackupFeature::archive_into(platform::IFileSystem& fs, std::string_view rel,
                                     std::string_view name, std::string_view mount) noexcept {
  if (const char* why = unavailable(fs)) {
    render::post_notice(why);
    return false;
  }
  // "#007 - Temple of Time - 18-11-2026 21-30": the name, or (none typed) the location.
  const bool usual = rel == archive_folder_.view();
  const i32 number = usual ? next_number(fs) : number_after_highest(fs, rel);
  const auto typed = clean_name(name);
  const Stamp folder = archive_name(number, typed.empty() ? location_name() : typed.view());
  const auto dir = archive_path(rel);
  if (!take_busy()) {
    render::post_notice("the game is saving: try again");
    return false;
  }
  const bool ok = make_backup(fs, mount, Kind::Manual,
                              g_menu_screen.load(std::memory_order_acquire), dir.view(),
                              folder.view(), false, {});
  if (ok && usual)
    set_next_number(number + 1);
  drop_busy();  // on_frame reports it
  return ok;
}

bool SaveBackupFeature::archive_now(platform::IFileSystem& fs, std::string_view custom_name,
                                    std::string_view mount) noexcept {
  return archive_into(fs, archive_folder_.view(), custom_name, mount);
}

usize SaveBackupFeature::list_named() noexcept {
  const auto path = archive_path(g_browsing.view());
  return list_folder(platform::sd_fs(), path.view(), g_busy.load(std::memory_order_acquire) != 0);
}

usize SaveBackupFeature::list_automatic() noexcept {
  list_folder(platform::sd_fs(), kBackupsRoot, g_busy.load(std::memory_order_acquire) != 0);
  g_list_dirs = 0;  // every folder there is a backup
  return g_list_count;
}

bool SaveBackupFeature::browse_into(usize i) noexcept {
  if (i >= g_list_dirs)
    return false;
  FixedString<kFolderLen * 2> next{};
  if (!g_browsing.empty())
    next.cat(g_browsing.view(), '/');
  next.cat(g_list_names[i].view());
  if (next.size() >= kFolderLen || !good_folder(next.view())) {
    render::post_notice("that folder is too deep to open here");
    return false;
  }
  g_browsing.assign(next.view());
  return true;
}

void SaveBackupFeature::browse_up() noexcept {
  const std::string_view b = g_browsing.view();
  const usize slash = b.rfind('/');
  const FixedString<kFolderLen> up(slash == std::string_view::npos ? std::string_view{}
                                                                   : sv_slice(b, 0, slash));
  g_browsing = up;
}

void SaveBackupFeature::archive_here() noexcept {
  set_archive_folder(g_browsing.view());
  render::post_noticef("new archives go to: save-archives/%s", archive_folder_.c_str());
}

bool SaveBackupFeature::make_folder(std::string_view typed) noexcept {
  const char* why = unavailable(platform::sd_fs());
  const auto name = clean_name(typed);
  if (!why && name.empty())
    why = "no name: no folder made";
  FixedString<kFolderLen + kNameMax + 2> rel{};
  if (!g_browsing.empty())
    rel.cat(g_browsing.view(), '/');
  rel.cat(name.view());
  if (!why && !good_folder(rel.view()))  // (good_folder: shorter than kFolderLen)
    why = "that folder name can't be used here";
  if (why) {
    render::post_notice(why);
    return false;
  }
  auto& fs = platform::sd_fs();
  const auto path = archive_path(rel.view());
  make_archive_dirs(fs, path.view());
  if (!fs.open_scoped_dir(path.view(), platform::OpenDirMode::All).has_value()) {
    platform::log_printf("save archive: couldn't make the folder %s", path.c_str());
    render::post_notice("folder not made (see the log)");
    return false;
  }
  platform::log_printf("save archive: made the folder %s", path.c_str());
  render::post_noticef("folder made: %s", name.c_str());
  return true;
}

bool SaveBackupFeature::delete_folder() noexcept {
  const char* why = unavailable(platform::sd_fs());
  if (!why && g_browsing.empty())
    why = "the top folder can't be deleted";
  if (why) {
    render::post_notice(why);
    return false;
  }
  if (!take_busy()) {
    render::post_notice("the game is saving: try again");
    return false;
  }
  auto& fs = platform::sd_fs();
  const auto path = archive_path(g_browsing.view());
  const auto r = fs.delete_tree(path.view());
  drop_busy();
  if (!r.has_value()) {
    platform::log_printf("save archive: couldn't delete the folder %s (0x%x)", path.c_str(), fs.last_result());
    render::post_notice("folder not deleted (see the log)");
    return false;
  }
  platform::log_printf("save archive: deleted the folder %s", path.c_str());
  // New archives were going there, or into a folder in it: to the top instead.
  const std::string_view to = archive_folder_.view();
  const std::string_view b = g_browsing.view();
  if (to.starts_with(b) && (to.size() == b.size() || to[b.size()] == '/')) {
    set_archive_folder("");
  }
  browse_up();
  render::post_notice("folder deleted");
  return true;
}

bool SaveBackupFeature::restore(usize i) noexcept {
  const char* why = unavailable(platform::sd_fs());
  if (!why && (i < g_list_dirs || i >= g_list_count))
    why = "that archive is gone";
  if (why) {
    render::post_notice(why);
    return false;
  }
  if (!take_busy()) {
    render::post_notice("the game is saving: try again");
    return false;
  }
  // (the safety archive below may change the list)
  const Stamp name = g_list_names[i];
  Path from{};
  join(from, g_list_path.view(), name.view());
  auto& fs = platform::sd_fs();
  if (!fs.open_scoped_dir(from.view(), platform::OpenDirMode::All).has_value()) {
    drop_busy();
    render::post_notice("that archive is gone");
    return false;
  }
  return restore_locked(fs, from.view(), name.view(), g_save_mount.view());
}

bool SaveBackupFeature::restore_from(platform::IFileSystem& fs, std::string_view src_dir,
                                     std::string_view mount) noexcept {
  if (!take_busy())
    return false;
  return restore_locked(fs, src_dir, src_dir, mount);
}

// The restore, with busy held (dropped here): what the mount holds archived first, so a restore can
// always be undone; then every file of `from` but the top-level options copied into the mount,
// each committed; then the game's Load list read again.
bool SaveBackupFeature::restore_locked(platform::IFileSystem& fs, std::string_view from,
                                       std::string_view name, std::string_view mount) noexcept {
  // Not trimmed here: the oldest archive may be the one being restored (the next backup trims).
  // Reported below rather than by on_frame, so its notice doesn't replace the restore's.
  const bool archived = make_backup(fs, mount, Kind::Restore,
                                    g_menu_screen.load(std::memory_order_acquire), {}, {}, false,
                                    location_name());
  reported_ = g_reports.load(std::memory_order_acquire);
  if (!archived) {
    drop_busy();
    platform::log_printf("save restore of %.*s: not done, the archive of the save before it "
                         "failed: %s",
                         static_cast<int>(name.size()), name.data(), g_last_error.c_str());
    render::post_notice("save not restored (see the log)");
    return false;
  }
  // Which slots' captions change: the archive's against the copy just made of what the mount held.
  Path before{};
  join(before, kBackupsRoot, g_last_stamp.view());
  u32 changed = 0;
  for (u32 slot = 0; slot < kCaptionSlots; ++slot) {
    FixedString<32> file("slot_");  // not menu text
    file.cat(Pad{slot, 2, '0'}, "/caption.sav");  // not menu text
    Path a{};
    Path b{};
    join(a, from, file.view());
    join(b, before.view(), file.view());
    if (!same_file(fs, a.view(), b.view()))
      changed |= 1u << slot;
  }
  FixedString<40> to(mount);
  to.cat(":/");
  const u64 start = platform::monotonic_ms();
  g_error.clear();
  g_files_copied = 0;
  g_bytes_copied = 0;
  g_commit_mount.assign(mount);
  g_skip_options = true;
  copy_tree(fs, from, to.view(), 0);
  g_commit_mount.clear();
  g_skip_options = false;
  const auto ms = static_cast<unsigned>(platform::monotonic_ms() - start);
  const bool ok = g_error.empty() && g_files_copied > 0;
  if (ok)
    platform::log_printf("save restore: %.*s into %s: %d files, %lld bytes, %u ms (the save before "
                         "it archived as %s)",
                         static_cast<int>(name.size()), name.data(), to.c_str(), g_files_copied,
                         static_cast<long long>(g_bytes_copied), ms, g_last_stamp.c_str());
  else
    platform::log_printf("save restore: %.*s into %s: %d files, then %s (the save before it is "
                         "archived as %s)",
                         static_cast<int>(name.size()), name.data(), to.c_str(), g_files_copied,
                         g_error.empty() ? "nothing to copy" : g_error.c_str(),
                         g_last_stamp.c_str());
  const i32 files = g_files_copied;
  drop_busy();
  if (files > 0)
    reloader_.request(ok, changed);  // what was written, even after a failure partway (then all)
  const auto& ops = reloader_.ops();
  const u32 screen = ops.menu_screen();
  const bool shown = screen == menu_screen::kLoad || screen == menu_screen::kSave ||
                     screen == menu_screen::kLoading || screen == menu_screen::kGameOver;
  if (!ok)
    render::post_notice("save restore failed (see the log)");
  else if (ops.has_caption_mgr() && shown &&
           !(screen == menu_screen::kLoad && ops.has_load_list()))
    render::post_notice("save restored: the game's Load list shows it once this screen has closed");
  else if (ops.has_caption_mgr())
    render::post_notice("save restored: load it from the game's Load screen");
  else  // no CaptionMgr for this version: the game reads the captions at start-up
    render::post_notice("save restored: restart the game to see it in its Load screen");
  return ok;
}

bool SaveBackupFeature::delete_archive(usize i) noexcept {
  const char* why = unavailable(platform::sd_fs());
  if (!why && (i < g_list_dirs || i >= g_list_count))
    why = "that archive is gone";
  if (why) {
    render::post_notice(why);
    return false;
  }
  if (!take_busy()) {
    render::post_notice("the game is saving: try again");
    return false;
  }
  Path path{};
  join(path, g_list_path.view(), g_list_names[i].view());
  auto& fs = platform::sd_fs();
  const auto r = fs.delete_tree(path.view());
  drop_busy();
  if (!r.has_value()) {
    platform::log_printf("save archive: couldn't delete %s (0x%x)", path.c_str(), fs.last_result());
    render::post_notice("archive not deleted (see the log)");
    return false;
  }
  platform::log_printf("save archive: deleted %s", path.c_str());
  render::post_notice("archive deleted");
  return true;
}

// --- the menu -----------------------------------------------------------------------------------

void SaveBackupFeature::folder_button(i32 part) noexcept {
  const usize p = static_cast<usize>(part) < g_folder_buttons.size() ? static_cast<usize>(part) : 0;
  switch (part >= 0 && static_cast<usize>(part) < g_folder_buttons.size() ? g_folder_buttons[p]
                                                                     : kFolderNew) {
    case kFolderUp:
      browse_up();
      fill_named();
      break;
    case kFolderArchive:
      app::ui::open_text_input("archive name", location_name(), kNameMax,
                               app::core_settings().system_keyboard, [this]() noexcept {
                                 (void)archive_into(platform::sd_fs(), g_browsing.view(),
                                                    app::ui::osk().text(), g_save_mount.view());
                                 fill_named();  // the new archive in the list
                               });
      break;
    case kFolderHere:
      archive_here();
      if (auto* pg = app::menu_system().page(named_page_); pg && pg->items.size() > 1)
        pg->items[1].hint = folder_button_hint(static_cast<usize>(folder_part_));
      break;
    case kFolderDelete: {
      // A page of its own: the warning, then no / yes, no first (back: no).
      const usize archives = named_count_ - named_folders_;
      for (auto& line : g_delete_text)
        line.clear();
      {
        FixedString<kFolderLen + 16> where;
        auto ws = where.sink();
        folder_text(ws, g_browsing.view());
        auto s = g_delete_text[0].sink();
        app::trf(s, "delete %s", where.c_str());
      }
      {
        auto s = g_delete_text[1].sink();
        app::trf(s, "and everything in it: %d archive%s, %d folder%s (with what they hold)",
                 static_cast<int>(archives), archives == 1 ? "" : "s", static_cast<int>(named_folders_),
                 named_folders_ == 1 ? "" : "s");
      }
      g_delete_text[2].assign(app::tr("this can't be undone"));
      auto& ms = app::menu_system();
      ms.rebuild_page(delete_page_, [this](app::MenuBuilder& d) noexcept {
        d.label(g_delete_text[0].view(), true)
            .label(g_delete_text[1].view(), true)
            .label(g_delete_text[2].view(), true)
            .blank()
            .action("no, keep it",
                    []() noexcept {
                      render::post_notice("folder kept");
                      app::menu_system().go_back();
                    })
            .hint("L: back to the folder, nothing deleted")
            .log_label("")
            .action("yes, delete it",
                    [this]() noexcept {
                      (void)delete_folder();  // then up a folder, or (failed) still on it
                      fill_named();
                      if (auto* pg = app::menu_system().page(named_page_))
                        pg->cursor = 0;
                      app::menu_system().go_back();
                    })
            .hint("L: delete the folder and everything in it from the SD card")
            .log_label("");
      });
      if (auto* pg = ms.page(delete_page_))
        pg->cursor = kDeleteNoItem;
      ms.goto_page(delete_page_);
      break;
    }
    default:
      app::ui::open_text_input("folder name", "", kNameMax, app::core_settings().system_keyboard,
                               [this]() noexcept {
                                 if (make_folder(app::ui::osk().text()))
                                   fill_named();
                               });
      break;
  }
}

// The folder looked at: where it is; what to do with it; then what's in it.
void SaveBackupFeature::fill_named() noexcept {
  named_count_ = list_named();
  named_folders_ = g_list_dirs;
  armed_ = -1;
  const bool top = g_browsing.empty();
  g_path_text.clear();
  {
    auto s = g_path_text.sink();
    folder_text(s, g_browsing.view());
  }
  g_folder_buttons.clear();
  if (!top)
    g_folder_buttons.push_back(kFolderUp);
  g_folder_buttons.push_back(kFolderNew);
  g_folder_buttons.push_back(kFolderArchive);
  g_folder_buttons.push_back(kFolderHere);
  if (!top)
    g_folder_buttons.push_back(kFolderDelete);
  folder_part_ = top ? 0 : 1;  // on new folder
  app::menu_system().rebuild_page(named_page_, [this](app::MenuBuilder& b) noexcept {
    const usize n = g_list_count;
    b.label(g_path_text.view(), true);
    for (usize i = 0; i < g_folder_buttons.size(); ++i)
      g_folder_hints[i] = folder_button_hint(i);
    b.buttons(
         "", static_cast<u8>(g_folder_buttons.size()),
         [this](int part) noexcept {
           folder_part_ = part;
           folder_button(part);
         },
         [](StringSink& out) noexcept {
           const bool here = archives_go_here();
           for (usize i = 0; i < g_folder_buttons.size(); ++i) {
             const FolderButton button = g_folder_buttons[i];
             g_folder_hints[i] = folder_button_hint(i);
             if (i)
               out.push_back(' ');
             out.push_back(button == kFolderHere && here
                               ? static_cast<char>(render::gfx_icon::kSaveHere)
                               : kFolderIcons[button]);
             out.push_back(kWideRest);
           }
         })
        .part_hints(std::span<const std::string_view>(g_folder_hints.data(), g_folder_buttons.size()))
        .item_cursor([](const app::MenuItem& it, i16& start, i16& len) noexcept {
          const auto* bd = std::get_if<app::ButtonsData>(&it.data);
          start = static_cast<i16>(3 * (bd ? bd->part : 0));  // each two cells and a space
          len = 2;
          return true;
        })
        .grid(true)
        .log_label("");
    if (auto* pg = app::menu_system().page(named_page_); pg && pg->items.size() > 1)
      if (auto* bd = std::get_if<app::ButtonsData>(&pg->items[1].data))
        bd->part = static_cast<u8>(folder_part_);
    b.heading("in it");
    for (usize i = 0; i < n; ++i) {
      if (i < g_list_dirs) {
        b.dynamic_value(
             "", [i](StringSink& out) noexcept { out.cat(g_list_names[i].view()); }, true,
             [this, i]() noexcept {
               if (browse_into(i)) {
                 fill_named();
                 if (auto* p = app::menu_system().page(named_page_))
                   p->cursor = 0;
               }
             })
            .gfx_icon(render::gfx_icon::kFolder)
            .hint("L: open this folder")
            .log_label("");
      } else {
        b.dynamic_value(
             "", [i](StringSink& out) noexcept { out.cat(g_list_names[i].view()); }, true,
             [this, i]() noexcept { open_archive(i, true); })
            .hint("L: restore or delete this archive")
            .log_label("");
      }
    }
    if (n == 0)
      b.label("(empty)");
    // The folder's path and buttons stay at the top and its return at the bottom; what's in it
    // scrolls between.
    b.end_group().back("return").pinned(3, 1);
  });
  if (auto* p = app::menu_system().page(named_page_))
    p->scroll = 0;
}

void SaveBackupFeature::fill_automatic() noexcept {
  const usize n = list_automatic();
  app::menu_system().rebuild_page(automatic_page_, [this, n](app::MenuBuilder& b) noexcept {
    b.label("save-backups, newest first", true);
    for (usize i = 0; i < n; ++i)
      b.dynamic_value(
           "", [i](StringSink& out) noexcept { out.cat(g_list_names[i].view()); }, true,
           [this, i]() noexcept { open_archive(i, false); })
          .hint("L: restore or delete this archive")
          .log_label("");
    if (n == 0)
      b.label("(empty)");
    // Its line at the top, its return at the bottom; the archives scroll between.
    b.back("return").pinned(1, 1);
  });
  if (auto* p = app::menu_system().page(automatic_page_))
    p->scroll = 0;
}

void SaveBackupFeature::open_archive(usize i, bool from_named) noexcept {
  archive_open_ = i;
  archive_from_named_ = from_named;
  armed_ = -1;
  auto& ms = app::menu_system();
  if (auto* p = ms.page(archive_page_))
    p->cursor = 1;  // restore
  ms.goto_page(archive_page_);
}

// The first L arms restore (0) or delete (1), a second does it.
void SaveBackupFeature::archive_action(i32 action) noexcept {
  if (armed_ != action) {
    armed_ = action;
    return;
  }
  armed_ = -1;
  if (action == 0) {
    if (restore(archive_open_)) {
      back_to(save_page_);  // done: back to save management
      return;
    }
  } else {
    (void)delete_archive(archive_open_);
  }
  if (archive_from_named_)  // the list has changed (or may have)
    fill_named();
  else
    fill_automatic();
  app::menu_system().go_back();
}

void SaveBackupFeature::build_archive_pages() noexcept {
  auto& ms = app::menu_system();
  delete_page_ = ms.create_page("delete this folder?").value_or(app::MenuBuilder::kNoPage);
  manage_page_ = ms.create_page("manage archives").value_or(app::MenuBuilder::kNoPage);
  named_page_ = ms.create_page("named archives").value_or(app::MenuBuilder::kNoPage);
  automatic_page_ = ms.create_page("automatic archives").value_or(app::MenuBuilder::kNoPage);
  archive_page_ = ms.create_page("archive").value_or(app::MenuBuilder::kNoPage);

  app::MenuBuilder mg(ms, manage_page_);
  mg.action("named archives",
            [this]() noexcept {
              g_browsing.clear();
              fill_named();
              auto& m = app::menu_system();
              if (auto* p = m.page(named_page_))
                p->cursor = 0;
              m.goto_page(named_page_);
            })
      .gfx_icon(render::gfx_icon::kFolder)
      .hint("L: open save-archives (archive now's, in folders of your own)")
      .log_label("")
      .action("automatic archives",
              [this]() noexcept {
                fill_automatic();
                auto& m = app::menu_system();
                if (auto* p = m.page(automatic_page_))
                  p->cursor = 0;
                m.goto_page(automatic_page_);
              })
      .gfx_icon(render::gfx_icon::kFolder)
      .hint("L: open save-backups (the automatic ones after each save, the newest 100)")
      .log_label("")
      .back("return")
      .dynamic_value("",
                     [this](StringSink& out) noexcept {
                       FixedString<kFolderLen + 16> where;
                       auto ws = where.sink();
                       folder_text(ws, archive_folder_.view());
                       app::trf(out, "new archives go to: %s", where.c_str());
                     })
      .footer_rows(1);

  // An armed row's text: "L again: <what>" while the cursor stays on it (else disarmed).
  const auto armed_text = [](i32 action, std::string_view what, std::string_view armed_what,
                             StringSink& out) noexcept {
    auto& sb = g_savebackup;
    if (const auto* p = app::menu_system().page(sb.archive_page_);
        sb.armed_ == action && p && p->cursor != static_cast<usize>(action) + 1)
      sb.armed_ = -1;
    app::binds().expand(app::tr(sb.armed_ == action ? armed_what : what), out);
  };

  app::MenuBuilder a(ms, archive_page_);
  a.dynamic_value("", [](StringSink& out) noexcept {
     if (g_savebackup.archive_open_ < g_list_count)
       out.cat(g_list_names[g_savebackup.archive_open_].view());
   })
      .dynamic_value(
          "", [armed_text](StringSink& out) noexcept {
            armed_text(0, "restore", "L again: restore", out);
          },
          true, [this]() noexcept { archive_action(0); })
      .hint("L, then L again: archive the save as it is, then put this one in its place (options "
            "kept); then load it from the game's Load screen")
      .dynamic_value(
          "", [armed_text](StringSink& out) noexcept {
            armed_text(1, "delete", "L again: delete", out);
          },
          true, [this]() noexcept { archive_action(1); })
      .hint("L, then L again: delete this archive from the SD card (it can't be undone)")
      .back("return");
  if (auto* p = ms.page(archive_page_); p && !p->items.empty())
    if (auto* dv = std::get_if<app::DynamicValueData>(&p->items[0].data))
      dv->plain = true;
}

void SaveBackupFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("save / memfile management", [&](app::MenuBuilder& saves) {
    saves.submenu("save management", [&](app::MenuBuilder& sub) {
      save_page_ = sub.page_id();
      build_archive_pages();
      sub.submenu("automatic save archive",
                  [&](app::MenuBuilder& aa) {
                    aa.heading("automatic save archive options")
                        .setting_toggle("enable", auto_backup)
                        .hint("after a save, copy the game's save folder to save-backups/ on the "
                              "SD card (the newest 100 kept)")
                        .log_label("automatic save archive:")
                        .setting_choice("back up option", backup_kinds, kBackupKindLabels)
                        .indent(2)
                        .hint("autosaves (loading zones, events), hard saves (the save screen), "
                              "or both")
                        .log_label("automatic save archive of")
                        .setting_toggle("hard saves numbered", hard_numbered)
                        .indent(2)
                        .hint("each hard save becomes the next \"#008 - <location> - <date>\" "
                              "where new archives go (as archive now); off: dated, with the "
                              "autosaves")
                        .log_label("hard saves numbered:")
                        .setting_toggle("location in folder name", backup_location)
                        .indent(2)
                        .hint("the dated ones: the save's location after the date, e.g. "
                              "\"<date> - Temple of Time\"")
                        .log_label("location in folder name:")
                        .end_group()
                        .back("return");
                  })
          .hint("the copies made after each of the game's saves: on, which saves, numbered hard "
                "saves")
          .heading("save archives")
          .action("manage archives >",
                  [this]() noexcept { app::menu_system().goto_page(manage_page_); })
          .hint("the archives on the SD card: restore one in place of the game's save, or delete "
                "it")
          .log_label("")
          .action_value(
              "archive now",
              [this]() noexcept {
                // Name it first (the location to start with), then copy.
                app::ui::open_text_input("archive name", location_name(), kNameMax,
                                         app::core_settings().system_keyboard, [this]() noexcept {
                                           (void)archive_now(platform::sd_fs(),
                                                             app::ui::osk().text(),
                                                             g_save_mount.view());
                                         });
              },
              [this](StringSink& out) noexcept {
                // the folder it puts them in, unless it's save-archives/ itself
                if (!archive_folder_.empty())
                  app::trf(out, "to %s", archive_folder_.c_str());
              })
          .hint("name it, then copy the save folder as the game last saved it to save-archives/ "
                "(never deleted)")
          .log_label("")  // the frame's copy reports it
          .number(
              "next number", [this]() noexcept { return next_number(platform::sd_fs()); },
              [this](i32 v) noexcept { set_next_number(v); }, 1,
              []() noexcept { return kNumberMax; })
          .indent(2)  // archive now's
          .hint("the next archive's #: one more than the highest so far, then up by one each time")
          .log_label("next archive number")
          .end_group()
          .heading("safety manager")
          .action("end safety state", []() noexcept { (void)game::clear_safety_state(false); })
          .hint("tell the safety manager end the safety state, reenabling warping and saving")
          .log_label("force-stopped safety state")
          .action("force reenable saving", []() noexcept { (void)game::clear_safety_state(true); })
          .hint("clear the current safety setting and flags, forcefully reenabling warping and saving")
          .log_label("force-cleared safety state")
          .back("return")
          .dynamic_value("", [this](StringSink& out) noexcept { format_status(out); })
          .footer_rows(1)
          .on_enter([this]() noexcept { (void)next_number(platform::sd_fs()); })
        ;
    });
  });
}

void SaveBackupFeature::on_settings(app::SettingsVisitor& v) noexcept {
  v.visit("save_backups", auto_backup);
  v.visit("save_backup_location", backup_location);
  v.visit("save_backup_kinds", backup_kinds, 0, 2);
  v.visit("save_backup_hard_numbered", hard_numbered);
  FixedString<kFolderLen> folder(archive_folder_.view());
  v.visit_string("archive_folder", folder);
  if (v.is_loading())
    set_archive_folder(folder.view());
}

bool SaveBackupFeature::remote_savebackup(std::string_view args, StringSink& out) noexcept {
  const bool mirror = iequals(args, "mirror");
  if (!mirror && !iequals(args, "archive"))
    return app::reply_err(out, "savebackup <mirror|archive>");
  auto& fs = platform::sd_fs();
  if (const char* why = mirror ? unavailable(fs) : nullptr)  // archive's own check says it
    return app::reply_err(out, "savebackup mirror: ", why);
  const bool ok = mirror ? mirror_now(fs, g_save_mount.view(), "remote")
                         : archive_now(fs, "remote", g_save_mount.view());
  const std::string_view what = mirror ? "savebackup mirror " : "savebackup archive ";
  if (!ok)
    return app::reply_err(out, what, "failed");
  out.cat(what, "ok\n");
  return true;
}

std::span<const app::FeatureVerb> SaveBackupFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb("savebackup", &SaveBackupFeature::remote_savebackup)};
  return kVerbs;
}

}  // namespace gz::features
