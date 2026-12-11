#include "core/binary.hpp"
#include "features/saves/savebackup.hpp"

#include <array>
#include <cstring>
#include <utility>

#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "core/alloc.hpp"
#include "core/state_machine.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/nav_state.hpp"
#include "game/pouch.hpp"
#include "platform/fs.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "platform/time.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr std::string_view kBackupsRoot = platform::sd_path<"save-backups">();
constexpr std::string_view kArchivesRoot = platform::sd_path<"save-archives">();
constexpr std::array<std::string_view, 3> kBackupKindLabels = {
    {"autosaves", "hard saves", "both"}};

void on_save_commit(std::string_view mount) noexcept {
  if (mount == "save")
    g_savebackup.note_commit();
}

bool copy_file_chunked(platform::IFileSystem& fs, std::string_view src,
                       std::string_view dst) noexcept {
  auto in = fs.open_file(src, platform::OpenMode::Read);
  if (!in.has_value())
    return false;
  platform::ScopedFile sf_in(fs, *in);
  auto sz = fs.file_size(*in);
  if (!sz.has_value())
    return false;

  (void)fs.delete_file(dst);
  if (!fs.create_file(dst, *sz).has_value())
    return false;
  auto out = fs.open_file(dst, platform::OpenMode::Write);
  if (!out.has_value())
    return false;
  platform::ScopedFile sf_out(fs, *out);

  constexpr usize kChunk = 16u * 1024u;
  GameBuf buf = GameBuf::alloc(kChunk);
  if (!buf)
    return false;

  i64 off = 0;
  while (off < *sz) {
    const usize want = static_cast<usize>((*sz - off) > static_cast<i64>(kChunk) ? kChunk
                                                                                 : (*sz - off));
    auto got = fs.read_at(*in, off, {buf.data(), want});
    if (!got.has_value() || *got == 0)
      return false;
    if (!fs.write_at(*out, off, {buf.data(), *got}).has_value())
      return false;
    off += *got;
  }
  return true;
}

bool files_equal(platform::IFileSystem& fs, std::string_view a, std::string_view b) noexcept {
  auto fa = fs.open_file(a, platform::OpenMode::Read);
  auto fb = fs.open_file(b, platform::OpenMode::Read);
  if (!fa.has_value() && !fb.has_value())
    return true;
  if (!fa.has_value() || !fb.has_value()) {
    fs.close_file(fa.has_value() ? *fa : *fb);
    return false;
  }
  platform::ScopedFile sfa(fs, *fa);
  platform::ScopedFile sfb(fs, *fb);
  auto sza = fs.file_size(*fa);
  auto szb = fs.file_size(*fb);
  if (!sza.has_value() || !szb.has_value() || *sza != *szb)
    return false;

  // Compared in heap chunks: this runs on the game thread, whose stack is small.
  constexpr usize kChunk = 4096;
  GameBuf buf = GameBuf::alloc(2 * kChunk);
  if (!buf)
    return false;
  u8* ba = buf.data();
  u8* bb = buf.data() + kChunk;
  i64 off = 0;
  while (off < *sza) {
    const usize want = static_cast<usize>((*sza - off) > static_cast<i64>(kChunk) ? kChunk
                                                                                  : (*sza - off));
    auto ra = fs.read_at(*fa, off, {ba, want});
    auto rb = fs.read_at(*fb, off, {bb, want});
    if (!ra.has_value() || !rb.has_value() || *ra != want || *rb != want)
      return false;
    if (std::memcmp(ba, bb, want) != 0)
      return false;
    off += want;
  }
  return true;
}

void join_path(FixedString<256>& out, std::string_view base, std::string_view child) noexcept {
  out.clear();
  auto s = out.sink();
  s.cat(base);
  if (!base.empty() && base.back() != '/')
    s.push_back('/');
  s.cat(child);
}

bool copy_tree(platform::IFileSystem& fs, std::string_view src_dir, std::string_view dst_dir,
               bool skip_options, bool commit_each, int depth = 0) noexcept {
  if (depth > 4)
    return false;
  (void)fs.create_dir(dst_dir);
  auto dh = fs.open_dir(src_dir, platform::OpenDirMode::All);
  if (!dh.has_value())
    return false;
  platform::ScopedDir sd(fs, *dh);

  bool ok = true;
  platform::DirEntry entry{};
  while (true) {
    auto n = fs.read_dir(*dh, {&entry, 1});
    if (!n.has_value() || *n == 0)
      break;
    const std::string_view name = entry.name_view();
    if (name.empty() || entry.is_dot_entry())
      continue;
    if (skip_options && iequals(name, "option.sav"))
      continue;

    FixedString<256> sp{};
    FixedString<256> dp{};
    join_path(sp, src_dir, name);
    join_path(dp, dst_dir, name);
    if (entry.type == platform::DirEntryType::Directory) {
      ok = copy_tree(fs, sp.view(), dp.view(), skip_options, commit_each, depth + 1) && ok;
    } else {
      if (!copy_file_chunked(fs, sp.view(), dp.view()))
        ok = false;
      else if (commit_each)
        (void)platform::commit_save_data("save");
    }
  }
  return ok;
}

