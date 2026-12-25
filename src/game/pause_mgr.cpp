#include "game/pause_mgr.hpp"

#include <algorithm>
#include <atomic>

#include "core/hash.hpp"
#include "game/env.hpp"
#include "game/offsets.hpp"

namespace gz::game {

namespace {

constexpr usize kNumPauseTypes = 20;
constexpr u32 kCountFlag = 0x80000000u;
constexpr u32 kFreezeViewBit = 0x2u;

constinit bool g_frozen = false;
constinit std::array<u32, 3> g_saved_freeze_masks{};

struct PauseTable {
  platform::GamePtr<void> mgr;
  platform::GamePtr<void> entries;
};

// The field of the table entry at `base`.
template <typename T>
std::optional<T> entry_read(platform::GamePtr<void> entries, u32 base, Field<T> f) noexcept {
  return to_optional(entries.read_at<T>(base + f.off));
}
template <typename T>
platform::GamePtr<T> entry_ptr(platform::GamePtr<void> entries, u32 base, Field<T> f) noexcept {
  return entries.at_offset<T>(base + f.off);
}

std::optional<PauseTable> locate_table() noexcept {
  const auto& env = active_env();
  if (!env)
    return std::nullopt;
  auto mgr_addr = env.main_ptr<uptr>(env.build->pause_mgr_ptr).read();
  if (!mgr_addr.has_value() || *mgr_addr == 0 || (*mgr_addr & 7u) != 0)
    return std::nullopt;

  auto mgr = env.ptr<void>(*mgr_addr);
  auto count = mgr.read_at<u64>(0);
  if (!count.has_value() || *count != kNumPauseTypes)
    return std::nullopt;

  auto table_addr = mgr.read_at<uptr>(8);
  if (!table_addr.has_value() || *table_addr == 0 || (*table_addr & 7u) != 0)
    return std::nullopt;

  if (!env.mem->is_mapped(*table_addr, kNumPauseTypes * off::kPauseTypeSize, platform::MemPerm::ReadWrite) ||
      !env.mem->is_mapped(*mgr_addr + off::kPauseMgrMasks, 12, platform::MemPerm::ReadWrite)) {
    return std::nullopt;
  }

  auto entries = env.ptr<void>(*table_addr);
  bool saw_game = false;
  u32 prev_id = 0;
  for (usize i = 0; i < kNumPauseTypes; ++i) {
    auto id = entry_read(entries, static_cast<u32>(i) * off::kPauseTypeSize, off::kPauseTypeId);
    if (!id.has_value())
      return std::nullopt;
    if (i > 0 && *id <= prev_id)
      return std::nullopt;
    prev_id = *id;
    if (*id == kPauseGame)
      saw_game = true;
  }
  if (!saw_game)
    return std::nullopt;

  return PauseTable{mgr, entries};
}

void recompute_masks(const PauseTable& pt) noexcept {
  std::array<u32, 3> combined{0, 0, 0};
  for (usize i = 0; i < kNumPauseTypes; ++i) {
    const u32 base = static_cast<u32>(i) * off::kPauseTypeSize;
    auto cnt = entry_read(pt.entries, base, off::kPauseTypeCount);
    if (!cnt.has_value() || (*cnt & ~kCountFlag) == 0)
      continue;
    if (const auto m = entry_read(pt.entries, base, off::kPauseTypeMasks))
      for (u32 k = 0; k < 3; ++k)
        combined[k] |= (*m)[k];
  }
  for (u32 k = 0; k < 3; ++k)
    (void)pt.mgr.at_offset<u32>(off::kPauseMgrMasks.off + k * 4u).write(combined[k]);
}

std::optional<u32> find_entry_offset(const PauseTable& pt, u32 id) noexcept {
  for (usize i = 0; i < kNumPauseTypes; ++i) {
    const u32 base = static_cast<u32>(i) * off::kPauseTypeSize;
    auto cur = entry_read(pt.entries, base, off::kPauseTypeId);
    if (cur.has_value() && *cur == id)
      return base;
  }
  return std::nullopt;
}

struct PauseEntry {
  PauseTable table;
  u32 off;  // the entry's offset within table.entries
};

std::optional<PauseEntry> locate_entry(u32 id) noexcept {
  auto pt = locate_table();
  if (!pt.has_value())
    return std::nullopt;
  auto off = find_entry_offset(*pt, id);
  if (!off.has_value())
    return std::nullopt;
  return PauseEntry{*pt, *off};
}

}  // namespace

u32 pause_id(std::string_view s) noexcept {
  if (s.empty())
    return 0;
  if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    auto parsed = parse_u64(s, 16);
    if (!parsed.has_value() || *parsed > 0xFFFFFFFFull)
      return 0;
    return static_cast<u32>(*parsed);
  }
  return murmur3(s);
}

