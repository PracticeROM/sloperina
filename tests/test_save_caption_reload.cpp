// The save caption reload controller with modelled game and UI callbacks, then the save copies
// (mirror, archive, restore) on a fake file system.
#include <cassert>
#include <cstdio>
#include <cstring>

#include "fakes/fake_fs.hpp"
#include "features/saves/savebackup.hpp"
#include "platform/input.hpp"

using namespace gz;
using namespace gz::features;
using namespace gz::features::caption_abi;

namespace {

u64 g_mgr_words[kCapSize / 8]{};
u64 g_entry_words[12][kCapEntrySize / 8]{};
u64 g_screen_words[0x2C0 / 8]{};
u8* g_mgr = nullptr;
u8* g_entries[12]{};  // as the game sorts them: list position, not slot order
u64 g_fake_list = 0;

u32 g_screen = menu_screen::kNone;
bool g_busy = false;
bool g_list_open = false;
bool g_confirm_open = false;
bool g_reader_avail = true;
bool g_empty_clears_mq = false;

int g_empty_calls = 0;
int g_entry_calls = 0;
int g_request_calls = 0;
int g_hide_calls = 0;
int g_refresh_calls = 0;
int g_notices = 0;
const char* g_last_notice = "";

// The slot held by the entry at each list position: the newest save first, so not slot order.
constexpr i32 kSlotAt[6] = {2, 0, 5, 1, 4, 3};

void put32(void* p, usize off, i32 v) { std::memcpy(static_cast<u8*>(p) + off, &v, 4); }
i32 get32(const void* p, usize off) {
  i32 v = 0;
  std::memcpy(&v, static_cast<const u8*>(p) + off, 4);
  return v;
}

// The entry holding slot_NN.
u8* entry_of(int slot) {
  for (int i = 0; i < 6; ++i) {
    u8* e = g_entries[(slot >= 6 ? 6 : 0) + i];
    if (get32(e, kCapEntrySlot) == slot % 6)
      return e;
  }
  return nullptr;
}

bool stub_true() noexcept { return true; }
uptr stub_mgr() noexcept { return reinterpret_cast<uptr>(g_mgr); }
bool stub_mapped(uptr a, usize n) noexcept {
  const struct {
    uptr base;
    usize len;
  } areas[] = {
      {reinterpret_cast<uptr>(g_mgr_words), sizeof(g_mgr_words)},
      {reinterpret_cast<uptr>(g_entry_words), sizeof(g_entry_words)},
      {reinterpret_cast<uptr>(g_entries), sizeof(g_entries)},
      {reinterpret_cast<uptr>(g_screen_words), sizeof(g_screen_words)},
  };
  for (const auto& ar : areas) {
    if (a >= ar.base && a + n <= ar.base + ar.len)
      return true;
  }
  return false;
}
void stub_empty(uptr p) noexcept {
  assert(p == reinterpret_cast<uptr>(g_mgr));
  ++g_empty_calls;
  g_mgr[kCapState] = 0;
  if (g_empty_clears_mq)  // as the 1.0.0 routine does
    g_mgr[kCapMqMode] = 0;
  for (int i = 0; i < 12; ++i)
    g_entries[i][0] = 0;
}
void stub_empty_entry(uptr p, i32 idx, bool mq) noexcept {
  assert(p == reinterpret_cast<uptr>(entry_of(idx + (mq ? 6 : 0))));
  reinterpret_cast<u8*>(p)[0] = 0;
  ++g_entry_calls;
}
void stub_request(uptr p) noexcept {
  assert(p == reinterpret_cast<uptr>(g_mgr));
  ++g_request_calls;
  if (g_reader_avail)
    g_mgr[kCapRequest] |= 1u;
}
uptr stub_find_list() noexcept { return g_list_open ? reinterpret_cast<uptr>(g_screen_words) : 0; }
uptr stub_find_confirm() noexcept {
  return g_confirm_open ? reinterpret_cast<uptr>(g_screen_words) + 8 : 0;
}
void stub_hide(uptr p) noexcept {
  assert(p == reinterpret_cast<uptr>(&g_fake_list));
  ++g_hide_calls;
}
bool stub_refresh() noexcept {
  assert(g_mgr[kCapState] == kCapLoaded);
  ++g_refresh_calls;
  return true;
}
u32 stub_screen() noexcept { return g_screen; }
bool stub_busy() noexcept { return g_busy; }
void stub_notice(std::string_view s) noexcept {
  assert(!s.empty());
  g_last_notice = s.data();
  ++g_notices;
}
void stub_log(const char*, ...) noexcept {}

const CaptionReloadOps kOps = {
    .has_caption_mgr = stub_true,
    .has_empty_entry = stub_true,
    .has_load_list = stub_true,
    .caption_mgr = stub_mgr,
    .is_mapped = stub_mapped,
    .caption_empty = stub_empty,
    .caption_empty_entry = stub_empty_entry,
    .caption_request = stub_request,
    .find_load_list = stub_find_list,
    .find_confirm = stub_find_confirm,
    .hide_load_rows = stub_hide,
    .refresh_load_list = stub_refresh,
    .menu_screen = stub_screen,
    .copy_busy = stub_busy,
    .notice = stub_notice,
    .log = stub_log,
};

void reset_case(CaptionReloader& cr, bool base_clears_mq, bool mq) {
  std::memset(g_mgr_words, 0, sizeof(g_mgr_words));
  std::memset(g_entry_words, 0, sizeof(g_entry_words));
  std::memset(g_screen_words, 0, sizeof(g_screen_words));
  g_mgr = reinterpret_cast<u8*>(g_mgr_words);
  for (int l = 0; l < 2; ++l) {
    for (int i = 0; i < 6; ++i) {
      u8* e = reinterpret_cast<u8*>(g_entry_words[l * 6 + i]);
      g_entries[l * 6 + i] = e;
      e[0] = kCapEntryDone;
      put32(e, kCapEntrySlot, kSlotAt[(i + l) % 6]);
    }
    put32(g_mgr, l ? kCapListN1 : kCapListN0, 6);
    const uptr p = reinterpret_cast<uptr>(&g_entries[l * 6]);
    std::memcpy(g_mgr + (l ? kCapList1 : kCapList0), &p, 8);
  }
  g_mgr[kCapState] = kCapLoaded;
  g_mgr[kCapMqMode] = mq ? 1 : 0;
  const uptr list = reinterpret_cast<uptr>(&g_fake_list);
  std::memcpy(reinterpret_cast<u8*>(g_screen_words) + kLoadListList, &list, 8);

  cr.reset();
  cr.set_ops(&kOps);
  g_screen = menu_screen::kNone;
  g_busy = false;
  g_list_open = false;
  g_confirm_open = false;
  g_reader_avail = true;
  g_empty_clears_mq = base_clears_mq;
  g_empty_calls = g_entry_calls = g_request_calls = g_hide_calls = g_refresh_calls = g_notices = 0;
}

void finish_reading(CaptionReloader& cr) {
  for (int i = 0; i < 12; ++i)
    g_entries[i][0] = kCapEntryDone;
  g_mgr[kCapState] = kCapLoaded;
  g_mgr[kCapRequest] = 0;
  cr.tick();
  assert(!cr.active() && !cr.holding_input() && g_notices == 1);
  assert(std::strcmp(g_last_notice, "the game's Load list now shows the restored save") == 0);
}

void test_build(bool base_clears_mq, bool mq) {
  CaptionReloader cr;

  // Full reload with no screen up: emptied, asked, read.
  reset_case(cr, base_clears_mq, mq);
  cr.request(false, 0);
  cr.tick();
  assert(g_empty_calls == 1 && g_request_calls == 1 && cr.step() == CaptionReloader::Step::Reading);
  assert(g_mgr[kCapMqMode] == (mq ? 1 : 0));
  assert(get32(g_mgr, kCapLatest) == -1);
  finish_reading(cr);
  assert(g_refresh_calls == 0);

  // The Load list open: its rows hidden, input held for kHideFrames, then read and refreshed.
  reset_case(cr, base_clears_mq, mq);
  g_screen = menu_screen::kLoad;
  g_list_open = true;
  cr.request(false, 0);
  cr.tick();
  assert(g_hide_calls == 1 && g_empty_calls == 0 && cr.holding_input());
  for (u32 i = 1; i < kHideFrames; ++i) {
    cr.tick();
    assert(g_empty_calls == 0);  // the old pictures still drawn
  }
  cr.tick();
  assert(g_empty_calls == 1 && cr.step() == CaptionReloader::Step::Reading);
  assert(g_mgr[kCapMqMode] == (mq ? 1 : 0));
  finish_reading(cr);
  assert(g_refresh_calls == 1);

  // Partial: slot_01 and slot_08, found by the slot each entry holds, not by list position.
  reset_case(cr, base_clears_mq, mq);
  cr.request(true, (1u << 1) | (1u << 8));
  cr.tick();
  assert(g_empty_calls == 0 && g_entry_calls == 2 && g_request_calls == 0);
  assert(cr.step() == CaptionReloader::Step::Reading);
  assert(entry_of(1)[0] == 0 && entry_of(8)[0] == 0);
  for (int slot = 0; slot < 12; ++slot)
    if (slot != 1 && slot != 8)
      assert(entry_of(slot)[0] == kCapEntryDone);
  assert(g_entries[1][0] == kCapEntryDone);  // list position 1 holds slot_00
  assert(g_mgr[kCapState] == 1 && (g_mgr[kCapRequest] & 1u) && g_mgr[kCapExists] == 0);
  assert(get32(g_mgr, kCapLatest) == -1 && g_mgr[kCapMqMode] == (mq ? 1 : 0));
  finish_reading(cr);

  // A changed slot with no entry: the whole list instead.
  reset_case(cr, base_clears_mq, mq);
  put32(g_entries[3], kCapEntrySlot, 9);
  cr.request(true, 1u << 1);
  cr.tick();
  assert(g_entry_calls == 0 && g_empty_calls == 1 && g_request_calls == 1);
  finish_reading(cr);

  // Waits: a save being copied, captions not settled, an entry not done, "Load this save?".
  reset_case(cr, base_clears_mq, mq);
  cr.request(false, 0);
  g_busy = true;
  cr.tick();
  assert(g_empty_calls == 0);
  g_busy = false;
  g_mgr[kCapState] = 3;
  cr.tick();
  assert(g_empty_calls == 0);
  g_mgr[kCapState] = kCapLoaded;
  g_entries[4][0] = 2;
  cr.tick();
  assert(g_empty_calls == 0);
  g_entries[4][0] = kCapEntryDone;
  g_screen = menu_screen::kLoad;
  g_list_open = true;
  g_confirm_open = true;
  cr.tick();
  assert(g_empty_calls == 0 && g_hide_calls == 0);
  g_confirm_open = false;
  cr.tick();
  assert(g_hide_calls == 1 && cr.holding_input());

  // Waits under every screen that draws the captions: Save, Loading, game over, and a Load screen
  // whose list isn't found; goes on once it has closed.
  const u32 waiting_screens[] = {menu_screen::kSave, menu_screen::kLoading,
                                 menu_screen::kGameOver, menu_screen::kLoad};
  for (const u32 screen : waiting_screens) {
    reset_case(cr, base_clears_mq, mq);
    g_screen = screen;
    cr.request(false, 0);
    for (int i = 0; i < 100; ++i)
      cr.tick();
    assert(g_empty_calls == 0 && g_entry_calls == 0 && g_hide_calls == 0 && !cr.holding_input());
    assert(cr.step() == CaptionReloader::Step::Waiting);
    g_screen = menu_screen::kNone;
    cr.tick();
    assert(g_empty_calls == 1);
    finish_reading(cr);
  }

  // State 0 counts as settled.
  reset_case(cr, base_clears_mq, mq);
  g_mgr[kCapState] = 0;
  cr.request(false, 0);
  cr.tick();
  assert(g_empty_calls == 1 && cr.step() == CaptionReloader::Step::Reading);
  finish_reading(cr);

  // The reader busy: asked again each frame until it takes the request.
  reset_case(cr, base_clears_mq, mq);
  g_reader_avail = false;
  cr.request(false, 0);
  cr.tick();
  assert(cr.step() == CaptionReloader::Step::Asking && g_empty_calls == 1);
  g_reader_avail = true;
  cr.tick();
  assert(cr.step() == CaptionReloader::Step::Reading && g_empty_calls == 1);
  finish_reading(cr);

  // Done only once every entry is done, not when the request bit clears.
  reset_case(cr, base_clears_mq, mq);
  cr.request(false, 0);
  cr.tick();
  g_mgr[kCapState] = kCapLoaded;
  g_mgr[kCapRequest] = 0;
  cr.tick();
  assert(cr.active());
  finish_reading(cr);

  // Nothing changed: no reading.
  reset_case(cr, base_clears_mq, mq);
  cr.request(true, 0);
  cr.tick();
  assert(!cr.active() && g_empty_calls == 0 && g_request_calls == 0 && g_notices == 0);

  // No CaptionMgr: stops, input released, the restart notice.
  reset_case(cr, base_clears_mq, mq);
  cr.request(false, 0);
  g_mgr = nullptr;
  cr.tick();
  assert(!cr.active() && !cr.holding_input() && g_empty_calls == 0 && g_notices == 1);

  // A reader that never takes the request: given up 30 s after asking, input released.
  reset_case(cr, base_clears_mq, mq);
  g_screen = menu_screen::kLoad;
  g_list_open = true;
  g_reader_avail = false;
  cr.request(false, 0);
  for (u32 i = 0; i < kHideFrames + 1; ++i)
    cr.tick();
  assert(cr.step() == CaptionReloader::Step::Asking && cr.holding_input());
  for (u32 i = 0; i < kReloadGiveUpFrames + 1 && cr.active(); ++i)
    cr.tick();
  assert(!cr.active() && !cr.holding_input() && g_notices == 1);
  assert(std::strcmp(g_last_notice,
                     "restart the game to see the restored save in its Load screen") == 0);

  reset_case(cr, base_clears_mq, mq);
  cr.force_reading_frames_for_test(kReloadGiveUpFrames);
  cr.tick();
  assert(!cr.active() && !cr.holding_input());
}

u32 g_commits = 0;
u32 commit_ok(const char* mount) noexcept {
  assert(std::strcmp(mount, "save") == 0);
  ++g_commits;
  return 0;
}
u32 commit_fails(const char*) noexcept { return 0x1234; }

void first_dir(test::FakeFileSystem& fs, std::string_view dir, FixedString<256>& out) {
  auto dh = fs.open_dir(dir, platform::OpenDirMode::Directories);
  assert(dh.has_value());
  platform::DirEntry e{};
  assert(fs.read_dir(*dh, {&e, 1}).value_or(0) == 1);
  fs.close_dir(*dh);
  out.clear();
  out.cat(dir, '/', e.name_view());
}

void put(test::FakeFileSystem& fs, std::string_view path, const char* text) {
  assert(fs.write_file(path, {reinterpret_cast<const u8*>(text), std::strlen(text)}).has_value());
}

void test_fs_mirror_archive_restore() {
  test::FakeFileSystem fs;
  assert(fs.mount());
  assert(fs.create_dir("save:/slot_00").has_value());
  assert(fs.create_dir("save:/slot_01").has_value());
  put(fs, "save:/slot_00/caption.sav", "CAP1");
  put(fs, "save:/slot_01/caption.sav", "CAPB");
  put(fs, "save:/slot_00/option.sav", "IN-SLOT");
  put(fs, "save:/option.sav", "OPT1");

  SaveBackupFeature sb;
  CaptionReloader& cr = sb.caption_reloader();
  CaptionReloader models;
  reset_case(models, false, false);
  cr.set_ops(&kOps);
  sb.set_commit_for_test(commit_ok);
  assert(sb.mirror_now(fs, "save", "HyruleField"));
  assert(sb.archive_now(fs, "test_run", "save"));

  // The save changes, then the archive is put back: the options stay as they are.
  put(fs, "save:/slot_00/caption.sav", "CAP2");
  put(fs, "save:/slot_00/option.sav", "CHANGED");
  put(fs, "save:/option.sav", "OPT2");
  FixedString<256> arch{};
  first_dir(fs, "ootgz:/sloperinaGZ/save-archives", arch);
  assert(arch.view().find("#001 - test_run") != std::string_view::npos);
  g_commits = 0;
  assert(sb.restore_from(fs, arch.view(), "save"));
  assert(g_commits == 3);  // one per file copied
  assert(cr.active());

  u8 out[16]{};
  auto r1 = fs.read_file("save:/slot_00/caption.sav", out);
  assert(r1.has_value() && *r1 == 4 && std::memcmp(out, "CAP1", 4) == 0);
  auto r2 = fs.read_file("save:/option.sav", out);
  assert(r2.has_value() && *r2 == 4 && std::memcmp(out, "OPT2", 4) == 0);
  // Only the top level's option.sav is left alone.
  auto r3 = fs.read_file("save:/slot_00/option.sav", out);
  assert(r3.has_value() && *r3 == 7 && std::memcmp(out, "IN-SLOT", 7) == 0);

  // Only slot_00's caption changed: a partial reload of that slot.
  cr.tick();
  assert(g_entry_calls == 1 && g_empty_calls == 0 && entry_of(0)[0] == 0);

  // A commit that fails fails the restore; what was written is read again (all of it).
  sb.set_commit_for_test(commit_fails);
  cr.reset();
  cr.set_ops(&kOps);
  assert(!sb.restore_from(fs, arch.view(), "save"));
  assert(cr.active());

  // An empty archive restores nothing and reads nothing again.
  sb.set_commit_for_test(commit_ok);
  assert(fs.create_dir("ootgz:/sloperinaGZ/save-archives/#009 - empty").has_value());
  cr.reset();
  cr.set_ops(&kOps);
  assert(!sb.restore_from(fs, "ootgz:/sloperinaGZ/save-archives/#009 - empty", "save"));
  assert(!cr.active());
}

// The game's controller is held while the open Load list is read again, and let go after: the
// arbitrator's flag follows the reloader's, every way out included.
void test_feature_holds_input() {
  SaveBackupFeature sb;
  CaptionReloader& cr = sb.caption_reloader();
  platform::InputArbitrator arb;
  reset_case(cr, false, false);
  g_screen = menu_screen::kLoad;
  g_list_open = true;
  g_reader_avail = false;
  cr.request(false, 0);
  for (u32 i = 0; i < kHideFrames + 1; ++i)
    cr.tick();
  sb.on_input(arb);
  assert(cr.holding_input() && arb.hold_game);
  for (u32 i = 0; i < kReloadGiveUpFrames + 1 && cr.active(); ++i)
    cr.tick();
  sb.on_input(arb);
  assert(!cr.holding_input() && !arb.hold_game);

  // Asked again while the open list is being read, then the list can't be refreshed in place any
  // more ("Load this save?" over it): the hold still ends when the reload gives up.
  reset_case(cr, false, false);
  g_screen = menu_screen::kLoad;
  g_list_open = true;
  g_confirm_open = false;
  g_reader_avail = false;
  cr.request(false, 0);
  for (u32 i = 0; i < kHideFrames + 1; ++i)
    cr.tick();
  assert(cr.holding_input());
  cr.request(false, 0);
  g_confirm_open = true;
  for (u32 i = 0; i < kReloadGiveUpFrames + 1 && cr.active(); ++i)
    cr.tick();
  sb.on_input(arb);
  assert(!cr.active() && !cr.holding_input() && !arb.hold_game);
  g_confirm_open = false;
}

void test_archive_folder() {
  SaveBackupFeature sb;
  sb.set_archive_folder("runs/any%");
  assert(sb.archive_folder() == "runs/any%");
  sb.set_archive_folder("runs/../x");
  assert(sb.archive_folder().empty());
  sb.set_archive_folder("#007 - a");
  assert(sb.archive_folder().empty());
  sb.set_archive_folder("a/");
  assert(sb.archive_folder().empty());
  char deep[SaveBackupFeature::kFolderLen];
  std::memset(deep, 'a', sizeof(deep));
  sb.set_archive_folder({deep, SaveBackupFeature::kFolderLen - 1});
  assert(sb.archive_folder().size() == SaveBackupFeature::kFolderLen - 1);
  sb.set_archive_folder({deep, SaveBackupFeature::kFolderLen});
  assert(sb.archive_folder().empty());
}

}  // namespace

int main() {
  for (int base = 0; base < 2; ++base) {
    for (int mq = 0; mq < 2; ++mq)
      test_build(base != 0, mq != 0);
  }
  test_fs_mirror_archive_restore();
  test_archive_folder();
  test_feature_holds_input();
  std::printf("test_save_caption_reload: all checks passed\n");
  return 0;
}
