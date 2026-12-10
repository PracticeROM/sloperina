#include <cassert>
#include <cstdio>
#include <cstring>

#include "fakes/fake_fs.hpp"
#include "features/saves/savebackup.hpp"

using namespace gz;
using namespace gz::features;
using namespace gz::features::caption_abi;

namespace {

u64 g_mgr_words[kCapSize / 8]{};
u64 g_entry_words[12][kCapEntrySize / 8]{};
u64 g_screen_words[0x2C0 / 8]{};
u8* g_mgr = nullptr;
u8* g_entries[12]{};
u64 g_fake_list = 0;

bool g_on_load = false;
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

void put32(void* p, usize off, i32 v) { std::memcpy(static_cast<u8*>(p) + off, &v, 4); }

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
  if (g_empty_clears_mq)
    g_mgr[kCapMqMode] = 0;
  for (int i = 0; i < 12; ++i)
    g_entries[i][0] = 0;
}
void stub_empty_entry(uptr p, i32 idx, bool mq) noexcept {
  assert(p == reinterpret_cast<uptr>(g_entries[idx + (mq ? 6 : 0)]));
  reinterpret_cast<u8*>(p)[0] = 0;
  ++g_entry_calls;
}
void stub_request(uptr p) noexcept {
  assert(p == reinterpret_cast<uptr>(g_mgr));
  ++g_request_calls;
  if (g_reader_avail)
    g_mgr[kCapRequest] |= 1u;
}
uptr stub_find_list() noexcept {
  return g_list_open ? reinterpret_cast<uptr>(g_screen_words) : 0;
}
uptr stub_find_confirm() noexcept {
  return g_confirm_open ? reinterpret_cast<uptr>(g_screen_words) : 0;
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
bool stub_on_load() noexcept { return g_on_load; }
bool stub_busy() noexcept { return g_busy; }
void stub_notice(std::string_view s) noexcept {
  assert(!s.empty());
  ++g_notices;
}

const CaptionReloadOps kOps = {
    stub_mgr,       stub_mapped,   stub_empty,    stub_empty_entry,
    stub_request,   stub_find_list, stub_find_confirm, stub_hide,
    stub_refresh,   stub_on_load,  stub_busy,     stub_notice,
};

void reset_case(CaptionReloader& cr, bool base_clears_mq, bool mq) {
  std::memset(g_mgr_words, 0, sizeof(g_mgr_words));
  std::memset(g_entry_words, 0, sizeof(g_entry_words));
  std::memset(g_screen_words, 0, sizeof(g_screen_words));
  g_mgr = reinterpret_cast<u8*>(g_mgr_words);
  for (int i = 0; i < 12; ++i) {
    g_entries[i] = reinterpret_cast<u8*>(g_entry_words[i]);
    g_entries[i][0] = kCapEntryDone;
    put32(g_entries[i], kCapEntrySlot, i % 6);
  }
  for (int l = 0; l < 2; ++l) {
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
  g_on_load = false;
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
}

void test_build(bool base_clears_mq, bool mq) {
  CaptionReloader cr;

  // Full reload off load screen.
  reset_case(cr, base_clears_mq, mq);
  cr.request(false, 0);
  cr.tick();
  assert(g_empty_calls == 1 && g_request_calls == 1 && cr.active());
  assert(g_mgr[kCapMqMode] == (mq ? 1 : 0));
  i32 latest = 0;
  std::memcpy(&latest, g_mgr + kCapLatest, 4);
  assert(latest == -1);
  finish_reading(cr);
  assert(g_refresh_calls == 0);

  // In-place load screen reload: hides rows, holds input for HIDE_FRAMES, then refreshes.
  reset_case(cr, base_clears_mq, mq);
  g_on_load = true;
  g_list_open = true;
  cr.request(false, 0);
  cr.tick();
  assert(g_hide_calls == 1 && g_empty_calls == 0 && cr.holding_input());
  for (u32 i = 1; i < kHideFrames; ++i) {
    cr.tick();
    assert(g_empty_calls == 0);
  }
  cr.tick();
  assert(g_empty_calls == 1 && g_mgr[kCapMqMode] == (mq ? 1 : 0));
  finish_reading(cr);
  assert(g_refresh_calls == 1);

  // Partial reload of specific slots (1 and 8).
  reset_case(cr, base_clears_mq, mq);
  cr.request(true, (1u << 1) | (1u << 8));
  cr.tick();
  assert(g_empty_calls == 0 && g_entry_calls == 2 && cr.active());
  assert(g_entries[1][0] == 0 && g_entries[8][0] == 0 && g_entries[0][0] == kCapEntryDone);
  finish_reading(cr);

  // Waits for busy, CAP_STATE, and confirmation dialog.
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
  g_on_load = true;
  g_list_open = true;
  g_confirm_open = true;
  cr.tick();
  assert(g_empty_calls == 0 && g_hide_calls == 0);
  g_confirm_open = false;
  cr.tick();
  assert(g_hide_calls == 1 && cr.holding_input());

  // Reader unavailable retries cleanly.
  reset_case(cr, base_clears_mq, mq);
  g_reader_avail = false;
  cr.request(false, 0);
  cr.tick();
  assert(g_empty_calls == 1 && cr.active());
  g_reader_avail = true;
  cr.tick();
  assert(g_empty_calls == 1 && cr.active());
  finish_reading(cr);

  // Zero changed slots is a no-op.
  reset_case(cr, base_clears_mq, mq);
  cr.request(true, 0);
  cr.tick();
  assert(!cr.active() && g_empty_calls == 0 && g_request_calls == 0);

  // Null manager & timeout cleanup.
  reset_case(cr, base_clears_mq, mq);
  cr.request(false, 0);
  g_mgr = nullptr;
  cr.tick();
  assert(!cr.active() && !cr.holding_input() && g_empty_calls == 0);

  reset_case(cr, base_clears_mq, mq);
  cr.force_reading_frames_for_test(kReloadGiveUpFrames);
  cr.tick();
  assert(!cr.active() && !cr.holding_input());
}

void test_fs_mirror_archive_restore() {
  test::FakeFileSystem fs;
  assert(fs.create_dir("save:/slot_00").has_value());
  assert(fs.write_file("save:/slot_00/caption.sav",
                       {reinterpret_cast<const u8*>("CAP1"), 4})
             .has_value());
  assert(fs.write_file("save:/option.sav", {reinterpret_cast<const u8*>("OPT1"), 4}).has_value());

  SaveBackupFeature sb;
  assert(sb.mirror_now(fs, "save:", "HyruleField"));
  assert(sb.archive_now(fs, "test_run", "save:"));

  // Modify save:/slot_00/caption.sav and option.sav, then restore from archive.
  assert(fs.write_file("save:/slot_00/caption.sav",
                       {reinterpret_cast<const u8*>("CAP2"), 4})
             .has_value());
  assert(fs.write_file("save:/option.sav", {reinterpret_cast<const u8*>("OPT2"), 4}).has_value());

  auto dh = fs.open_dir("ootgz:/sloperinaGZ/save-archives", platform::OpenDirMode::Directories);
  assert(dh.has_value());
  platform::DirEntry e{};
  assert(fs.read_dir(*dh, {&e, 1}).value_or(0) == 1);
  fs.close_dir(*dh);

  FixedString<256> arch_path{};
  auto s = arch_path.sink();
  s.cat("ootgz:/sloperinaGZ/save-archives/", e.name);
  assert(sb.restore_from(fs, arch_path.view(), "save:"));
  assert(sb.caption_reloader().active());

  // Verify caption.sav restored to CAP1, while option.sav remained OPT2.
  u8 out[16]{};
  auto r1 = fs.read_file("save:/slot_00/caption.sav", out);
  assert(r1.has_value() && *r1 == 4 && std::memcmp(out, "CAP1", 4) == 0);
  auto r2 = fs.read_file("save:/option.sav", out);
  assert(r2.has_value() && *r2 == 4 && std::memcmp(out, "OPT2", 4) == 0);
}

}  // namespace

int main() {
  for (int base = 0; base < 2; ++base) {
    for (int mq = 0; mq < 2; ++mq)
      test_build(base != 0, mq != 0);
  }
  test_fs_mirror_archive_restore();
  std::printf("test_save_caption_reload: all checks passed\n");
  return 0;
}