std::optional<i32> pause_count(u32 id) noexcept {
  auto e = locate_entry(id);
  if (!e.has_value())
    return std::nullopt;
  auto raw = entry_read(e->table.entries, e->off, off::kPauseTypeCount);
  if (!raw.has_value())
    return std::nullopt;
  return static_cast<i32>(*raw & ~kCountFlag);
}

bool pause_add(u32 id, i32 delta) noexcept {
  auto e = locate_entry(id);
  if (!e.has_value())
    return false;
  auto p = entry_ptr(e->table.entries, e->off, off::kPauseTypeCount);
  const auto add_to = [delta](u32 was) noexcept {
    const i32 to = static_cast<i32>(was & ~kCountFlag) + delta;
    return (was & kCountFlag) | static_cast<u32>(std::max(to, 0));
  };
  const auto& env = active_env();
  if (env.mem == &platform::safe_mem()) {
    // The game's own requests add atomically too: compare and swap on the count itself (the
    // table was found mapped for writing).
    std::atomic_ref<u32> count(*reinterpret_cast<u32*>(p.addr()));
    u32 was = count.load(std::memory_order_acquire);
    while (!count.compare_exchange_weak(was, add_to(was), std::memory_order_acq_rel,
                                        std::memory_order_acquire)) {
    }
  } else {
    auto cur = p.read();
    if (!cur.has_value() || !p.write(add_to(*cur)).has_value())
      return false;
  }
  recompute_masks(e->table);
  return true;
}

bool pause_set_masks(u32 id, std::array<u32, 3> masks, std::array<u32, 3>* prev_out) noexcept {
  auto e = locate_entry(id);
  if (!e.has_value())
    return false;
  for (u32 k = 0; k < 3; ++k) {
    auto mp = entry_ptr(e->table.entries, e->off, off::kPauseTypeMasks).at_offset<u32>(k * 4u);
    if (prev_out) {
      auto old = mp.read();
      if (!old.has_value())
        return false;
      (*prev_out)[k] = *old;
    }
    if (!mp.write(masks[k]).has_value())
      return false;
  }
  recompute_masks(e->table);
  return true;
}

bool pause_freeze(bool on) noexcept {
  if (on == g_frozen)
    return true;
  auto e = locate_entry(kPauseDebug);
  if (!e.has_value())
    return false;
  if (on) {
    const auto own = entry_read(e->table.entries, e->off, off::kPauseTypeMasks);
    if (!own)
      return false;
    g_saved_freeze_masks = *own;
    const std::array<u32, 3> with{(*own)[0], (*own)[1], (*own)[2] | kFreezeViewBit};
    if (!pause_set_masks(kPauseDebug, with, nullptr))
      return false;
    if (!pause_add(kPauseDebug, 1))
      return false;
  } else {
    (void)pause_add(kPauseDebug, -1);
    (void)pause_set_masks(kPauseDebug, g_saved_freeze_masks, nullptr);
  }
  g_frozen = on;
  return true;
}

void pause_list(StringSink& out) noexcept {
  auto pt = locate_table();
  if (!pt.has_value()) {
    out.cat("the pause manager isn't where this build's offset says\n");
    return;
  }
  const auto& env = active_env();
  for (usize i = 0; i < kNumPauseTypes; ++i) {
    const u32 base = static_cast<u32>(i) * off::kPauseTypeSize;
    FixedString<48> name("?");
    if (auto name_addr = pt->entries.read_at<uptr>(base); name_addr.has_value()) {
      if (auto tmp = env.read_cstr<48>(*name_addr); tmp.has_value() && !tmp->empty())
        name = *tmp;
    }
    const u32 id = entry_read(pt->entries, base, off::kPauseTypeId).value_or(0u);
    const auto m = entry_read(pt->entries, base, off::kPauseTypeMasks).value_or(std::array<u32, 3>{});
    const u32 cnt = entry_read(pt->entries, base, off::kPauseTypeCount).value_or(0u) & ~kCountFlag;

    out.cat(name.view(), " 0x", Hex{id}, " masks ", Hex{m[0], 8}, ' ', Hex{m[1], 8}, ' ', Hex{m[2], 8});
    out.cat(" count ", cnt, '\n');
  }
}

}  // namespace gz::game