// "YYYY-MM-DD_hh-mm-ss" (sorts chronologically), or "0000-00-00_<ms>" without a wall clock.
void format_timestamp(FixedString<32>& out) noexcept {
  out.clear();
  const auto cal = platform::now_calendar();
  if (cal.has_value() && cal->year >= 2000) {
    const std::array<std::pair<i32, char>, 6> parts = {{{cal->year, '-'},
                                                        {cal->month, '-'},
                                                        {cal->day, '_'},
                                                        {cal->hour, '-'},
                                                        {cal->minute, '-'},
                                                        {cal->second, '\0'}}};
    for (usize i = 0; i < parts.size(); ++i) {
      out.cat(Pad{parts[i].first, i == 0 ? 4u : 2u, '0'});
      if (parts[i].second)
        out.push_back(parts[i].second);
    }
  } else {
    out.cat("0000-00-00_", Pad{platform::monotonic_ms(), 9, '0'});
  }
}

u32 compute_changed_caption_slots(platform::IFileSystem& fs, std::string_view src_dir,
                                  std::string_view dst_root) noexcept {
  u32 mask = 0;
  for (u32 slot = 0; slot < 12; ++slot) {
    FixedString<32> rel("slot_");
    rel.cat(Pad{slot, 2, '0'}, "/caption.sav");
    FixedString<256> sa{};
    FixedString<256> sb{};
    join_path(sa, src_dir, rel);
    join_path(sb, dst_root, rel);
    if (!files_equal(fs, sa.view(), sb.view()))
      mask |= (1u << slot);
  }
  return mask;
}

// Default live-game caption operations.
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

bool live_on_load_screen() noexcept {
  auto gd = game::active_gamedata();
  return gd.has_value() && gd->menu_screen_name() == "Load";
}

bool live_game_busy() noexcept {
  auto gd = game::active_gamedata();
  return gd.has_value() && gd->get_bool(game::field::kIsLoadingBanc).value_or(false);
}

void live_notice(std::string_view) noexcept { platform::log_raw("savebackup: captions reloaded"); }

}  // namespace

constinit const CaptionReloadOps kLiveCaptionOps = {
    .caption_mgr = live_caption_mgr,
    .is_mapped = live_is_mapped,
    .caption_empty = live_caption_empty,
    .caption_empty_entry = live_caption_empty_entry,
    .caption_request = live_caption_request,
    .find_load_list = live_find_load_list,
    .find_confirm = live_find_confirm,
    .hide_load_rows = live_hide_load_rows,
    .refresh_load_list = live_refresh_load_list,
    .on_load_screen = live_on_load_screen,
    .game_busy = live_game_busy,
    .on_notice = live_notice,
};

void CaptionReloader::reset() noexcept {
  state_ = Idle{};
  changed_known_ = false;
  changed_slots_ = 0;
  in_place_ = false;
  hold_input_ = false;
}

void CaptionReloader::request(bool changed_known, u32 changed_slots) noexcept {
  if (changed_known && changed_slots == 0) {
    reset();
    return;
  }
  changed_known_ = changed_known;
  changed_slots_ = changed_slots;
  in_place_ = false;
  state_ = Waiting{};
}

void CaptionReloader::force_reading_frames_for_test(u32 frames) noexcept {
  state_ = Reading{frames};
  hold_input_ = true;
}

void CaptionReloader::abort_reload() noexcept {
  state_ = Idle{};
  hold_input_ = false;
  in_place_ = false;
}

bool CaptionReloader::start_empty_and_ask(uptr mgr) noexcept {
  const auto is_mapped = ops_->is_mapped;
  if (!is_mapped(mgr, caption_abi::kCapSize)) {
    abort_reload();
    return false;
  }
  auto* m = reinterpret_cast<u8*>(mgr);
  const u8 saved_mq = m[caption_abi::kCapMqMode];

  bool partial_done = false;
  if (changed_known_ && changed_slots_ != 0) {
    bool lists_ok = true;
    for (int l = 0; l < 2 && lists_ok; ++l) {
      const i32 n = load_le<i32>(m + (l ? caption_abi::kCapListN1 : caption_abi::kCapListN0));
      const uptr list_ptr = load_le<uptr>(m + (l ? caption_abi::kCapList1 : caption_abi::kCapList0));
      if (n < 6 || !is_mapped(list_ptr, 6u * 8u)) {
        lists_ok = false;
        break;
      }
      for (int i = 0; i < 6; ++i) {
        if ((changed_slots_ & (1u << (l * 6 + i))) == 0)
          continue;
        const uptr entry =
            load_le<uptr>(reinterpret_cast<const u8*>(list_ptr) + static_cast<usize>(i) * 8u);
        if (!is_mapped(entry, caption_abi::kCapEntrySize)) {
          lists_ok = false;
          break;
        }
        ops_->caption_empty_entry(entry, i, l != 0);
      }
    }
    if (lists_ok) {
      m[caption_abi::kCapState] = 0;
      partial_done = true;
    }
  }

  if (!partial_done)
    ops_->caption_empty(mgr);

  // Restore MQ mode (1.0.0 caption_empty clears it) and reset latest slot to -1.
  m[caption_abi::kCapMqMode] = saved_mq;
  store_le<i32>(m + caption_abi::kCapLatest, -1);

  ops_->caption_request(mgr);
  if ((m[caption_abi::kCapRequest] & 1u) != 0)
    state_ = Reading{0};
  else
    state_ = Asking{};
  return true;
}

