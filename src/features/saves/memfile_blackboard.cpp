#include <array>
#include <cstring>
#include <span>

#include "core/binary.hpp"
#include "features/saves/memfile_actors_internal.hpp"

namespace gz::features {

namespace memfile_detail {

namespace {

constexpr u32 kCompAi = 0x48u;

// Blackboard primitive array layout inside [AIControllerBase + 0x1F8] & Actor BB [[comps+0]+0x10].
// Each table's names count/ptr sit at count_off - 0x10 and count_off - 0x08.
struct BbTableDesc {
  u16 count_off;
  u16 ptr_off;
  u16 elem_size;
  bool is_float;
};

constexpr u32 kBbTableMax = 256u;

constexpr std::array<BbTableDesc, kBbTablesN> kBbTables = {{
    {0x0A8u, 0x0B0u, 4u, false},   // S32
    {0x120u, 0x128u, 4u, true},    // F32
    {0x198u, 0x1A0u, 1u, false},   // Bool
    {0x210u, 0x218u, 12u, true},   // Vec3f
    {0x558u, 0x560u, 4u, false},   // U32
}};

bool bb_find_named(uptr bb, usize table_idx, const char* name, uptr& val_addr, bool write) noexcept {
  if (!bb || table_idx >= kBbTablesN || !name || !name[0])
    return false;
  const u16 cnt_off = kBbTables[table_idx].count_off;
  const u16 ptr_off = kBbTables[table_idx].ptr_off;
  const u16 esz = kBbTables[table_idx].elem_size;
  u32 n_names = 0, n_vals = 0;
  if (!rd32(bb + cnt_off - 0x10u, n_names) || !rd32(bb + cnt_off, n_vals) || !n_names ||
      n_names > kBbTableMax || n_vals < n_names)
    return false;
  const uptr names = ptr(bb + cnt_off - 0x08u);
  const uptr vals = ptr(bb + ptr_off);
  if (!aligned_ok(names) || !vals || !mapped(names, static_cast<usize>(n_names) * 8u) ||
      !mapped(vals, static_cast<usize>(n_names) * esz, write))
    return false;
  const usize len = std::strlen(name) + 1u;
  for (u32 i = 0; i < n_names; ++i) {
    const uptr s = ptr(names + static_cast<usize>(i) * 8u);
    if (s && mapped(s, len) && bytes_equal_guest(s, name, len)) {
      val_addr = vals + static_cast<usize>(i) * esz;
      return true;
    }
  }
  return false;
}

}  // namespace

uptr actor_ai_blackboard(uptr actor) noexcept {
  if (!mapped(actor + kActorComponents, 8))
    return 0;
  const uptr comps = ptr(actor + kActorComponents);
  if (!aligned_ok(comps) || !mapped(comps + kCompAi, 8))
    return 0;
  const uptr ai_comp = ptr(comps + kCompAi);
  if (!aligned_ok(ai_comp) || !mapped(ai_comp + 0x28u, 8))
    return 0;
  const uptr ctrl_set = ptr(ai_comp + 0x28u);
  u32 set_cnt = 0;
  if (!aligned_ok(ctrl_set) || !rd32(ctrl_set, set_cnt) || !set_cnt || set_cnt > 32u)
    return 0;
  const uptr set_arr = ptr(ctrl_set + 0x08u);
  if (!aligned_ok(set_arr) || !mapped(set_arr, static_cast<usize>(set_cnt) * 8u))
    return 0;
  for (u32 i = 0; i < set_cnt; ++i) {
    const uptr entry = ptr(set_arr + static_cast<usize>(i) * 8u);
    const uptr ctrl = aligned_ok(entry) ? ptr(entry + 0x18u) : 0;
    if (!aligned_ok(ctrl) || !mapped(ctrl, 0x200u) || ptr(ctrl + 0x1F0u) != actor)
      continue;
    const uptr bb = ptr(ctrl + 0x1F8u);
    if (aligned_ok(bb) && mapped(bb, kBbStructLen, true))
      return bb;
  }
  return 0;
}

// Actor Blackboard [[comps + 0x00] + 0x10]: used by BSA-only actors such as Cuccos.
uptr actor_own_blackboard(uptr actor) noexcept {
  if (!mapped(actor + kActorComponents, 8))
    return 0;
  const uptr comps = ptr(actor + kActorComponents);
  if (!aligned_ok(comps) || !mapped(comps, 8))
    return 0;
  const uptr bb_comp = ptr(comps);
  if (!aligned_ok(bb_comp) || !mapped(bb_comp, 0x18u))
    return 0;
  const uptr bb = ptr(bb_comp + 0x10u);
  return aligned_ok(bb) && mapped(bb, kBbStructLen, true) ? bb : 0;
}

uptr actor_blackboard(uptr actor) noexcept {
  const uptr bb = actor_ai_blackboard(actor);
  return bb ? bb : actor_own_blackboard(actor);
}

bool bb_read_s32(uptr bb, const char* name, i32& out) noexcept {
  uptr p = 0;
  if (!bb_find_named(bb, 0, name, p, false))
    return false;
  out = rd<i32>(p);
  return true;
}

bool bb_write_s32(uptr bb, const char* name, i32 val) noexcept {
  uptr p = 0;
  if (!bb_find_named(bb, 0, name, p, true))
    return false;
  wr<i32>(p, val);
  return true;
}

bool bb_read_bool(uptr bb, const char* name, u8& out) noexcept {
  uptr p = 0;
  if (!bb_find_named(bb, 2, name, p, false))
    return false;
  out = rd<u8>(p) ? 1u : 0u;
  return true;
}

bool bb_write_bool(uptr bb, const char* name, u8 val) noexcept {
  uptr p = 0;
  if (!bb_find_named(bb, 2, name, p, true))
    return false;
  wr<u8>(p, val ? 1u : 0u);
  return true;
}

}  // namespace memfile_detail

using namespace memfile_detail;

// --- blackboard blobs ----------------------------------------------------------------------------

bool capture_bb_blob(uptr bb, std::span<u8> dst, u32& len_out) noexcept {
  len_out = 0;
  if (!bb || !game::active_env().valid())
    return false;
  std::array<u16, kBbTablesN> counts{};
  std::array<uptr, kBbTablesN> ptrs{};
  u32 total = static_cast<u32>(kBbTablesN * sizeof(u16));
  bool any = false;
  for (usize t = 0; t < kBbTablesN; ++t) {
    u32 cnt = 0;
    if (!rd32(bb + kBbTables[t].count_off, cnt) || !cnt || cnt > kBbTableMax)
      continue;
    const uptr p = ptr(bb + kBbTables[t].ptr_off);
    const usize bytes = static_cast<usize>(cnt) * kBbTables[t].elem_size;
    if (!p || !mapped(p, bytes))
      continue;
    counts[t] = static_cast<u16>(cnt);
    ptrs[t] = p;
    total += static_cast<u32>(bytes);
    any = true;
  }
  if (!any || total > dst.size())
    return false;
  u32 at = 0;
  std::memcpy(dst.data(), counts.data(), sizeof(counts));
  at += static_cast<u32>(sizeof(counts));
  for (usize t = 0; t < kBbTablesN; ++t) {
    if (!counts[t])
      continue;
    const u32 bytes = static_cast<u32>(counts[t]) * kBbTables[t].elem_size;
    if (!mem().read_bytes(ptrs[t], {dst.data() + at, bytes}))
      return false;
    at += bytes;
  }
  len_out = total;
  return true;
}

bool restore_bb_blob(uptr bb, std::span<const u8> src) noexcept {
  if (!bb || !game::active_env().valid() || src.size() < kBbTablesN * sizeof(u16))
    return false;
  std::array<u16, kBbTablesN> counts{};
  std::memcpy(counts.data(), src.data(), sizeof(counts));
  u32 at = static_cast<u32>(sizeof(counts));
  bool wrote = false;
  for (usize t = 0; t < kBbTablesN; ++t) {
    const u32 bytes = static_cast<u32>(counts[t]) * kBbTables[t].elem_size;
    if (!counts[t])
      continue;
    if (at + bytes > src.size())
      break;
    u32 live_cnt = 0;
    if (rd32(bb + kBbTables[t].count_off, live_cnt) && live_cnt == counts[t]) {
      const uptr dst = ptr(bb + kBbTables[t].ptr_off);
      if (dst && mapped(dst, bytes, true)) {
        if (kBbTables[t].is_float) {
          for (u32 k = 0; k < bytes / 4u; ++k) {
            const f32 v = load_le<f32>(src.data() + at + k * 4u);
            if (v == v && v > -1e9f && v < 1e9f) {
              wr<f32>(dst + k * 4u, v);
              wrote = true;
            }
          }
        } else if (mem().write_bytes(dst, {src.data() + at, bytes})) {
          wrote = true;
        }
      }
    }
    at += bytes;
  }
  return wrote;
}

}  // namespace gz::features
