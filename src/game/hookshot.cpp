#include "game/hookshot.hpp"

#include <algorithm>
#include <bit>
#include <cstring>
#include <span>
#include <type_traits>

#include "core/binary.hpp"
#include "core/string.hpp"
#include "game/actors.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "game/pouch.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"

namespace gz::game {

static_assert(std::is_trivially_copyable_v<HookshotRecordSnapshot>);

namespace {

constexpr std::array<u16, kHookshotStates> kStateSize = {0x68, 0x58, 0x110, 0x78, 0x90, 0x68};
constexpr u32 kHitCheckKey = 0x72CE0D7Bu;
constexpr u32 kBulletKey = 0x59F6B911u;
constexpr u32 kBulletModeHook = 2u;
constexpr uptr kMaxVtableOff = 0x6000000u;

constexpr std::array<f32, 9> kIdentity3x3 = {
    1.0f, 0.0f, 0.0f,
    0.0f, 1.0f, 0.0f,
    0.0f, 0.0f, 1.0f,
};

constexpr u32 kMaxActorState = 7u;
constexpr usize kActorMappedSize = 0x3E0;
constexpr u32 kEmptyHandleId = 0xFFFFFFFFu;
constexpr u32 kMaxBuckets = 64;
constexpr u32 kExpectedShootType = 7u;
constexpr usize kFlightIndex = 2;
constexpr u32 kMaxQueryRows = 256u;
constexpr u32 kInvalidBodyId = 0xFFFFFFFFu;
constexpr u32 kMaxBulletRows = 64u;
constexpr u64 kBodySuppressedBit = 1ull << 11;
constexpr u64 kPendingSuppressedBit = 1ull << 19;

struct Slice {
  u32 off;
  u32 len;
};

constexpr std::array<Slice, 2> kRecordSlices{{
    {off::kHookRecMode.off, 4u},
    {off::kHookRecScalarBlock.off, off::kHookRecScalarBlockLen},
}};

// The byte ranges of state object `index` that are captured and restored; the Flight state's last
// range runs to the end of the snapshot buffer.
std::array<Slice, 3> state_slices(usize index) noexcept {
  const u32 end = (index == kFlightIndex) ? static_cast<u32>(kHookshotRecordSize)
                                          : static_cast<u32>(kStateSize[index]);
  return {{{0x08u, 0x10u}, {0x20u, 0x21u}, {0x50u, end - 0x50u}}};
}

// The ShootableComponent byte ranges copied verbatim between the component and its snapshot.
template <typename Comp>
auto comp_fields(Comp& c) noexcept {
  using B = std::conditional_t<std::is_const_v<Comp>, const u8, u8>;
  struct Range {
    Field<Bytes> field;
    std::span<B> bytes;
  };
  return std::array<Range, 5>{{
      {off::kShootCompVectorsA, c.vectors_a},
      {off::kShootCompVectorsB, c.vectors_b},
      {off::kShootCompMotion, c.motion},
      {off::kShootCompFlags, bytes_of(c.flags)},
      {off::kShootCompTail, c.tail},
  }};
}

// Persistent .bss storage, one per weapon, for restored bone names when a snapshot's bone string
// differs from the live pointer in rec+0x50 / cached+0x50.
std::array<std::array<char, kHookshotBoneMax>, kHookshotWeapons.size()> g_restored_bone{};
std::array<std::array<char, kHookshotBoneMax>, kHookshotWeapons.size()> g_restored_cached_bone{};

template <u32 Off, typename T, usize N>
  requires std::is_trivially_copyable_v<T>
void put_at(std::array<u8, N>& buf, const T& val) noexcept {
  static_assert(Off + sizeof(T) <= N);
  store_le(buf.data() + Off, val);
}

template <Field F, typename V, usize N>
  requires FieldValue<V, typename decltype(F)::Type>
void put_at(std::array<u8, N>& buf, const V& val) noexcept {
  using T = typename decltype(F)::Type;
  static_assert(F.off + sizeof(T) <= N);
  store_le<T>(buf.data() + F.off, static_cast<T>(val));
}

bool mapped(const GameEnv& env, uptr addr, usize len, bool write) noexcept {
  if (!env.mem || !aligned_ptr(addr))
    return false;
  return env.mem->is_mapped(addr, len,
                            write ? platform::MemPerm::ReadWrite : platform::MemPerm::Read);
}

u32 vtable_off(const GameEnv& env, uptr obj) noexcept {
  if (!env.valid() || obj < 0x1000u)
    return 0;
  const uptr vt = env.read_ptr(obj);
  if (vt < env.main_base || vt - env.main_base >= kMaxVtableOff)
    return 0;
  return static_cast<u32>(vt - env.main_base);
}

bool read_bytes_ok(const GameEnv& env, uptr addr, std::span<u8> dst) noexcept {
  return env.mem && env.mem->read_bytes(addr, dst).has_value();
}

bool write_bytes_ok(const GameEnv& env, uptr addr, std::span<const u8> src) noexcept {
  return env.mem && env.mem->write_bytes(addr, src).has_value();
}

bool read_slices(const GameEnv& env, uptr base, std::span<u8> dst,
                 std::span<const Slice> slices) noexcept {
  for (const Slice s : slices) {
    if (!read_bytes_ok(env, base + s.off, dst.subspan(s.off, s.len)))
      return false;
  }
  return true;
}

bool write_slices(const GameEnv& env, uptr base, std::span<const u8> src,
                  std::span<const Slice> slices) noexcept {
  for (const Slice s : slices) {
    if (!write_bytes_ok(env, base + s.off, src.subspan(s.off, s.len)))
      return false;
  }
  return true;
}

// Reads the guest string at `addr` into `dst`, zero-padded; false if it does not fit with its NUL.
template <usize N>
bool read_cstr_into(const GameEnv& env, uptr addr, std::array<char, N>& dst) noexcept {
  dst = {};
  const auto s = env.read_cstr<N + 1>(addr);
  if (!s || s->size() >= N)
    return false;
  copy_to_array(dst, s->view());
  return true;
}

bool str_terminated(std::span<const char> s) noexcept {
  return std::ranges::contains(s, '\0');
}

bool finite_f32(f32 v) noexcept {
  return (std::bit_cast<u32>(v) & 0x7F800000u) != 0x7F800000u;
}

bool all_finite(std::span<const f32> xs) noexcept {
  return std::ranges::all_of(xs, finite_f32);
}

bool vec_finite(Vec3 v) noexcept {
  return finite_f32(v.x) && finite_f32(v.y) && finite_f32(v.z);
}

bool is_zero(Vec3 v) noexcept {
  return v.x == 0.0f && v.y == 0.0f && v.z == 0.0f;
}

// The first of `count` rows of `stride` bytes at `rows` whose u32 at `key_off` is `key`; 0 if none,
// or if `count` is 0, over `max` or the rows are unmapped.
uptr find_row(const GameEnv& env, uptr rows, u32 count, u32 max, usize stride, u32 key_off,
              u32 key) noexcept {
  if (!count || count > max || !mapped(env, rows, static_cast<usize>(count) * stride, false))
    return 0;
  for (u32 i = 0; i < count; ++i) {
    const uptr row = rows + static_cast<usize>(i) * stride;
    if (env.read_or<u32>(row + key_off) == key)
      return row;
  }
  return 0;
}

bool actor_slot_matches(const GameEnv& env, uptr actor, uptr slot) noexcept {
  return mapped(env, slot, off::kHandleEntrySize, false) &&
         env.read_ptr(slot, off::kHandleEntryActor) == actor &&
         env.read_or(slot, off::kHandleEntryId) == env.read_or(actor, off::kActorId);
}

uptr find_bucket(const GameEnv& env, uptr link, u32 key) noexcept {
  const uptr ai = link ? env.follow(link, {off::kActorComponents, off::kCompAiRecords}).value_or(0) : 0;
  if (!ai)
    return 0;
  return find_row(env, env.read_ptr(ai, off::kAiRecBuckets), env.read_or(ai, off::kAiRecBucketCount),
                  kMaxBuckets, off::kAiRecBucketSize, 0, key);
}

uptr linked_actor(const GameEnv& env, uptr handle) noexcept {
  if (!mapped(env, handle, off::kHandleFullSize, false))
    return 0;
  const u32 id = env.read_or(handle, off::kHandleId, kEmptyHandleId);
  const uptr slot = env.read_ptr(handle, off::kHandleEntry);
  if (id == kEmptyHandleId || !mapped(env, slot, off::kHandleEntrySize, false) ||
      env.read_or(slot, off::kHandleEntryId) != id) {
    return 0;
  }
  const uptr actor = env.read_ptr(slot, off::kHandleEntryActor);
  if (!mapped(env, actor, kActorMappedSize, false))
    return 0;
  if (env.read_or(actor, off::kActorId) != id || env.read_or(actor, off::kActorState) >= kMaxActorState)
    return 0;
  return actor;
}

// Record 0 of weapon bucket `b`; 0 if it has none or it is unmapped.
uptr bucket_record(const GameEnv& env, uptr b, bool write) noexcept {
  const uptr rec =
      (b && env.read_or(b, off::kAiRecBucketRecordCount)) ? env.read_ptr(b, off::kAiRecBucketRecords) : 0;
  return mapped(env, rec, kHookshotRecordSize, write) ? rec : 0;
}

uptr find_component(const GameEnv& env, uptr hook, std::array<uptr, kHookshotStates>& out_states) noexcept {
  const uptr c = env.follow(hook, {off::kActorComponents, off::kCompShootable}).value_or(0);
  if (!mapped(env, c, off::kShootCompSize, true) ||
      env.read_ptr(c, off::kComponentActor) != hook ||
      env.read_or(c, off::kShootCompType) != kExpectedShootType ||
      !vtable_off(env, c)) {
    return 0;
  }
  for (usize i = 0; i < kHookshotStates; ++i) {
    const uptr s = env.read_ptr(c, off::kShootCompStates[static_cast<u32>(i)]);
    if (!mapped(env, s, kStateSize[i], true) ||
        env.read_ptr(s, off::kComponentActor) != hook ||
        env.read_ptr(s, off::kShootStateComp) != c ||
        !vtable_off(env, s)) {
      return 0;
    }
    out_states[i] = s;
  }
  const u32 active = env.read_or(c, off::kShootCompActiveStateIdx, kEmptyHandleId);
  if (active >= kHookshotStates || env.read_ptr(c, off::kShootCompActiveStatePtr) != out_states[active])
    return 0;
  return c;
}

uptr find_hitcheck(const GameEnv& env, uptr hook) noexcept {
  if (!env.valid() || !env.build->hs_vt_hitcheck)
    return 0;
  const uptr table = env.follow(hook, {off::kActorComponents, off::kCompQueryTable}).value_or(0);
  const uptr row = table ? find_row(env, env.read_ptr(table, off::kQueryTableRows),
                                    env.read_or(table, off::kQueryTableCount), kMaxQueryRows,
                                    off::kQueryRowSize, 0, kHitCheckKey)
                         : 0;
  if (!row)
    return 0;
  const uptr q = env.read_ptr(row, off::kQueryRowPtr);
  return mapped(env, q, off::kQuerySize, true) && env.has_vtable(q, *env.build->hs_vt_hitcheck) ? q : 0;
}

bool hitcheck_is_empty(const GameEnv& env, uptr q) noexcept {
  if (!q || env.read_or(q, off::kQueryStatus, u16{1}) != 0 ||
      env.read_or(q, off::kQueryResultBodyId) != kInvalidBodyId) {
    return false;
  }
  std::array<u8, off::kQueryResultSize> buf{};
  if (!read_bytes_ok(env, q + off::kQueryResult, buf))
    return false;
  constexpr usize kBodyIdRel = off::kQueryResultBodyId.off - off::kQueryResult.off;
  for (usize i = 0; i < buf.size(); ++i) {
    if ((i < kBodyIdRel || i >= kBodyIdRel + 4) && buf[i] != 0)
      return false;
  }
  return true;
}

uptr find_bullet(const GameEnv& env, uptr hook, uptr& out_body) noexcept {
  out_body = 0;
  if (!env.valid() || !env.build->hs_vt_bullet)
    return 0;
  const uptr root =
      env.follow(hook, {off::kActorComponents, off::kCompPhysics, off::kPhysCtrl}).value_or(0);
  const uptr table = root ? env.read_ptr(root, off::kPhysCtrlTable) : 0;
  const uptr row = table ? find_row(env, env.read_ptr(table, off::kPhysTableRows),
                                    env.read_or(table, off::kPhysTableCount), kMaxBulletRows,
                                    off::kPhysTableRowSize, off::kPhysTableRowKey.off, kBulletKey)
                         : 0;
  if (!row)
    return 0;
  const uptr bullet = env.read_ptr(row);
  const uptr body = env.read_ptr(root, off::kPhysCtrlBody);
  const uptr contacts = bullet ? env.read_ptr(bullet, off::kBulletContacts) : 0;
  if (!mapped(env, bullet, off::kBulletSize, true) ||
      !env.has_vtable(bullet, *env.build->hs_vt_bullet) ||
      !mapped(env, body, off::kPhiveBodySize, true) || !vtable_off(env, body) ||
      !mapped(env, contacts, off::kBulletContactsSize, true)) {
    return 0;
  }
  out_body = body;
  return bullet;
}

bool body_is_suppressed(const GameEnv& env, uptr body) noexcept {
  const uptr pending = env.read_ptr(body, off::kPhiveBodyRequest);
  if (mapped(env, pending, off::kBodyReqSize, false) &&
      (env.read_or(pending, off::kBodyReqFlags) & kPendingSuppressedBit)) {
    return (env.read_or(pending, off::kBodyReqNoHit) & 1u) != 0;
  }
  return (env.read_or(body, off::kPhiveBodyState) & kBodySuppressedBit) != 0;
}

bool capture_ref(const GameEnv& env, uptr handle, uptr link, uptr hook,
                 HookshotActorRef& out) noexcept {
  out = HookshotActorRef{};
  if (!mapped(env, handle, off::kHandleFullSize, false))
    return false;
  out.flags = env.read_or(handle, off::kHandleFlags);
  if (env.read_or(handle, off::kHandleId, kEmptyHandleId) == kEmptyHandleId)
    return true;
  const uptr a = linked_actor(env, handle);
  if (!a)
    return false;
  if (a == link) {
    out.kind = HookshotRefKind::Link;
  } else if (a == hook) {
    out.kind = HookshotRefKind::Hook;
  } else {
    out.instance_id = actor_instance_id(a).value_or(0);
    out.kind = out.instance_id ? HookshotRefKind::Banc : HookshotRefKind::Session;
    out.runtime_id = env.read_or(a, off::kActorId);
    if (!read_cstr_into(env, env.read_ptr(a, off::kActorName), out.name))
      return false;
  }
  return true;
}

// The one live actor named `ref.name` whose instance ID (Banc) or runtime ID (Session) matches
// `ref`; 0 if there is none or more than one.
uptr find_unique_actor(const GameEnv& env, const HookshotActorRef& ref) noexcept {
  if (!str_terminated(ref.name))
    return 0;
  std::array<uptr, 256> actors{};
  const usize n = actors_named(cstr_view(ref.name.data(), ref.name.size()), actors);
  if (n >= actors.size())
    return 0;
  uptr found = 0;
  for (usize i = 0; i < n; ++i) {
    const uptr a = actors[i];
    if (!mapped(env, a, kActorMappedSize, false) ||
        env.read_or(a, off::kActorState) >= kMaxActorState) {
      continue;
    }
    const bool ok = (ref.kind == HookshotRefKind::Banc)
                        ? (actor_instance_id(a).value_or(0) == ref.instance_id)
                        : (env.read_or(a, off::kActorId) == ref.runtime_id);
    if (!ok)
      continue;
    if (found)
      return 0;
    found = a;
  }
  return found;
}

bool resolve_ref(const GameEnv& env, const HookshotActorRef& ref, uptr link, uptr hook,
                 bool allow_session, uptr& out_actor) noexcept {
  out_actor = 0;
  switch (ref.kind) {
    case HookshotRefKind::Empty:
      return true;
    case HookshotRefKind::Link:
      out_actor = link;
      break;
    case HookshotRefKind::Hook:
      out_actor = hook;
      break;
    case HookshotRefKind::Session:
      if (!allow_session)
        return false;
      [[fallthrough]];
    case HookshotRefKind::Banc:
      out_actor = find_unique_actor(env, ref);
      break;
  }
  return out_actor && actor_slot_matches(env, out_actor, env.read_ptr(out_actor, off::kActorHandleEntry));
}

bool bind_actor_link(const GameEnv& env, uptr handle, uptr actor, u16 flags) noexcept {
  if (!env.valid() || !env.build->hs_actor_link_bind)
    return false;
  const bool res = call_game<bool(uptr, uptr, u32)>(env.main_base, *env.build->hs_actor_link_bind,
                                                    handle, actor, static_cast<u32>(flags));
  if (!actor)
    return env.read_or(handle, off::kHandleId) == kEmptyHandleId;
  return res &&
         env.read_or(handle, off::kHandleId) == env.read_or(actor, off::kActorId) &&
         env.read_ptr(handle, off::kHandleEntry) == env.read_ptr(actor, off::kActorHandleEntry);
}

bool bullet_snapshot_valid(const GameEnv& env, const HookshotBulletSnapshot& b) noexcept {
  if (!b.vtable)
    return true;
  if (!env.build->hs_vt_bullet || b.vtable != *env.build->hs_vt_bullet || !b.body_vtable ||
      b.mode != kBulletModeHook) {
    return false;
  }
  return all_finite(std::bit_cast<std::array<f32, 36>>(b.motion)) &&
         is_zero(b.motion.curr.ang_vel) && is_zero(b.motion.prev.ang_vel);
}

bool snapshot_valid(const GameEnv& env, const HookshotRecordSnapshot& snap) noexcept {
  if (snap.version != kHookshotSnapshotVersion)
    return false;
  if (snap.key != kLongshotKey && snap.key != kHookshotKey)
    return false;
  if (!str_terminated(snap.bone))
    return false;
  if (!snap.have_hook)
    return true;

  const auto& comp = snap.component;
  if (!comp.vtable || comp.flags.current_state >= kHookshotStates || !str_terminated(comp.cached_bone))
    return false;
  if (!vec_finite(comp.pos) || !all_finite(comp.rot))
    return false;
  return bullet_snapshot_valid(env, snap.bullet);
}

bool apply_bone_ptr(const GameEnv& env, uptr ptr_addr, const std::array<char, kHookshotBoneMax>& bone,
                    std::array<char, kHookshotBoneMax>& slot) noexcept {
  const std::string_view want = cstr_view(bone.data(), bone.size());
  const auto existing = env.read_cstr<kHookshotBoneMax>(env.read_ptr(ptr_addr));
  if (existing && existing->view() == want)
    return true;
  copy_to_array(slot, want);
  return env.mem->write<uptr>(ptr_addr, reinterpret_cast<uptr>(slot.data())).has_value();
}

bool restore_bullet(const GameEnv& env, uptr bullet, uptr body,
                    const HookshotBulletSnapshot& snap) noexcept {
  const auto& b = *env.build;
  const auto set = [&](u32 fn, const f32* v) noexcept {
    call_game<void(uptr, const f32*)>(env.main_base, fn, bullet, v);
  };
  const auto& curr = snap.motion.curr;
  set(*b.hs_bullet_set_pos, &curr.pos.x);
  set(*b.hs_bullet_set_rot, curr.rot.data());
  set(*b.hs_bullet_set_vel, &curr.vel.x);
  set(*b.hs_bullet_set_ang_vel, &curr.ang_vel.x);
  if (!write_bytes_ok(env, bullet + off::kBulletPrevMotion, bytes_of(snap.motion.prev)))
    return false;

  call_game<void(uptr, bool)>(env.main_base, b.cct_force_no_hit, body, snap.body_suppressed);
  if (snap.enabled)
    call_game<void(uptr)>(env.main_base, *b.hs_bullet_enable, bullet);

  HookshotBulletMotion actual{};
  if (!read_bytes_ok(env, bullet + off::kBulletCurrMotion, bytes_of(actual)))
    return false;
  if (std::memcmp(&actual, &snap.motion, sizeof(actual)) != 0)
    return false;
  const bool actual_enabled = (env.read_or(bullet, off::kBulletEnabledFlags) & 1u) != 0;
  return actual_enabled == snap.enabled && body_is_suppressed(env, body) == snap.body_suppressed;
}

bool capture_bullet(const GameEnv& env, const HookshotHandle& h, HookshotBulletSnapshot& out) noexcept {
  if (!h.bullet || !h.body)
    return true;
  const u32 flags = env.read_or(h.bullet, off::kBulletEnabledFlags);
  if ((flags & ~1u) != 0)
    return false;
  out.vtable = vtable_off(env, h.bullet);
  out.body_vtable = vtable_off(env, h.body);
  out.mode = env.read_or(h.bullet, off::kBulletMode);
  out.enabled = (flags & 1u) != 0;
  out.body_suppressed = body_is_suppressed(env, h.body);
  return read_bytes_ok(env, h.bullet + off::kBulletCurrMotion, bytes_of(out.motion));
}

bool capture_query(const GameEnv& env, uptr query, HookshotQuerySnapshot& out) noexcept {
  if (!query || !hitcheck_is_empty(env, query))
    return true;
  out.empty_vtable = vtable_off(env, query);
  return read_bytes_ok(env, query + off::kQueryOrigin, bytes_of(out.origin)) &&
         read_bytes_ok(env, query + off::kQueryDirection, bytes_of(out.direction));
}

bool capture_component(const GameEnv& env, const HookshotHandle& h,
                       HookshotComponentSnapshot& out, HookshotActorRef& out_hit) noexcept {
  const uptr cached = h.comp + off::kShootCompCachedRecord;
  if (!read_slices(env, cached, out.cached_record, kRecordSlices) ||
      !read_cstr_into(env, env.read_ptr(cached, off::kHookRecBone), out.cached_bone) ||
      !capture_ref(env, cached + off::kHookRecHookLink, h.link, h.hook, out.cached_hook) ||
      !capture_ref(env, cached + off::kHookRecAttachLink, h.link, h.hook, out.cached_attachment)) {
    return false;
  }

  for (const auto& f : comp_fields(out)) {
    if (!read_bytes_ok(env, h.comp + f.field, f.bytes))
      return false;
  }
  if (!read_bytes_ok(env, h.hook + off::kActorPos, bytes_of(out.pos)) ||
      !read_bytes_ok(env, h.hook + off::kActorRot, bytes_of(out.rot))) {
    return false;
  }

  out.vtable = vtable_off(env, h.comp);
  for (usize i = 0; i < kHookshotStates; ++i) {
    out.states[i].vtable = vtable_off(env, h.states[i]);
    if (!read_slices(env, h.states[i], out.states[i].data, state_slices(i)))
      return false;
  }
  return capture_ref(env, h.states[kFlightIndex] + off::kShootFlightHitLink, h.link, h.hook, out_hit);
}

struct ResolvedRefs {
  uptr attachment = 0;
  uptr hit = 0;
  uptr cached_hook = 0;
  uptr cached_attachment = 0;
};

Result<void, HookshotError> preflight_targets(const GameEnv& env, const HookshotHandle& h,
                                              const HookshotRecordSnapshot& snap) noexcept {
  if (!snap.have_hook)
    return {};
  if (!h.hook)
    return Err(HookshotError::InvalidHook);
  if (!env.has_vtable(h.comp, snap.component.vtable))
    return Err(HookshotError::InvalidComponent);
  for (usize i = 0; i < kHookshotStates; ++i) {
    if (!env.has_vtable(h.states[i], snap.component.states[i].vtable))
      return Err(HookshotError::InvalidComponent);
  }
  if (snap.bullet.vtable) {
    if (!h.bullet || !h.body || !env.has_vtable(h.bullet, snap.bullet.vtable) ||
        !env.has_vtable(h.body, snap.bullet.body_vtable) ||
        env.read_or(h.bullet, off::kBulletMode) != snap.bullet.mode ||
        (env.read_or(h.bullet, off::kBulletEnabledFlags) & ~1u) != 0) {
      return Err(HookshotError::InvalidBullet);
    }
  }
  if (snap.query.empty_vtable) {
    if (!h.query || !env.has_vtable(h.query, snap.query.empty_vtable))
      return Err(HookshotError::InvalidQuery);
  }
  return {};
}

Result<ResolvedRefs, HookshotError> resolve_all_refs(const GameEnv& env, const HookshotHandle& h,
                                                     const HookshotRecordSnapshot& snap,
                                                     bool allow_session) noexcept {
  ResolvedRefs refs{};
  if (!resolve_ref(env, snap.attachment, h.link, h.hook, allow_session, refs.attachment) ||
      !resolve_ref(env, snap.hit, h.link, h.hook, allow_session, refs.hit)) {
    return Err(HookshotError::UnresolvedRef);
  }
  if (snap.have_hook) {
    if (!resolve_ref(env, snap.component.cached_hook, h.link, h.hook, allow_session, refs.cached_hook) ||
        !resolve_ref(env, snap.component.cached_attachment, h.link, h.hook, allow_session,
                     refs.cached_attachment)) {
      return Err(HookshotError::UnresolvedRef);
    }
  }
  return refs;
}

bool commit_query(const GameEnv& env, uptr query, const HookshotQuerySnapshot& q) noexcept {
  std::array<u8, off::kQueryResultSize> zero_res{};
  put_at<off::kQueryResultBodyId.off - off::kQueryResult.off>(zero_res, kInvalidBodyId);
  return write_bytes_ok(env, query + off::kQueryOrigin, bytes_of(q.origin)) &&
         write_bytes_ok(env, query + off::kQueryDirection, bytes_of(q.direction)) &&
         write_bytes_ok(env, query + off::kQueryResult, zero_res) &&
         env.mem->write<u16>(query + off::kQueryStatus, 0u).has_value();
}

Result<void, HookshotError> commit_hook_state(const GameEnv& env, const HookshotHandle& h,
                                              const HookshotRecordSnapshot& snap,
                                              const ResolvedRefs& refs, usize bslot) noexcept {
  const auto& comp = snap.component;
  if (!bind_actor_link(env, h.states[kFlightIndex] + off::kShootFlightHitLink, refs.hit,
                       snap.hit.flags)) {
    return Err(HookshotError::BindFailed);
  }

  if (snap.bullet.vtable)
    call_game<void(uptr)>(env.main_base, *env.build->hs_bullet_disable, h.bullet);

  const uptr cached = h.comp + off::kShootCompCachedRecord;
  if (!bind_actor_link(env, cached + off::kHookRecHookLink, refs.cached_hook, comp.cached_hook.flags) ||
      !bind_actor_link(env, cached + off::kHookRecAttachLink, refs.cached_attachment,
                       comp.cached_attachment.flags)) {
    return Err(HookshotError::BindFailed);
  }

  const uptr phys = env.follow(h.hook, {off::kActorComponents, off::kCompPhysics}).value_or(0);
  if (!mapped(env, phys, off::kPhysCompMinSize, false) ||
      !call_game<bool(uptr, const f32*, const f32*, bool)>(
          env.main_base, env.build->actor_force_set_pos, phys, &comp.pos.x, comp.rot.data(), true)) {
    return Err(HookshotError::MoveFailed);
  }

  for (usize i = 0; i < kHookshotStates; ++i) {
    if (!write_slices(env, h.states[i], comp.states[i].data, state_slices(i)))
      return Err(HookshotError::InvalidComponent);
  }

  if (!apply_bone_ptr(env, cached + off::kHookRecBone, comp.cached_bone, g_restored_cached_bone[bslot]) ||
      !write_slices(env, cached, comp.cached_record, kRecordSlices)) {
    return Err(HookshotError::InvalidComponent);
  }
  for (const auto& f : comp_fields(comp)) {
    if (!write_bytes_ok(env, h.comp + f.field, f.bytes))
      return Err(HookshotError::InvalidComponent);
  }
  if (!env.mem->write<uptr>(h.comp + off::kShootCompActiveStatePtr, h.states[comp.flags.current_state]).has_value())
    return Err(HookshotError::InvalidComponent);

  if (snap.query.empty_vtable && !commit_query(env, h.query, snap.query))
    return Err(HookshotError::InvalidQuery);
  return {};
}

bool commit_record_state(const GameEnv& env, const HookshotHandle& h,
                         const HookshotRecordSnapshot& snap, usize bslot) noexcept {
  return apply_bone_ptr(env, h.rec + off::kHookRecBone, snap.bone, g_restored_bone[bslot]) &&
         write_slices(env, h.rec, snap.record, kRecordSlices) &&
         write_bytes_ok(env, h.bucket + off::kAiRecBucketTail, snap.bucket);
}

constexpr std::array<std::string_view, 13> kErrorStr = {
    "unsupported game version",    // Unsupported
    "Link not loaded",             // NoLink
    "no hookshot record",          // NoRecord
    "hookshot shot in progress",   // ActiveShot
    "invalid snapshot",            // InvalidSnapshot
    "no Shootable_Hook actor",     // InvalidHook
    "invalid ShootableComponent",  // InvalidComponent
    "invalid Bullet controller",   // InvalidBullet
    "invalid HitCheck query",      // InvalidQuery
    "unresolved actor reference",  // UnresolvedRef
    "actor link bind failed",      // BindFailed
    "actor move failed",           // MoveFailed
    "bullet restore failed",       // BulletFailed
};
static_assert(kErrorStr.size() == static_cast<usize>(HookshotError::BulletFailed) + 1);

}  // namespace

std::string_view hookshot_error_str(HookshotError e) noexcept {
  const auto i = static_cast<usize>(e);
  return i < kErrorStr.size() ? kErrorStr[i] : "unknown error";
}

uptr hookshot_weapon_record(const GameEnv& env, u32 key) noexcept {
  return env ? bucket_record(env, find_bucket(env, link_actor(), key), false) : 0;
}

bool hookshot_apply_supported(const GameEnv& env) noexcept {
  if (!env.valid())
    return false;
  const auto& b = *env.build;
  return b.hs_actor_link_bind && b.hs_vt_hitcheck && b.hs_vt_bullet && b.hs_bullet_enable &&
         b.hs_bullet_disable && b.hs_bullet_set_pos && b.hs_bullet_set_rot &&
         b.hs_bullet_set_vel && b.hs_bullet_set_ang_vel;
}

std::optional<HookshotHandle> resolve_hookshot(const GameEnv& env, u32 key) noexcept {
  if (!env.valid())
    return std::nullopt;
  HookshotHandle h{};
  h.link = link_actor();
  h.bucket = find_bucket(env, h.link, key);
  h.rec = bucket_record(env, h.bucket, true);
  if (!h.rec)
    return std::nullopt;
  h.key = key;
  h.shot_active = env.read_or(h.rec, off::kHookRecActive) != 0;
  h.hook = linked_actor(env, h.rec + off::kHookRecHookLink);
  if (h.hook) {
    const auto name = env.read_cstr<32>(env.read_ptr(h.hook, off::kActorName));
    if (!name || name->view() != "Shootable_Hook")
      return std::nullopt;
    h.comp = find_component(env, h.hook, h.states);
    if (!h.comp)
      return std::nullopt;
    h.bullet = find_bullet(env, h.hook, h.body);
    h.query = find_hitcheck(env, h.hook);
  }
  return h;
}

std::optional<HookshotRecordSnapshot> capture_hookshot(const GameEnv& env, const HookshotHandle& h) noexcept {
  HookshotRecordSnapshot r{};
  r.version = kHookshotSnapshotVersion;
  r.key = h.key;

  if (!read_bytes_ok(env, h.bucket + off::kAiRecBucketTail, r.bucket) ||
      !read_slices(env, h.rec, r.record, kRecordSlices) ||
      !read_cstr_into(env, env.read_ptr(h.rec, off::kHookRecBone), r.bone) ||
      !capture_ref(env, h.rec + off::kHookRecAttachLink, h.link, h.hook, r.attachment)) {
    return std::nullopt;
  }

  if (!h.hook) {
    if (env.read_or(h.rec + off::kHookRecHookLink, off::kHandleId) != kEmptyHandleId)
      return std::nullopt;
    return r;
  }

  r.have_hook = true;
  if (!capture_bullet(env, h, r.bullet) ||
      !capture_query(env, h.query, r.query) ||
      !capture_component(env, h, r.component, r.hit)) {
    return std::nullopt;
  }
  if (!snapshot_valid(env, r))
    return std::nullopt;
  return r;
}

Result<void, HookshotError> apply_hookshot(const GameEnv& env, const HookshotHandle& h,
                                           const HookshotRecordSnapshot& snap,
                                           bool allow_session_refs) noexcept {
  if (!hookshot_apply_supported(env))
    return Err(HookshotError::Unsupported);
  if (!snapshot_valid(env, snap))
    return Err(HookshotError::InvalidSnapshot);

  GZ_TRY_VOID(preflight_targets(env, h, snap));
  GZ_TRY(refs, resolve_all_refs(env, h, snap, allow_session_refs));

  if (!bind_actor_link(env, h.rec + off::kHookRecAttachLink, refs.attachment, snap.attachment.flags))
    return Err(HookshotError::BindFailed);

  const usize bslot = (snap.key == kLongshotKey) ? 0u : 1u;
  if (snap.have_hook)
    GZ_TRY_VOID(commit_hook_state(env, h, snap, refs, bslot));

  if (!commit_record_state(env, h, snap, bslot))
    return Err(HookshotError::NoRecord);

  if (snap.have_hook && snap.bullet.vtable && !restore_bullet(env, h.bullet, h.body, snap.bullet))
    return Err(HookshotError::BulletFailed);
  return {};
}

namespace {

// The preferred live Shootable_Hook record (longshot first if owned, else hookshot first).
std::optional<HookshotHandle> resolve_preferred_hookshot(const GameEnv& env) noexcept {
  const bool has_longshot = pouch_stock("Item_Longshot") > 0;
  const std::array<u32, 2> order = has_longshot ? std::array<u32, 2>{kLongshotKey, kHookshotKey}
                                                : std::array<u32, 2>{kHookshotKey, kLongshotKey};
  for (u32 key : order) {
    if (auto h = resolve_hookshot(env, key); h && h->hook)
      return h;
  }
  return std::nullopt;
}

// Turns a captured snapshot into a stored idle (state 0) HSS state at world position `pos`.
void make_synthetic_hookshot(HookshotRecordSnapshot& snap, Vec3 pos, Vec3 link_pos) noexcept {
  auto& comp = snap.component;
  comp.pos = pos;
  comp.rot = kIdentity3x3;

  put_at<off::kAiRecBucketTailField>(snap.bucket, 0u);

  Vec3 dir = pos - link_pos;
  const f32 len_sq = dir.len_sq();
  dir = (len_sq > 1e-6f) ? dir * (0.25f / fast_sqrtf(len_sq)) : Vec3{0.0f, 0.0f, 0.25f};

  put_at<off::kHookRecMode>(snap.record, 2u);
  put_at<off::kHookRecDir>(snap.record, dir);
  put_at<off::kHookRecStart>(snap.record, link_pos);
  put_at<off::kHookRecTarget>(snap.record, pos);
  put_at<off::kHookRecPhase>(snap.record, 2u);
  put_at<off::kHookRecFlagCC>(snap.record, 1u);
  put_at<off::kHookRecFlagD0>(snap.record, 1u);
  put_at<off::kHookRecFlagD4>(snap.record, 1u);
  snap.record[off::kHookRecActive.off] = 0u;
  snap.record[off::kHookRecFlags.off] = 0x6Au;
  snap.record[off::kHookRecFlagDA.off] = 1u;
  snap.record[off::kHookRecState.off] = 0u;
  snap.record[off::kHookRecRequest.off] = 0u;
  snap.record[off::kHookRecReady.off] = 0u;
  snap.record[off::kHookRecFlagF4.off] = 0x07u;

  std::copy_n(snap.record.begin() + off::kHookRecScalarBlock.off, off::kHookRecScalarBlockLen,
              comp.cached_record.begin() + off::kHookRecScalarBlock.off);
  comp.cached_record[off::kHookRecFlags.off] = 0x2Au;
  comp.cached_record[off::kHookRecFlagDA.off] = 0u;
  comp.cached_record[off::kHookRecReady.off] = 1u;
  comp.cached_bone = snap.bone;
  comp.cached_hook.kind = HookshotRefKind::Hook;
  comp.cached_attachment = snap.attachment;

  comp.flags = {.mode = 3u, .current_state = 0u, .flag = 1u};
  comp.tail[0] = 0x0Eu;
  comp.tail[2] = 0x01u;

  put_at<off::kShootIdleTimer>(comp.states[0].data, 1.0f);
  comp.states[0].data[off::kShootIdleFlag.off] = 0u;
  put_at<off::kShootReadyTimer>(comp.states[1].data, 1.0f);
  snap.hit = HookshotActorRef{};

  snap.query.origin = pos;
  snap.query.direction = {0.0f, 0.0f, 1.0f};

  snap.bullet.enabled = true;
  snap.bullet.body_suppressed = true;
  const HookshotBulletPose idle{.pos = pos, .rot = comp.rot};
  snap.bullet.motion = {idle, idle};

  snap.tracked_storage = true;
}

}  // namespace

Result<u32, HookshotError> set_hookshot_storage_at(const GameEnv& env, Vec3 pos) noexcept {
  if (!hookshot_apply_supported(env))
    return Err(HookshotError::Unsupported);
  const auto h = resolve_preferred_hookshot(env);
  if (!h)
    return Err(link_actor() ? HookshotError::NoRecord : HookshotError::NoLink);
  if (h->shot_active)
    return Err(HookshotError::ActiveShot);
  if (!h->bullet || !h->body)
    return Err(HookshotError::InvalidBullet);

  auto snap = capture_hookshot(env, *h);
  if (!snap)
    return Err(HookshotError::InvalidComponent);

  const Vec3 link_pos = env.read_or(h->link, off::kActorPos, pos);
  make_synthetic_hookshot(*snap, pos, link_pos);
  if (h->query && snap->query.empty_vtable == 0)
    snap->query.empty_vtable = vtable_off(env, h->query);

  GZ_TRY_VOID(apply_hookshot(env, *h, *snap, true));

  platform::log_printf("hs storage: set %08x at %.2f, %.2f, %.2f", h->key, pos.x, pos.y, pos.z);
  return h->key;
}

}  // namespace gz::game