void CaptionReloader::tick() noexcept {
  if (!active())
    return;

  const uptr mgr = ops_->caption_mgr();
  if (!mgr || !ops_->is_mapped(mgr, caption_abi::kCapSize)) {
    abort_reload();
    return;
  }
  auto* m = reinterpret_cast<u8*>(mgr);

  std::visit(
      Overloaded{
          [](Idle&) {},
          [&](Waiting&) {
            if (ops_->game_busy() || m[caption_abi::kCapState] != caption_abi::kCapLoaded)
              return;
            if (ops_->on_load_screen()) {
              if (ops_->find_confirm() != 0)
                return;  // Wait for confirmation dialog to close.
              const uptr list_scr = ops_->find_load_list();
              if (list_scr != 0 && ops_->is_mapped(list_scr + caption_abi::kLoadListList, 8)) {
                const uptr list_obj = load_le<uptr>(
                    reinterpret_cast<const u8*>(list_scr + caption_abi::kLoadListList));
                if (list_obj != 0) {
                  ops_->hide_load_rows(list_obj);
                  in_place_ = true;
                  hold_input_ = true;
                  state_ = Hiding{0};
                  return;
                }
              }
            }
            (void)start_empty_and_ask(mgr);
          },
          [&](Hiding& h) {
            if (++h.frames < caption_abi::kHideFrames)
              return;
            (void)start_empty_and_ask(mgr);
          },
          [&](Asking&) {
            ops_->caption_request(mgr);
            if ((m[caption_abi::kCapRequest] & 1u) != 0)
              state_ = Reading{0};
          },
          [&](Reading& r) {
            if (r.frames >= caption_abi::kReloadGiveUpFrames) {
              abort_reload();
              return;
            }
            ++r.frames;
            if (m[caption_abi::kCapState] == caption_abi::kCapLoaded &&
                (m[caption_abi::kCapRequest] & 1u) == 0) {
              if (in_place_)
                (void)ops_->refresh_load_list();
              hold_input_ = false;
              in_place_ = false;
              state_ = Idle{};
              ops_->on_notice("save captions reloaded");
            }
          },
      },
      state_);
}

constinit SaveBackupFeature g_savebackup{};

