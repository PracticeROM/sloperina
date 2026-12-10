#include "game/game_patch.hpp"

#include <array>
#include <atomic>
#include <cstring>

#include "core/binary.hpp"
#include "core/containers.hpp"
#include "game/romfs.hpp"
#include "platform/fs.hpp"
#include "platform/got.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"
#include "platform/nn_sdk.hpp"

namespace gz::game {

namespace {

constexpr usize kStoredBlockMax = 128 * 1024;
constexpr usize kSearchBytesPerFrame = 8 * 1024 * 1024;
constexpr usize kOpenSlots = 4;

constinit FixedVec<GamePatch*, kMaxGamePatches> g_patches{};

constinit bool g_hooked = false;
constinit bool g_searching = false;
constinit uptr g_search_at = 0;
constinit uptr g_search_end = 0;
constinit uptr g_region_start = 0;
constinit uptr g_region_end = 0;
constinit usize g_search_max_region = 0;
constinit usize g_search_read = 0;
constinit i32 g_search_changes = 0;

using OpenFn = u32 (*)(nn::fs::FileHandle*, const char*, int);
using CloseFn = void (*)(nn::fs::FileHandle);
using GetSizeFn = u32 (*)(i64*, nn::fs::FileHandle);
using ReadFn = u32 (*)(nn::fs::FileHandle, i64, void*, usize);
using ReadNFn = u32 (*)(usize*, nn::fs::FileHandle, i64, void*, usize);
using ReadOptFn = u32 (*)(usize*, nn::fs::FileHandle, i64, void*, usize, const void*);

enum FsHookIdx : usize {
  kHookOpen = 0,
  kHookClose = 1,
  kHookSize = 2,
  kHookRead = 3,
  kHookReadN = 4,
  kHookReadOpt = 5,
  kHookCount = 6,
};

constexpr std::array<std::string_view, kHookCount> kFsSymNames = {
    "_ZN2nn2fs8OpenFileEPNS0_10FileHandleEPKci",
    "_ZN2nn2fs9CloseFileENS0_10FileHandleE",
    "_ZN2nn2fs11GetFileSizeEPlNS0_10FileHandleE",
    "_ZN2nn2fs8ReadFileENS0_10FileHandleElPvm",
    "_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvm",
    "_ZN2nn2fs8ReadFileEPmNS0_10FileHandleElPvmRKNS0_10ReadOptionE",
};

constinit std::array<void*, kHookCount> g_fs_next{};

// A game file opened with patches applied: `frame` (claimed first, by compare-exchange) holds the
// patched bytes served for `handle` (published last).
struct OpenPatchSlot {
  std::atomic<void*> handle{nullptr};
  std::atomic<u8*> frame{nullptr};
  usize size = 0;
};

constinit std::array<OpenPatchSlot, kOpenSlots> g_slots{};

void mark_read(std::string_view path) noexcept {
  for (GamePatch* p : g_patches) {
    if (!p->read && p->file == path)
      p->read = true;
  }
}

bool any_on_for(std::string_view path) noexcept {
  for (const GamePatch* p : g_patches) {
    if (p->on && p->file == path)
      return true;
  }
  return false;
}

GameBuf build_changed_frame(std::string_view path) noexcept {
  if (!any_on_for(path))
    return {};
  GameBuf data = romfs_read_zs(path);
  if (!data) {
    platform::log_printf("game files: can't read %.*s", static_cast<int>(path.size()), path.data());
    return {};
  }
  i32 changes = 0;
  for (GamePatch* p : g_patches) {
    if (!p->on || !p->fix || p->file != path)
      continue;
    std::span<u8> target = data.span();
    if (!p->member.empty()) {
      auto mem_slice = sarc_find_member(data.span(), p->member);
      if (mem_slice.empty())
        continue;
      const usize off = static_cast<usize>(mem_slice.data() - data.data());
      target = data.span().subspan(off, mem_slice.size());
    }
    const i32 n = p->fix(*p, target, true);
    if (n > 0)
      changes += n;
  }
  if (changes <= 0)
    return {};
  GameBuf frame = game_patch_stored_frame(data.span());
  platform::log_printf("game files: %.*s read with %d change(s)%s", static_cast<int>(path.size()),
                       path.data(), changes, !frame ? " (out of memory)" : "");
  return frame;
}

isize find_slot(nn::fs::FileHandle fh) noexcept {
  if (!fh.handle)
    return -1;
  for (usize i = 0; i < kOpenSlots; ++i) {
    if (g_slots[i].handle.load(std::memory_order_acquire) == fh.handle)
      return static_cast<isize>(i);
  }
  return -1;
}

usize serve_slot(usize idx, i64 at, void* buf, usize size) noexcept {
  if (at < 0 || static_cast<usize>(at) >= g_slots[idx].size)
    return 0;
  usize n = g_slots[idx].size - static_cast<usize>(at);
  if (n > size)
    n = size;
  memcpy(buf, g_slots[idx].frame.load(std::memory_order_acquire) + static_cast<usize>(at), n);
  return n;
}

u32 wrap_open(nn::fs::FileHandle* out, const char* path, int mode) {
  const u32 r = reinterpret_cast<OpenFn>(g_fs_next[kHookOpen])(out, path, mode);
  if (r != 0 || !path)
    return r;
  const std::string_view psv(path, strlen(path));
  mark_read(psv);
  if (!any_on_for(psv))
    return r;
  GameBuf frame = build_changed_frame(psv);
  if (!frame)
    return r;

  const usize fsize = frame.size();
  u8* raw = frame.release();
  for (usize i = 0; i < kOpenSlots; ++i) {
    u8* empty = nullptr;
    if (!g_slots[i].frame.compare_exchange_strong(empty, raw, std::memory_order_acq_rel,
                                                  std::memory_order_relaxed)) {
      continue;
    }
    g_slots[i].size = fsize;
    g_slots[i].handle.store(out->handle, std::memory_order_release);
    return r;
  }
  free(raw);
  return r;
}

void wrap_close(nn::fs::FileHandle fh) {
  const isize i = find_slot(fh);
  if (i >= 0) {
    const auto idx = static_cast<usize>(i);
    u8* frame = g_slots[idx].frame.load(std::memory_order_acquire);
    const usize sz = g_slots[idx].size;
    g_slots[idx].handle.store(nullptr, std::memory_order_release);
    if (frame && sz > 0)
      memset(frame, 0, sz);  // avoid leaving stale copies for anchor scans
    g_slots[idx].size = 0;
    g_slots[idx].frame.store(nullptr, std::memory_order_release);
    free(frame);
  }
  reinterpret_cast<CloseFn>(g_fs_next[kHookClose])(fh);
}

u32 wrap_size(i64* out, nn::fs::FileHandle fh) {
  const isize i = find_slot(fh);
  if (i < 0)
    return reinterpret_cast<GetSizeFn>(g_fs_next[kHookSize])(out, fh);
  *out = static_cast<i64>(g_slots[static_cast<usize>(i)].size);
  return 0;
}

u32 wrap_read(nn::fs::FileHandle fh, i64 at, void* buf, usize size) {
  const isize i = find_slot(fh);
  if (i < 0)
    return reinterpret_cast<ReadFn>(g_fs_next[kHookRead])(fh, at, buf, size);
  (void)serve_slot(static_cast<usize>(i), at, buf, size);
  return 0;
}

u32 wrap_read_n(usize* n, nn::fs::FileHandle fh, i64 at, void* buf, usize size) {
  const isize i = find_slot(fh);
  if (i < 0)
    return reinterpret_cast<ReadNFn>(g_fs_next[kHookReadN])(n, fh, at, buf, size);
  *n = serve_slot(static_cast<usize>(i), at, buf, size);
  return 0;
}

u32 wrap_read_opt(usize* n, nn::fs::FileHandle fh, i64 at, void* buf, usize size,
                  const void* opt) {
  const isize i = find_slot(fh);
  if (i < 0)
    return reinterpret_cast<ReadOptFn>(g_fs_next[kHookReadOpt])(n, fh, at, buf, size, opt);
  *n = serve_slot(static_cast<usize>(i), at, buf, size);
  return 0;
}

void compute_window(const GamePatch& p, uptr hit, uptr lo_limit, uptr hi_limit, uptr& lo,
                    uptr& hi) noexcept {
  lo = (hit - lo_limit > p.before) ? (hit - p.before) : lo_limit;
  hi = (hi_limit - hit > p.after) ? (hit + p.after) : hi_limit;
}

void remember_hit(GamePatch& p, uptr hit) noexcept {
  isize free_idx = -1;
  for (usize k = 0; k < p.known.size(); ++k) {
    if (p.known[k] == hit)
      return;
    if (p.known[k] == 0 && free_idx < 0)
      free_idx = static_cast<isize>(k);
  }
  p.known[free_idx >= 0 ? static_cast<usize>(free_idx) : 0] = hit;
}

i32 fix_known(GamePatch& p) noexcept {
  if (!p.fix)
    return 0;
  i32 changes = 0;
  for (uptr& hit : p.known) {
    if (!hit)
      continue;
    const auto region = platform::region_at(hit);
    if (!region || !region->perm.has(platform::MemPerm::ReadWrite)) {
      hit = 0;
      continue;
    }
    uptr lo = 0, hi = 0;
    compute_window(p, hit, region->base, region->end(), lo, hi);
    const i32 n = p.fix(p, platform::span_at(lo, hi - lo), p.on);
    if (n < 0)
      hit = 0;
    else
      changes += n;
  }
  return changes;
}

void start_search() noexcept {
  const auto aslr = platform::aslr_region();
  if (!aslr)
    return;
  g_search_at = aslr->base;
  g_search_end = aslr->end();
  g_region_start = g_region_end = g_search_at;
  g_search_max_region = 0;
  for (const GamePatch* p : g_patches) {
    if (!p->anchor)
      continue;
    if (p->max_region == 0) {
      g_search_max_region = 0;
      break;
    }
    if (p->max_region > g_search_max_region)
      g_search_max_region = p->max_region;
  }
  g_search_read = 0;
  g_search_changes = 0;
  g_searching = true;
}

void on_anchor_hit(u32 w, uptr hit) noexcept {
  for (GamePatch* p : g_patches) {
    if (!p->anchor || p->anchor != w || !p->fix)
      continue;
    uptr lo = 0, hi = 0;
    compute_window(*p, hit, g_region_start, g_region_end, lo, hi);
    const i32 n = p->fix(*p, platform::span_at(lo, hi - lo), p->on);
    if (n >= 0) {
      remember_hit(*p, hit);
      g_search_changes += n;
    }
  }
}

void search_step() noexcept {
  usize budget = kSearchBytesPerFrame;
  while (budget > 0 && g_search_at < g_search_end) {
    if (g_search_at >= g_region_end) {
      const auto region = platform::region_at(g_search_at);
      if (!region) {
        g_search_at = g_search_end;
        break;
      }
      g_region_start = region->base;
      g_region_end = region->end();
      if (g_region_end <= g_search_at || !region->perm.has(platform::MemPerm::ReadWrite) ||
          (g_search_max_region != 0 && region->size > g_search_max_region)) {
        g_search_at = (g_region_end > g_search_at) ? g_region_end : g_search_end;
        continue;
      }
    }
    uptr stop = (g_region_end < g_search_end) ? g_region_end : g_search_end;
    if (stop - g_search_at > budget)
      stop = g_search_at + budget;
    budget -= stop - g_search_at;
    g_search_read += stop - g_search_at;
    for (uptr p = (g_search_at + 7u) & ~static_cast<uptr>(7u); p + 8 <= stop; p += 8) {
      const u64 w = *reinterpret_cast<const volatile u64*>(p);
      for (const GamePatch* patch : g_patches) {
        const u32 a = patch->anchor;
        if (a && static_cast<u32>(w) == a)
          on_anchor_hit(a, p);
        if (a && static_cast<u32>(w >> 32) == a)
          on_anchor_hit(a, p + 4);
      }
    }
    g_search_at = stop;
  }
  if (g_search_at >= g_search_end) {
    g_searching = false;
    platform::log_printf("game files: kept copies searched (%lu MiB), %d change(s)",
                         static_cast<unsigned long>(g_search_read >> 20), g_search_changes);
  }
}

}  // namespace

GameBuf game_patch_stored_frame(std::span<const u8> data) noexcept {
  const usize size = data.size();
  const usize blocks = size ? (size + kStoredBlockMax - 1) / kStoredBlockMax : 1;
  const usize total = 4 + 1 + 8 + blocks * 3 + size;
  auto buf = GameBuf::alloc(total, 16);
  if (!buf)
    return {};

  constexpr std::array<u8, 5> kFrameHeader = {
      0x28, 0xB5, 0x2F, 0xFD,  // zstd magic
      0xE0,                    // single segment, 8-byte content size, no dictionary, no checksum
  };
  BinaryWriter w(buf.span());
  (void)w.write_bytes(kFrameHeader);
  (void)w.write_le<u64>(size);
  usize done = 0;
  do {
    const usize n = (size - done < kStoredBlockMax) ? (size - done) : kStoredBlockMax;
    const u32 header = (static_cast<u32>(n) << 3) | (done + n == size ? 1u : 0u);
    const std::array<u8, 3> block = {static_cast<u8>(header), static_cast<u8>(header >> 8),
                                     static_cast<u8>(header >> 16)};
    (void)w.write_bytes(block);
    (void)w.write_bytes(data.subspan(done, n));
    done += n;
  } while (done < size);

  return buf;
}

const char* game_patch_hook_game(uptr main_base) noexcept {
  const uptr sdk = platform::sdk_module();
  if (!sdk)
    return "game files: the sdk module wasn't found";

  std::array<void*, kHookCount> fns{};
  for (usize i = 0; i < kHookCount; ++i) {
    fns[i] = platform::got_export(sdk, kFsSymNames[i]);
    if (!fns[i])
      return "game files: an nn::fs function wasn't found";
  }

  const std::array<void*, kHookCount> wraps = {
      reinterpret_cast<void*>(&wrap_open),   reinterpret_cast<void*>(&wrap_close),
      reinterpret_cast<void*>(&wrap_size),   reinterpret_cast<void*>(&wrap_read),
      reinterpret_cast<void*>(&wrap_read_n), reinterpret_cast<void*>(&wrap_read_opt),
  };

  for (usize i = 0; i < kHookCount; ++i) {
    if (const char* err =
            platform::got_hook(main_base, kFsSymNames[i], wraps[i], fns[i], &g_fs_next[i])) {
      return err;
    }
  }
  g_hooked = true;
  return nullptr;
}

bool game_patch_available() noexcept { return g_hooked; }

bool game_patch_add(GamePatch* patch) noexcept {
  return patch && g_patches.push_back(patch);
}

void game_patch_set(GamePatch* patch, bool on) noexcept {
  if (!patch || patch->on == on)
    return;
  patch->on = on;
  if (!patch->anchor || !patch->read)
    return;
  const i32 changes = fix_known(*patch);
  if (changes > 0) {
    platform::log_printf("game files: %.*s: %d change(s) in the copies found before",
                         static_cast<int>(patch->file.size()), patch->file.data(), changes);
  }
  start_search();
}

bool game_patch_searching() noexcept { return g_searching; }

void game_patch_frame() noexcept {
  if (g_searching)
    search_step();
}

}  // namespace gz::game