namespace {

constexpr usize kListed = 128;
constexpr usize kStampLen = 96;
constexpr usize kNameMax = 30;
constexpr usize kFolderLen = 64;
constexpr u64 kSameSaveMs = 3000;

constexpr u32 kSaveLocationHash = 0xF74E0E8Eu;

constexpr std::array<std::string_view, 5> kKindNames = {
    {"autosave", "hard save", "options", "manual", "before restore"}};

struct Location {
  std::string_view key;
  std::string_view name;
};

constexpr std::array<Location, 36> kLocations = {{
    {"BottomOfTheWell", "Bottom of the Well"},
    {"DeathMountainCrater", "Death Mountain Crater"},
    {"DeathMountainTrail", "Death Mountain Trail"},
    {"DesertColossus", "Evil Desert Colossus"},
    {"DodongoCavern", "Dodongo Cavern"},
    {"DreamWorld", "Hall of Fallen Foes"},
    {"FireTemple", "Fire Temple"},
    {"ForestTemple", "Forest Temple"},
    {"GanonCastle", "Ganondorf's Castle"},
    {"GerudoFortress", "Gerudo Fortress"},
    {"GerudoTrainingGround", "Gerudo Proving Grounds"},
    {"GerudoValley", "Gerudo Valley"},
    {"GoronCity", "Goron City"},
    {"Graveyard", "Graveyard"},
    {"HountedWasteland", "Mirage Desert"},
    {"HyruleCastle", "Hyrule Castle"},
    {"HyruleField", "Hyrule Field"},
    {"IceCavern", "Ice Cavern"},
    {"IngoRanch", "Ingo Ranch"},
    {"InsideGanonCastle", "Inside Ganondorf's Castle"},
    {"InsideJabuJabuBelly", "Lord Jabu-Jabu's Belly"},
    {"InsideTheDekuTree", "Great Deku Tree"},
    {"KakarikoVillage", "Kakariko Village"},
    {"KokiriForest", "Kokiri Forest"},
    {"LakeHylia", "Lake Hylia"},
    {"LonLonRanch", "Lon Lon Ranch"},
    {"LostWood", "Lost Woods"},
    {"Market", "Hyrule Castle Town"},
    {"SacredForestMeadow", "Sacred Grove"},
    {"ShadowTemple", "Shadow Temple"},
    {"SpiritTemple", "Spirit Temple"},
    {"TimeTemple", "Temple of Time"},
    {"WaterTemple", "Water Temple"},
    {"ZoraDomain", "Zora Domain"},
    {"ZoraFountain", "Zora Fountain"},
    {"ZoraRiver", "Zora River"},
}};

using Stamp = FixedString<kStampLen>;

// The last list: its folder, then its entries, folders first.
constinit FixedString<256> g_list_path{};
constinit std::array<Stamp, kListed> g_list_names{};
constinit usize g_list_count = 0;
constinit usize g_list_dirs = 0;
constinit std::array<Stamp, kListed> g_scan{};
// The named archives' folder looked at ("": save-archives/ itself).
constinit FixedString<kFolderLen> g_browsing{};
constinit FixedString<64> g_location_key{};
constinit Stamp g_last_stamp{};
constinit FixedString<256> g_last_auto{};
constinit FixedString<160> g_path_text{};
constinit FixedString<160> g_delete_text{};

// `text` appended with nothing a folder name can't hold.
void append_clean(StringSink& out, std::string_view text) noexcept {
  for (const char c : text) {
    const bool bad = c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' ||
                     c == '<' || c == '>' || c == '|';
    out.push_back(bad ? '_' : c);
  }
}

// A typed name as a folder's: what it can't hold made '_', spaces and dots off the end, spaces off
// the start, cut to kNameMax.
FixedString<kNameMax + 1> clean_name(std::string_view typed) noexcept {
  FixedString<kNameMax + 1> raw{};
  {
    auto s = raw.sink();
    append_clean(s, sv_slice(typed, 0, kNameMax));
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

// `dir`'s folders into `names`, greatest name first; past `names.size()`, the least go.
usize list_dir(platform::IFileSystem& fs, std::string_view dir, std::span<Stamp> names) noexcept {
  auto d = fs.open_scoped_dir(dir, platform::OpenDirMode::Directories);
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
        name.size() >= kStampLen) {
      continue;
    }
    usize at = n;
    while (at > 0 && name > names[at - 1].view())
      --at;
    if (at >= names.size())
      continue;
    for (usize i = n < names.size() ? n : names.size() - 1; i > at; --i)
      names[i] = names[i - 1];
    names[at].assign(name);
    if (n < names.size())
      ++n;
  }
  return n;
}

// save-archives/<rel>
FixedString<256> archive_path(std::string_view rel) noexcept {
  FixedString<256> out{};
  if (rel.empty())
    out.assign(kArchivesRoot);
  else
    join_path(out, kArchivesRoot, rel);
  return out;
}

// The folders of `dir` under save-archives/, made one by one.
void make_archive_dirs(platform::IFileSystem& fs, std::string_view dir) noexcept {
  (void)platform::ensure_dir_path(fs, dir);
}

// Whether `rel` is a folder path made here: '/'-separated names, none empty, ".", ".." or
// starting '#', with nothing a name can't hold.
bool good_folder(std::string_view rel) noexcept {
  if (rel.size() >= kFolderLen)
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

i32 number_after_highest(platform::IFileSystem& fs, std::string_view rel) noexcept {
  const auto dir = archive_path(rel);
  const usize n = list_dir(fs, dir.view(), g_scan);
  i32 highest = 0;
  for (usize i = 0; i < n; ++i)
    if (archive_number(g_scan[i].view()) > highest)
      highest = archive_number(g_scan[i].view());
  return highest + 1;
}

// "#007 - <label> - DD-MM-YYYY HH-MM" (no label: "#007 - <date>").
Stamp archive_name(i32 number, std::string_view label) noexcept {
  Stamp out{};
  auto s = out.sink();
  s.cat('#', Pad{number, 3, '0'});
  if (!label.empty()) {
    s.cat(" - ");
    append_clean(s, label);
  }
  if (const auto cal = platform::now_calendar(); cal && cal->year >= 2000) {
    s.cat(" - ", Pad{cal->day, 2, '0'});
    s.push_back('-');
    s.cat(Pad{cal->month, 2, '0'});
    s.push_back('-');
    s.cat(Pad{cal->year, 4, '0'});
    s.push_back(' ');
    s.cat(Pad{cal->hour, 2, '0'});
    s.push_back('-');
    s.cat(Pad{cal->minute, 2, '0'});
  }
  return out;
}

// Lists `path` into the last list: its folders A to Z, then its archives, greatest name first.
usize list_folder(platform::IFileSystem& fs, std::string_view path) noexcept {
  g_list_path.assign(path);
  g_list_count = 0;
  g_list_dirs = 0;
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

void folder_text(FixedString<160>& out, std::string_view rel) noexcept {
  out.assign("save-archives");
  if (!rel.empty()) {
    out.cat('/', rel);
  }
}

// Sets the hint of the row labelled `label` on `page`.
void hint_row(u16 page, std::string_view label, std::string_view hint) noexcept {
  if (auto* p = app::menu_system().page(page)) {
    for (auto& it : p->items)
      if (it.label == label)
        it.hint = hint;
  }
}

// Goes back until `page` is on screen.
void back_to(u16 page) noexcept {
  auto& ms = app::menu_system();
  while (ms.current_page() != page && ms.page_stack().size() > 1)
    ms.go_back();
}

}  // namespace

const char* SaveBackupFeature::on_module_init(uptr main_base) noexcept {
  hook_error_ = platform::hook_save_commits(main_base, on_save_commit);
  return hook_error_;
}

void SaveBackupFeature::on_input(platform::InputArbitrator& arb) noexcept {
  if (reloader_.holding_input())
    arb.hold_game = true;
}

std::string_view SaveBackupFeature::location_name() const noexcept {
  for (const Location& l : kLocations)
    if (g_location_key.view() == l.key)
      return l.name;
  return g_location_key.view();
}

// --- copying ------------------------------------------------------------------------------------

bool SaveBackupFeature::make_backup(platform::IFileSystem& fs, std::string_view src_root,
                                    std::string_view dir, std::string_view folder, Kind kind,
                                    bool trim) noexcept {
  FixedString<256> to{};
  join_path(to, dir, folder);
  if (fs.can_delete_tree())
    (void)fs.delete_tree(to.view());
  const bool ok = copy_tree(fs, src_root, to.view(), false, false);
  if (trim)
    prune_backups(fs, kSaveBackupsKept);
  g_last_stamp.assign(folder);
  last_kind_ = kind;
  last_failed_ = !ok;
  ++reports_;
  platform::log_printf("save backup %s (%.*s): %s", g_last_stamp.c_str(),
                       static_cast<int>(kKindNames[static_cast<usize>(kind)].size()),
                       kKindNames[static_cast<usize>(kind)].data(), ok ? "done" : "failed");
  return ok;
}

bool SaveBackupFeature::mirror_now(platform::IFileSystem& fs, std::string_view src_root,
                                   std::string_view location_label) noexcept {
  (void)platform::ensure_dir_path(fs, kBackupsRoot);
  FixedString<32> ts{};
  format_timestamp(ts);
  Stamp stamp{};
  auto s = stamp.sink();
  s.cat(ts.view());
  if (backup_location && !location_label.empty()) {
    s.cat(" - ");
    append_clean(s, location_label);
  }
  return make_backup(fs, src_root, kBackupsRoot, stamp.view(), Kind::Auto, true);
}

void SaveBackupFeature::prune_backups(platform::IFileSystem& fs, usize keep) noexcept {
  // Deletes the oldest folder (ISO timestamps sort chronologically) one directory pass at a time:
  // backups are pruned after each new one, so this is normally a single pass.
  for (;;) {
    auto dir = fs.open_scoped_dir(kBackupsRoot, platform::OpenDirMode::Directories);
    if (!dir.has_value())
      return;
    usize count = 0;
    FixedString<96> oldest{};
    platform::DirEntry e{};
    while (true) {
      auto n = dir->read({&e, 1});
      if (!n.has_value() || *n == 0)
        break;
      const std::string_view sv = e.name_view();
      if (e.type != platform::DirEntryType::Directory || sv.empty() || e.is_dot_entry())
        continue;
      if (count++ == 0 || sv < oldest.view())
        oldest.assign(sv);
    }
    dir->close();
    if (count <= keep)
      return;
    FixedString<256> path{};
    join_path(path, kBackupsRoot, oldest.view());
    if (!fs.delete_tree(path.view()).has_value())
      return;
  }
}

i32 SaveBackupFeature::next_number(platform::IFileSystem& fs) noexcept {
  if (!next_number_)
    next_number_ = number_after_highest(fs, archive_folder.view());
  return next_number_ ? next_number_ : 1;
}

void SaveBackupFeature::set_next_number(i32 number) noexcept {
  next_number_ = number < 1 ? 1 : (number > kNumberMax ? kNumberMax : number);
}

// Into folder `rel`: where new archives go (its next number, then up one), or another (numbered
// from its own highest).
bool SaveBackupFeature::archive_into(platform::IFileSystem& fs, std::string_view rel,
                                     std::string_view name, std::string_view src_root) noexcept {
  const bool usual = rel == archive_folder.view();
  const i32 number = usual ? next_number(fs) : number_after_highest(fs, rel);
  const auto typed = clean_name(name);
  const Stamp folder = archive_name(number, typed.empty() ? location_name() : typed.view());
  const auto dir = archive_path(rel);
  make_archive_dirs(fs, dir.view());
  const bool ok = make_backup(fs, src_root, dir.view(), folder.view(), Kind::Manual, false);
  if (ok && usual)
    set_next_number(number + 1);
  render::post_notice(ok ? "save archived" : "save backup failed (see the log)");
  return ok;
}

bool SaveBackupFeature::archive_now(platform::IFileSystem& fs, std::string_view custom_name,
                                    std::string_view src_root) noexcept {
  return archive_into(fs, archive_folder.view(), custom_name, src_root);
}

bool SaveBackupFeature::restore_from(platform::IFileSystem& fs, std::string_view src_dir,
                                     std::string_view dst_root) noexcept {
  // What the save holds now, first: a restore can always be undone.
  (void)platform::ensure_dir_path(fs, kBackupsRoot);
  FixedString<32> ts{};
  format_timestamp(ts);
  if (!make_backup(fs, dst_root, kBackupsRoot, ts.view(), Kind::Restore, false)) {
    render::post_notice("save not restored (see the log)");
    return false;
  }
  const u32 changed = compute_changed_caption_slots(fs, src_dir, dst_root);
  internal_commit_ = true;
  const bool ok = copy_tree(fs, src_dir, dst_root, true, true);
  internal_commit_ = false;
  platform::log_printf("save restore: %.*s: %s (the save before it archived as %s)",
                       static_cast<int>(src_dir.size()), src_dir.data(), ok ? "done" : "failed",
                       g_last_stamp.c_str());
  reloader_.request(ok, changed);
  render::post_notice(ok ? "save restored: load it from the game's Load screen"
                         : "save restore failed (see the log)");
  return ok;
}

// A save the game committed: a dated backup, or a hard save as the next numbered archive. A save of
// the same kind within 3 seconds of the last replaces it (a hard save commits twice).
void SaveBackupFeature::back_up(bool hard) noexcept {
  auto& fs = platform::sd_fs();
  const Kind kind = hard ? Kind::Hard : Kind::Auto;
  const u64 now = platform::monotonic_ms();
  const bool same_save =
      kind == last_auto_kind_ && !g_last_auto.empty() && now - last_auto_ms_ < kSameSaveMs;
  const bool numbered = hard && hard_numbered;
  i32 number = 0;
  bool made = false;
  FixedString<256> path{};
  if (numbered) {
    number = same_save && last_auto_number_ ? last_auto_number_ : next_number(fs);
    const Stamp folder = archive_name(number, location_name());
    const auto dir = archive_path(archive_folder.view());
    make_archive_dirs(fs, dir.view());
    made = make_backup(fs, "save:/", dir.view(), folder.view(), kind, false);
    join_path(path, dir.view(), folder.view());
  } else {
    made = mirror_now(fs, "save:/", location_name());
    last_kind_ = kind;
    join_path(path, kBackupsRoot, g_last_stamp.view());
  }
  if (made) {
    if (same_save && fs.can_delete_tree() && g_last_auto.view() != path.view())
      (void)fs.delete_tree(g_last_auto.view());
    if (numbered && !(same_save && last_auto_number_ == number))
      set_next_number(number + 1);
    g_last_auto = path;
    last_auto_ms_ = now;
    last_auto_kind_ = kind;
    last_auto_number_ = numbered ? number : 0;
  }
  render::post_notice(!made ? "save backup failed (see the log)"
                            : (numbered ? "save archived" : "save backed up"));
}

void SaveBackupFeature::on_frame(bool /*menu_open*/) noexcept {
  reloader_.tick();
  auto gd = game::active_gamedata();
  if (gd.has_value())
    if (auto key = gd->get_str(kSaveLocationHash); key.has_value())
      g_location_key.assign(key->view());

  const u32 cur = commit_count();
  if (cur == last_seen_commits_)
    return;
  last_seen_commits_ = cur;
  if (!auto_backup || internal_commit_)
    return;

  const std::string_view screen = gd.has_value() ? gd->menu_screen_name() : std::string_view{};
  if (screen == "Option") {
    platform::log_printf("save backup: skipped a commit (options)");
    return;
  }
  const bool hard = !screen.empty() && screen != "None" && screen != "Loading" && screen != "?";
  if ((backup_kinds == 0 && hard) || (backup_kinds == 1 && !hard)) {
    platform::log_printf("save backup: skipped a commit (%s)", hard ? "hard save" : "autosave");
    return;
  }
  back_up(hard);
}

void SaveBackupFeature::format_status(StringSink& out) const noexcept {
  if (hook_error_) {
    out.cat("unavailable: ", hook_error_);
  } else if (!reports_) {
    out.cat("no backup yet this session");
  } else if (last_failed_) {
    out.cat("last: ", g_last_stamp.view(), " failed (see the log)");
  } else {
    out.cat("last: ", g_last_stamp.view(), " (", kKindNames[static_cast<usize>(last_kind_)], ")");
  }
}

// --- the archives' folders ----------------------------------------------------------------------

usize SaveBackupFeature::list_named() noexcept {
  const auto path = archive_path(g_browsing.view());
  return list_folder(platform::sd_fs(), path.view());
}

usize SaveBackupFeature::list_automatic() noexcept {
  // Every folder there is a backup, newest first.
  g_list_path.assign(kBackupsRoot);
  g_list_dirs = 0;
  g_list_count = list_dir(platform::sd_fs(), kBackupsRoot, g_list_names);
  return g_list_count;
}

bool SaveBackupFeature::browse_into(usize i) noexcept {
  if (i >= g_list_dirs)
    return false;
  FixedString<kFolderLen * 2> next{};
  if (!g_browsing.empty()) {
    next.cat(g_browsing.view(), '/');
  }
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
  archive_folder = FixedString<64>(g_browsing.view());
  next_number_ = 0;
  app::core_settings().dirty = true;
  platform::log_printf("new archives go to: save-archives/%s", archive_folder.c_str());
}

bool SaveBackupFeature::make_folder(std::string_view typed) noexcept {
  const auto name = clean_name(typed);
  if (name.empty()) {
    render::post_notice("no name: no folder made");
    return false;
  }
  FixedString<kFolderLen * 2> rel{};
  if (!g_browsing.empty()) {
    rel.cat(g_browsing.view(), '/');
  }
  rel.cat(name.view());
  if (!good_folder(rel.view())) {
    render::post_notice("that folder name can't be used here");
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
  if (g_browsing.empty()) {
    render::post_notice("the top folder can't be deleted");
    return false;
  }
  auto& fs = platform::sd_fs();
  const auto path = archive_path(g_browsing.view());
  if (!fs.can_delete_tree() || !fs.delete_tree(path.view()).has_value()) {
    platform::log_printf("save archive: couldn't delete the folder %s", path.c_str());
    render::post_notice("folder not deleted (see the log)");
    return false;
  }
  platform::log_printf("save archive: deleted the folder %s", path.c_str());
  // New archives were going there, or into a folder in it: to the top instead.
  const std::string_view to = archive_folder.view();
  const std::string_view b = g_browsing.view();
  if (to.starts_with(b) && (to.size() == b.size() || to[b.size()] == '/')) {
    archive_folder.clear();
    next_number_ = 0;
    app::core_settings().dirty = true;
  }
  browse_up();
  render::post_notice("folder deleted");
  return true;
}

bool SaveBackupFeature::restore(usize i) noexcept {
  if (i < g_list_dirs || i >= g_list_count) {
    render::post_notice("that archive is gone");
    return false;
  }
  FixedString<256> from{};
  join_path(from, g_list_path.view(), g_list_names[i].view());
  auto& fs = platform::sd_fs();
  if (!fs.open_scoped_dir(from.view(), platform::OpenDirMode::All).has_value()) {
    render::post_notice("that archive is gone");
    return false;
  }
  return restore_from(fs, from.view(), "save:/");
}

bool SaveBackupFeature::delete_archive(usize i) noexcept {
  if (i < g_list_dirs || i >= g_list_count) {
    render::post_notice("that archive is gone");
    return false;
  }
  FixedString<256> path{};
  join_path(path, g_list_path.view(), g_list_names[i].view());
  auto& fs = platform::sd_fs();
  if (!fs.can_delete_tree() || !fs.delete_tree(path.view()).has_value()) {
    platform::log_printf("save archive: couldn't delete %s", path.c_str());
    render::post_notice("archive not deleted (see the log)");
    return false;
  }
  platform::log_printf("save archive: deleted %s", path.c_str());
  render::post_notice("archive deleted");
  return true;
}

// --- the menu -----------------------------------------------------------------------------------

// The folder looked at: where it is, what to do with it, then what is in it.
void SaveBackupFeature::fill_named() noexcept {
  named_count_ = list_named();
  named_folders_ = g_list_dirs;
  armed_ = -1;
  folder_text(g_path_text, g_browsing.view());
  app::menu_system().rebuild_page(named_page_, [this](app::MenuBuilder& b) noexcept {
    const usize n = g_list_count;
    const bool top = g_browsing.empty();
    const bool here = archive_folder.view() == g_browsing.view();
    usize buttons = 0;
    b.label(g_path_text.view(), true);
    if (!top) {
      b.action("up a folder",
               [this]() noexcept {
                 browse_up();
                 fill_named();
               })
          .gfx_icon(render::gfx_icon::kFolderUp)
          .hint("up a folder: to the one this is in");
      ++buttons;
    }
    b.action("new folder",
             [this]() noexcept {
               app::ui::open_text_input("folder name", "", kNameMax,
                                        app::core_settings().system_keyboard, [this]() noexcept {
                                          if (make_folder(app::ui::osk().text()))
                                            fill_named();
                                        });
             })
        .gfx_icon(render::gfx_icon::kFolderAdd)
        .hint("new folder: L names a folder, made in this one")
        .action("archive now",
                [this]() noexcept {
                  app::ui::open_text_input(
                      "archive name", location_name(), kNameMax,
                      app::core_settings().system_keyboard, [this]() noexcept {
                        (void)archive_into(platform::sd_fs(), g_browsing.view(),
                                           app::ui::osk().text(), "save:/");
                        fill_named();
                      });
                })
        .gfx_icon(render::gfx_icon::kSaveAdd)
        .hint("archive now: L names it, then copies the save into this folder (its next number)")
        .action("save new archives here",
                [this]() noexcept {
                  archive_here();
                  fill_named();
                })
        .gfx_icon(here ? render::gfx_icon::kSaveHere : render::gfx_icon::kSave)
        .hint(here ? "save new archives here: they go here now"
                   : "save new archives here: L, and archive now and numbered hard saves put "
                     "them in this folder");
    buttons += 3;
    if (!top) {
      b.action("delete this folder",
               [this]() noexcept {
                 auto& ms = app::menu_system();
                 if (auto* p = ms.page(delete_page_))
                   p->cursor = 4;
                 ms.goto_page(delete_page_);
               })
          .gfx_icon(render::gfx_icon::kFolderRemove)
          .hint("delete this folder: asks first, then deletes it and every archive and folder in "
                "it");
      ++buttons;
    }
    b.heading("in it");
    for (usize i = 0; i < n; ++i) {
      if (i < g_list_dirs) {
        b.action(g_list_names[i].view(),
                 [this, i]() noexcept {
                   if (browse_into(i)) {
                     fill_named();
                     if (auto* p = app::menu_system().page(named_page_))
                       p->cursor = 0;
                   }
                 })
            .gfx_icon(render::gfx_icon::kFolder)
            .hint("L: open this folder");
      } else {
        b.action(g_list_names[i].view(), [this, i]() noexcept { open_archive(i, true); })
            .hint("L: restore or delete this archive");
      }
    }
    if (n == 0)
      b.label("(empty)");
    b.end_group().back("return");
    b.pinned(buttons + 2, 1);
  });
  if (auto* p = app::menu_system().page(named_page_))
    p->scroll = 0;
}

void SaveBackupFeature::fill_automatic() noexcept {
  (void)list_automatic();
  armed_ = -1;
  app::menu_system().rebuild_page(automatic_page_, [this](app::MenuBuilder& b) noexcept {
    const usize n = g_list_count;
    b.label("save-backups, newest first", true);
    for (usize i = 0; i < n; ++i)
      b.action(g_list_names[i].view(), [this, i]() noexcept { open_archive(i, false); })
          .hint("L: restore or delete this archive");
    if (n == 0)
      b.label("(empty)");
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
    p->cursor = 1;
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
      back_to(save_page_);
      return;
    }
  } else {
    (void)delete_archive(archive_open_);
  }
  if (archive_from_named_)
    fill_named();
  else
    fill_automatic();
  app::menu_system().go_back();
}

void SaveBackupFeature::build_archive_pages() noexcept {
  auto& ms = app::menu_system();
  named_page_ = ms.create_page("named archives").value_or(app::MenuBuilder::kNoPage);
  automatic_page_ = ms.create_page("automatic archives").value_or(app::MenuBuilder::kNoPage);
  archive_page_ = ms.create_page("archive").value_or(app::MenuBuilder::kNoPage);
  delete_page_ = ms.create_page("delete this folder?").value_or(app::MenuBuilder::kNoPage);

  // An armed row's text: "L again: <what>" while the cursor stays on it.
  const auto armed_text = [](i32 action, std::string_view what, std::string_view armed_what,
                             StringSink& out) noexcept {
    auto& sb = g_savebackup;
    if (const auto* p = app::menu_system().page(sb.archive_page_);
        sb.armed_ == action && p && p->cursor != static_cast<usize>(action) + 1)
      sb.armed_ = -1;
    out.cat(sb.armed_ == action ? armed_what : what);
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

  app::MenuBuilder d(ms, delete_page_);
  d.dynamic_value("", [](StringSink& out) noexcept {
     folder_text(g_delete_text, g_browsing.view());
     out.cat("delete ", g_delete_text.view());
   })
      .dynamic_value("", [this](StringSink& out) noexcept {
        const usize archives = named_count_ - named_folders_;
        out.cat("and everything in it: ", static_cast<i64>(archives));
        out.cat(archives == 1 ? " archive, " : " archives, ", static_cast<i64>(named_folders_));
        out.cat(named_folders_ == 1 ? " folder" : " folders", " (with what they hold)");
      })
      .label("this can't be undone")
      .blank()
      .action("no, keep it",
              []() noexcept {
                platform::log_raw("folder kept");
                app::menu_system().go_back();
              })
      .hint("L: back to the folder, nothing deleted")
      .action("yes, delete it",
              [this]() noexcept {
                (void)delete_folder();
                fill_named();
                if (auto* p = app::menu_system().page(named_page_))
                  p->cursor = 0;
                app::menu_system().go_back();
              })
      .hint("L: delete the folder and everything in it from the SD card")
      .back("return");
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
                        .setting_choice("back up option", backup_kinds, kBackupKindLabels)
                        .indent(2)
                        .hint("autosaves (loading zones, events), hard saves (the save screen), "
                              "or both")
                        .setting_toggle("hard saves numbered", hard_numbered)
                        .indent(2)
                        .hint("each hard save becomes the next \"#008 - <location> - <date>\" "
                              "where new archives go (as archive now); off: dated, with the "
                              "autosaves")
                        .setting_toggle("location in folder name", backup_location)
                        .indent(2)
                        .hint("the dated ones: the save's location after the date, e.g. "
                              "\"<date> - Temple of Time\"")
                        .end_group();
                  })
          .heading("save archives")
          .submenu("manage archives",
                   [&](app::MenuBuilder& mg) {
                     mg.action("named archives",
                               [this]() noexcept {
                                 g_browsing.clear();
                                 fill_named();
                                 auto& ms = app::menu_system();
                                 if (auto* p = ms.page(named_page_))
                                   p->cursor = 0;
                                 ms.goto_page(named_page_);
                               })
                         .gfx_icon(render::gfx_icon::kFolder)
                         .hint("L: open save-archives (archive now's, in folders of your own)")
                         .action("automatic archives",
                                 [this]() noexcept {
                                   fill_automatic();
                                   auto& ms = app::menu_system();
                                   if (auto* p = ms.page(automatic_page_))
                                     p->cursor = 0;
                                   ms.goto_page(automatic_page_);
                                 })
                         .gfx_icon(render::gfx_icon::kFolder)
                         .hint("L: open save-backups (the automatic ones after each save, the "
                               "newest 100)")
                         .back("return")
                         .dynamic_value("",
                                        [this](StringSink& out) noexcept {
                                          FixedString<160> where{};
                                          folder_text(where, archive_folder.view());
                                          out.cat("new archives go to: ", where.view());
                                        })
                         .footer_rows(1);
                   })
          .dynamic_value(
              "archive now",
              [this](StringSink& out) noexcept {
                if (!archive_folder.empty()) {
                  out.cat("to ", archive_folder.view());
                }
              },
              true,
              [this]() noexcept {
                app::ui::open_text_input("archive name", location_name(), kNameMax,
                                         app::core_settings().system_keyboard, [this]() noexcept {
                                           (void)archive_now(platform::sd_fs(),
                                                             app::ui::osk().text());
                                         });
              })
          .hint("name it, then copy the save folder as the game last saved it to save-archives/ "
                "(never deleted)")
          .dynamic_value(
              "next number",
              [this](StringSink& out) noexcept {
                out.cat(static_cast<i64>(next_number(platform::sd_fs())));
              },
              true, {},
              [this](int delta) noexcept {
                set_next_number(next_number(platform::sd_fs()) + delta);
              })
          .indent(2)
          .hint("the next archive's #: one more than the highest so far, then up by one each time")
          .end_group()
          .back("return")
          .dynamic_value("", [this](StringSink& out) noexcept { format_status(out); })
          .footer_rows(1);
      hint_row(save_page_, "automatic save archive",
               "the copies made after each of the game's saves: on, which saves, numbered hard "
               "saves");
      hint_row(save_page_, "manage archives",
               "the archives on the SD card: restore one in place of the game's save, or delete "
               "it");
    });
  });
}

void SaveBackupFeature::on_settings(app::SettingsVisitor& v) noexcept {
  v.visit("save_backups", auto_backup);
  v.visit("save_backup_location", backup_location);
  v.visit("save_backup_kinds", backup_kinds, 0, 2);
  v.visit("save_backup_hard_numbered", hard_numbered);
  v.visit_string("archive_folder", archive_folder);
}

bool SaveBackupFeature::remote_savebackup(std::string_view args, StringSink& out) noexcept {
  const bool mirror = iequals(args, "mirror");
  if (!mirror && !iequals(args, "archive")) {
    out.cat("err: savebackup <mirror|archive>\n");
    return true;
  }
  auto& fs = platform::sd_fs();
  const bool ok =
      mirror ? mirror_now(fs, "save:/", "remote") : archive_now(fs, "remote", "save:/");
  out.cat(mirror ? "savebackup mirror " : "savebackup archive ", ok ? "ok\n" : "failed\n");
  return true;
}

std::span<const app::FeatureVerb> SaveBackupFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("savebackup", &SaveBackupFeature::remote_savebackup)};
  return kVerbs;
}

}  // namespace gz::features
