// Host unit tests for Layer 2 phive/CCT, pause_mgr and nav_state against FakeMemory.
#include <array>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "core/string.hpp"
#include "fakes/fake_memory.hpp"
#include "game/builds.hpp"
#include "game/env.hpp"
#include "game/nav_state.hpp"
#include "game/pause_mgr.hpp"
#include "game/phive.hpp"

using namespace gz;
using namespace gz::game;

namespace {

test::FakeMemory* g_mem = nullptr;
int g_no_hit_calls = 0;
int g_set_pos_calls = 0;
int g_set_vel_calls = 0;
Vec3 g_last_pos{};
Vec3 g_last_vel{};

void mock_force_no_hit(uptr body, bool enable) noexcept {
  ++g_no_hit_calls;
  auto flags = g_mem->read<u64>(body + 0x70).value_or(0);
  if (enable)
    flags |= (1ull << 11);
  else
    flags &= ~(1ull << 11);
  (void)g_mem->write<u64>(body + 0x70, flags);
}

void mock_set_pos(uptr /*prop*/, const Vec3* pos) noexcept {
  ++g_set_pos_calls;
  g_last_pos = *pos;
}

void mock_set_vel(uptr body, const Vec3* vel) noexcept {
  ++g_set_vel_calls;
  g_last_vel = *vel;
  (void)g_mem->write<Vec3>(body + 0xE0, *vel);
}

void test_cct_and_phive() {
  test::FakeMemory mem;
  g_mem = &mem;
  const auto& build = kBuilds[1];
  const uptr kMain = 0x10000000;
  const uptr kHolder = 0x20000000;
  const uptr kActor = 0x20010000;
  const uptr kComps = 0x20020000;
  const uptr kPhys = 0x20030000;
  const uptr kP1 = 0x20040000;
  const uptr kP2 = 0x20050000;
  const uptr kProp = 0x20060000;
  const uptr kBody1 = 0x20070000;
  const uptr kBody2 = 0x20080000;
  const uptr kLists = 0x20090000;
  const uptr kEntries = 0x200A0000;
  const uptr kResults = 0x200B0000;
  const uptr kRes0 = 0x200C0000;
  const uptr kPlayer = 0x200D0000;
  const uptr kBase = 0x200E0000;

  mem.add_region(kMain + build.link_paths[0].global, 0x100);
  mem.add_region(kHolder, build.link_paths[0].member + 0x100);
  mem.add_region(kActor, 0x400);
  mem.add_region(kComps, 0x400);
  mem.add_region(kPhys, 0x100);
  mem.add_region(kP1, 0x100);
  mem.add_region(kP2, 0x100);
  mem.add_region(kProp, 0x100);
  mem.add_region(kBody1, 0x400);
  mem.add_region(kBody2, 0x400);
  mem.add_region(kLists, 0x100);
  mem.add_region(kEntries, 0x100);
  mem.add_region(kResults, 0x100);
  mem.add_region(kRes0, 0x100);
  mem.add_region(kPlayer, 0x1A00);
  mem.add_region(kBase, 0x1A00);

  // Wire Link actor & CCT pointer chain.
  assert(mem.write<uptr>(kMain + build.link_paths[0].global, kHolder).has_value());
  assert(mem.write<uptr>(kHolder + build.link_paths[0].member, kActor).has_value());
  assert(mem.write<uptr>(kActor, kMain + build.vt_linkobj).has_value());
  assert(mem.write<f32>(kActor + 0x320, 42.5f).has_value());
  assert(mem.write<uptr>(kActor + 0x270, kComps).has_value());
  assert(mem.write<uptr>(kComps + 0x50, kPhys).has_value());
  assert(mem.write<uptr>(kComps + 0x358, kPlayer).has_value());
  assert(mem.write<uptr>(kComps + 0x2B8, kBase).has_value());
  assert(mem.write<uptr>(kPlayer + 0x18, kActor).has_value());
  assert(mem.write<uptr>(kBase + 0x1340, kActor).has_value());

  assert(mem.write<uptr>(kPhys + 0x20, kP1).has_value());
  assert(mem.write<uptr>(kP1 + 0x10, kP2).has_value());
  assert(mem.write<uptr>(kP2 + 0x08, kProp).has_value());
  assert(mem.write<uptr>(kProp, kMain + build.vt_cct_property).has_value());
  assert(mem.write<uptr>(kProp + 0x20, kBody1).has_value());
  assert(mem.write<uptr>(kProp + 0x48, kResults).has_value());
  assert(mem.write<uptr>(kProp + 0x58, kLists).has_value());
  assert(mem.write<uptr>(kBody1, kMain + build.vt_cct_body).has_value());
  assert(mem.write<uptr>(kBody2, kMain + build.vt_cct_body).has_value());
  assert(mem.write<Vec3>(kBody1 + 0xE0, Vec3{1.0f, -9.8f, 2.0f}).has_value());

  // Attached-body list (2 stance bodies).
  assert(mem.write<u32>(kLists + 0x10, 2u).has_value());
  assert(mem.write<uptr>(kLists + 0x18, kEntries).has_value());
  assert(mem.write<uptr>(kEntries, kBody1).has_value());
  assert(mem.write<uptr>(kEntries + 8, kBody2).has_value());

  // Grounded state (slot 0 -> state 0 = supported).
  assert(mem.write<u32>(kResults + 0x58, 0u).has_value());
  assert(mem.write<uptr>(kResults + 0x40, kRes0).has_value());
  assert(mem.write<u32>(kRes0 + 0x10, 0u).has_value());

  const CctTestHooks hooks{
      .force_no_hit = &mock_force_no_hit,
      .set_position = &mock_set_pos,
      .set_velocity = &mock_set_vel,
      .set_rotation = nullptr,
  };
  cct_set_test_hooks(&hooks);
  cct_reset_state_for_test();
  set_active_env({&mem, kMain, &build});

  // Ground & velocity queries.
  auto on_g = cct_on_ground(kActor);
  assert(on_g.has_value() && *on_g);
  auto vel = cct_velocity(kActor);
  assert(vel.has_value() && vel->y < -9.0f);
  assert(cct_reset_vertical_velocity(kActor));
  assert(g_set_vel_calls == 1 && g_last_vel.y == 0.0f && g_last_vel.x == 1.0f);

  // Clear fall distance writes actor Y (42.5) into fall origins and zeros fall delta.
  assert(cct_clear_fall_distance(kActor));
  assert(mem.read<f32>(kPlayer + 0x18D4).value_or(0.0f) == 42.5f);
  assert(mem.read<f32>(kPlayer + 0x190C).value_or(1.0f) == 0.0f);
  assert(mem.read<f32>(kBase + 0x1898).value_or(0.0f) == 42.5f);

  // Noclip begin -> move -> stance body switch -> end restores both bodies.
  assert(!cct_noclip_active());
  assert(cct_noclip_begin());
  assert(cct_noclip_active());
  assert(g_no_hit_calls == 1);
  assert(cct_noclip_move(Vec3{10.0f, 20.0f, 30.0f}));
  assert(g_set_pos_calls == 1 && g_last_pos.y == 20.0f);

  // Simulate stance switch to kBody2.
  assert(mem.write<uptr>(kProp + 0x20, kBody2).has_value());
  assert(cct_noclip_move(Vec3{11.0f, 21.0f, 31.0f}));
  assert(g_no_hit_calls == 2);  // followed kBody2

  cct_noclip_end();
  assert(!cct_noclip_active());
  assert((mem.read<u64>(kBody1 + 0x70).value_or(0) & (1ull << 11)) == 0);
  assert((mem.read<u64>(kBody2 + 0x70).value_or(0) & (1ull << 11)) == 0);

  cct_set_test_hooks(nullptr);
  set_active_env({});
}

// --- Ported from the C tests (tests/cct.c): the real chain and lifetime logic against fake game
// objects, with queued physics API calls. Objects 0..11 are Link's chain (11: a second body), 12 the
// phive manager's global in main, 13..22 the phive/havok chain, 23 Link's holder, 24 his global.

constexpr usize kObjects = 25;
constexpr usize kObjectSize = 0x2000;
constexpr uptr kPortMain = 0x10000000;
const BuildOffsets& kPortBuild = kBuilds[1];

// Guest memory of fixed objects; one can be made unmapped (`blocked`), or all read-only.
class ObjectMemory final : public platform::IMemory {
 public:
  std::array<std::array<u8, kObjectSize>, kObjects> bytes{};
  std::array<uptr, kObjects> base{};
  uptr blocked = 0;
  bool read_only = false;

  void begin_frame() noexcept override {}
  bool is_mapped(uptr addr, usize size, platform::MemPerms perm) noexcept override {
    const bool write = (perm.raw() & static_cast<u32>(platform::MemPerm::Write)) != 0;
    return find(addr, size) != nullptr && !(read_only && write);
  }
  Result<void, platform::MemError> read_bytes(uptr addr, std::span<u8> out) noexcept override {
    u8* p = find(addr, out.size());
    if (!p)
      return Err(platform::MemError::Unmapped);
    std::memcpy(out.data(), p, out.size());
    return {};
  }
  Result<void, platform::MemError> write_bytes(uptr addr, std::span<const u8> in) noexcept override {
    u8* p = read_only ? nullptr : find(addr, in.size());
    if (!p)
      return Err(platform::MemError::Unmapped);
    std::memcpy(p, in.data(), in.size());
    return {};
  }

 private:
  u8* find(uptr addr, usize size) noexcept {
    if (addr < 0x1000u || size > ~uptr{0} - addr)
      return nullptr;
    for (usize i = 0; i < kObjects; ++i) {
      if (base[i] != blocked && addr >= base[i] && addr + size <= base[i] + kObjectSize)
        return bytes[i].data() + (addr - base[i]);
    }
    return nullptr;
  }
};

ObjectMemory g_obj;
uptr g_port_actor = 0;
unsigned g_toggles = 0, g_toggles2 = 0, g_moves = 0, g_velocity_resets = 0;
Vec3 g_port_last_position{}, g_port_last_velocity{};

uptr A(usize n) { return g_obj.base[n]; }
void putp(usize i, u32 off, u64 p) { std::memcpy(g_obj.bytes[i].data() + off, &p, 8); }
void put32(usize i, u32 off, u32 v) { std::memcpy(g_obj.bytes[i].data() + off, &v, 4); }
template <typename T>
T get(usize i, u32 off) {
  T v{};
  std::memcpy(&v, g_obj.bytes[i].data() + off, sizeof(T));
  return v;
}
uptr vt(u32 off) { return kPortMain + off; }

// The body's collision is off by the same test as phive.cpp: the queued flag first.
bool no_hit(usize i) {
  const uptr pending = get<u64>(i, 0x60);
  if (pending == A(8) && (get<u64>(8, 0x100) & (1ull << 19)) != 0)
    return (get<u32>(8, 0xF8) & 1u) != 0;
  return (get<u64>(i, 0x70) & (1ull << 11)) != 0;
}

void port_no_hit(uptr body, bool on) noexcept {
  if (body == A(11)) {  // the second body: no queue, applied at once
    ++g_toggles2;
    putp(11, 0x70, on ? 1ull << 11 : 0);
    return;
  }
  assert(body == A(6));
  ++g_toggles;
  putp(8, 0x100, 1ull << 19);
  put32(8, 0xF8, on ? 1u : 0u);  // queued state; the applied body flag deliberately stays unchanged
}

void port_position(uptr property, const Vec3* p) noexcept {
  assert(property == A(5));
  ++g_moves;
  g_port_last_position = *p;
}

void port_velocity(uptr body, const Vec3* v) noexcept {
  assert(body == A(6));
  ++g_velocity_resets;
  g_port_last_velocity = *v;
}

const CctTestHooks kPortHooks{
    .force_no_hit = &port_no_hit,
    .set_position = &port_position,
    .set_velocity = &port_velocity,
    .set_rotation = nullptr,
};

void port_set_actor(uptr actor) {
  g_port_actor = actor;
  putp(23, kPortBuild.link_paths[0].member, actor);
  const uptr linkobj = vt(kPortBuild.vt_linkobj);
  std::memcpy(g_obj.bytes[0].data() + (actor - A(0)), &linkobj, 8);
}

void port_reset() {
  for (auto& o : g_obj.bytes)
    o.fill(0);
  for (usize i = 0; i < kObjects; ++i)
    g_obj.base[i] = 0x20000000u + i * 0x10000u;
  g_obj.base[12] = kPortMain + kPortBuild.phive_mgr_ptr;
  g_obj.base[24] = kPortMain + kPortBuild.link_paths[0].global;
  g_obj.blocked = 0;
  g_obj.read_only = false;
  cct_reset_state_for_test();
  g_toggles = g_toggles2 = g_moves = g_velocity_resets = 0;
  putp(24, 0, A(23));
  port_set_actor(A(0));
  putp(0, 0x270, A(1));
  putp(1, 0x50, A(2));
  putp(2, 0x20, A(3));
  putp(3, 0x10, A(4));
  putp(4, 8, A(5));
  putp(5, 0, vt(kPortBuild.vt_cct_property));
  putp(5, 0x20, A(6));
  putp(5, 0x58, A(4));
  putp(6, 0, vt(kPortBuild.vt_cct_body));
  putp(6, 0x60, A(8));
  put32(4, 0x10, 1);
  putp(4, 0x18, A(7));
  putp(7, 0, A(6));
  putp(5, 0x48, A(2));
  putp(2, 0x40, A(1));
  putp(1, 0x358, A(9));
  putp(1, 0x2B8, A(10));
  putp(9, 0x18, A(0));
  putp(10, 0x1340, A(0));
}

void test_port_fall() {
  port_reset();
  const uptr actor = g_port_actor;
  const Vec3 velocity{3, -60, -2};
  std::memcpy(g_obj.bytes[6].data() + 0xE0, &velocity, sizeof(velocity));
  assert(cct_reset_vertical_velocity(actor));
  assert(g_velocity_resets == 1 && g_port_last_velocity.x == 3 && g_port_last_velocity.y == 0 &&
         g_port_last_velocity.z == -2);
  assert(!cct_reset_vertical_velocity(actor + 8) && g_velocity_resets == 1);
  g_obj.blocked = A(6);
  assert(!cct_reset_vertical_velocity(actor));
  g_obj.blocked = 0;
  auto grounded = cct_on_ground(actor);
  assert(grounded.has_value() && *grounded);
  put32(1, 0x10, 1);
  grounded = cct_on_ground(actor);
  assert(grounded.has_value() && !*grounded);
  put32(2, 0x58, 3);
  assert(!cct_on_ground(actor).has_value());

  const f32 y = 90;
  std::memcpy(g_obj.bytes[0].data() + 0x320, &y, 4);
  put32(9, 0x18E8, 0x7F7FFFFF);  // JS Height must remain untouched
  assert(cct_clear_fall_distance(actor));
  assert(get<f32>(9, 0x18D4) == y && get<f32>(9, 0x18E0) == y);
  assert(get<f32>(9, 0x190C) == 0 && get<f32>(10, 0x189C) == 0);
  assert(get<f32>(10, 0x1898) == y && get<u32>(9, 0x18E8) == 0x7F7FFFFFu);
  for (int invalid = 0; invalid < 4; ++invalid) {
    port_reset();
    if (invalid == 0)
      g_obj.blocked = A(9);
    if (invalid == 1)
      putp(10, 0x1340, actor + 8);
    if (invalid == 2)
      g_obj.read_only = true;
    if (invalid == 3)
      put32(0, 0x320, 0x7FC00000);
    const auto before = g_obj.bytes;
    assert(!cct_clear_fall_distance(actor));
    assert(before == g_obj.bytes);
  }
}

void setup_havok(u32 world_idx, u32 body_id, u32 body_cap, u32 motion_id, u32 motion_cap) {
  const u32 body_idx = body_id & 0xFFFFFFu;
  putp(12, 0, A(13));
  putp(13, 0, A(14));
  putp(14, 0xC0, A(15));
  putp(15, 0xC8 + world_idx * 8u, A(16));
  putp(16, 0xE0, A(17));
  putp(6, 0x70, static_cast<u64>(world_idx) << 5);
  putp(6, 0x78, A(22));
  putp(22, 0x8, body_id);
  put32(17, 0x130, body_cap);
  putp(17, 0x48, A(18));
  putp(18, (body_idx / 42u) * 8u, A(19));
  const u32 b_off = (body_idx % 42u) * 0xC0u;
  putp(19, b_off + 0xB8, A(6));
  put32(19, b_off + 0x80, motion_id);
  put32(17, 0x798, motion_cap);
  putp(17, 0x708, A(20));
  putp(20, (motion_id >> 6) * 8u, A(21));
  const u32 m_off = (motion_id & 0x3Fu) * 0x80u;
  put32(21, m_off + 0x60, body_id);
}

void test_port_motion_record() {
  port_reset();
  setup_havok(0, 0x0700002Bu, 64, 65, 128);  // body block 1 slot 1 (43), motion block 1 slot 1 (65)
  assert(cct_motion_record() == A(21) + 0x80u + 0x10u);

  port_reset();
  setup_havok(1, 0x02000005u, 10, 3, 8);  // world_idx = 1
  assert(cct_motion_record() == A(21) + 3u * 0x80u + 0x10u);

  for (usize i = 12; i <= 22; ++i) {
    port_reset();
    setup_havok(0, 0x0700002Bu, 64, 65, 128);
    g_obj.blocked = A(i);
    assert(cct_motion_record() == 0);
  }
  port_reset();
  setup_havok(0, 0x0700002Bu, 64, 65, 128);
  g_obj.read_only = true;
  assert(cct_motion_record() == 0);
  port_reset();
  setup_havok(0, 0x0700002Bu, 64, 65, 128);
  putp(22, 0x8, ~0ull);
  assert(cct_motion_record() == 0);
  putp(22, 0x8, 0x01FFFFFFull);
  assert(cct_motion_record() == 0);
  port_reset();
  setup_havok(0, 0x0700002Bu, 43, 65, 128);  // body_idx == body_cap
  assert(cct_motion_record() == 0);
  port_reset();
  setup_havok(0, 0x0700002Bu, 64, 65, 128);
  putp(19, 0xC0u + 0xB8u, A(11));  // wrong body backpointer
  assert(cct_motion_record() == 0);
  port_reset();
  setup_havok(0, 0x0700002Bu, 64, 0, 128);  // motion_id == 0
  assert(cct_motion_record() == 0);
  port_reset();
  setup_havok(0, 0x0700002Bu, 64, 65, 128);
  put32(19, 0xC0u + 0x80u, 0x7FFFFFFFu);
  assert(cct_motion_record() == 0);
  put32(19, 0xC0u + 0x80u, 128u);  // motion_id == motion_cap
  assert(cct_motion_record() == 0);
  put32(19, 0xC0u + 0x80u, 65u);
  put32(17, 0x798, 0x80000000u);  // signed negative motion_cap
  assert(cct_motion_record() == 0);
  put32(17, 0x798, 128u);
  put32(21, 0x80u + 0x60u, 0x0800002Bu);  // wrong body_id on the motion
  assert(cct_motion_record() == 0);
}

void test_port_noclip() {
  Vec3 p{2, 100, -3};
  port_reset();
  assert(cct_noclip_begin() && g_toggles == 1);
  assert(cct_noclip_begin() && g_toggles == 1);
  assert(cct_noclip_move(p) && g_moves == 1 && g_port_last_position.x == p.x &&
         g_port_last_position.y == p.y && g_port_last_position.z == p.z);
  assert(g_toggles == 1);  // a pending enable prevents repeated requests
  cct_noclip_end();
  assert(!cct_noclip_active() && g_toggles == 2 && !no_hit(6));
  cct_noclip_end();
  assert(g_toggles == 2);

  for (int queued = 0; queued < 2; ++queued) {
    port_reset();
    if (queued) {
      putp(8, 0x100, 1ull << 19);
      put32(8, 0xF8, 1);
    } else {
      putp(6, 0x70, 1ull << 11);
    }
    assert(cct_noclip_begin());
    cct_noclip_end();
    assert(g_toggles == 0);  // already-disabled collision is kept
  }
  for (usize i = 0; i < 9; ++i) {
    port_reset();
    g_obj.blocked = A(i);
    assert(!cct_noclip_begin() && !cct_noclip_active() && g_toggles == 0);
  }
  port_reset();
  g_obj.read_only = true;
  assert(!cct_noclip_begin());
  port_reset();
  putp(5, 0, vt(kPortBuild.vt_cct_body));
  assert(!cct_noclip_begin());
  port_reset();
  putp(6, 0, 0);
  assert(!cct_noclip_begin());
  port_reset();
  put32(4, 0x10, 129);
  assert(!cct_noclip_begin());
  port_reset();
  putp(1, 0x50, ~0ull);
  assert(!cct_noclip_begin());
  port_reset();
  assert(cct_noclip_begin());
  g_obj.blocked = A(1);
  assert(!cct_noclip_move(p));
  cct_noclip_end();
  assert(cct_noclip_active() && g_toggles == 1);  // retried after a temporary unavailability
  g_obj.blocked = 0;
  cct_noclip_end();
  assert(!cct_noclip_active() && g_toggles == 2);
  port_reset();
  assert(cct_noclip_begin());
  port_set_actor(A(0) + 8);  // a new actor with the same-looking reused controller
  putp(0, 0x278, A(1));
  assert(!cct_noclip_move(p));
  cct_noclip_end();
  assert(g_toggles == 1 && !cct_noclip_active());  // no writes to a replaced owner

  // A ledge grab makes the second body current: the bypass follows, and both get their own modes back.
  for (int scenario = 0; scenario < 3; ++scenario) {
    port_reset();
    putp(11, 0, vt(kPortBuild.vt_cct_body));
    put32(4, 0x10, 2);
    putp(7, 8, A(11));
    if (scenario == 2)
      putp(11, 0x70, 1ull << 11);  // already without collision
    assert(cct_noclip_begin() && g_toggles == 1 && g_toggles2 == 0);
    putp(5, 0x20, A(11));
    if (scenario == 0) {  // turned off before another frame moved him
      cct_noclip_end();
      assert(!cct_noclip_active() && g_toggles == 2 && g_toggles2 == 0 && !no_hit(6) && !no_hit(11));
      continue;
    }
    assert(cct_noclip_move(p) && cct_noclip_active() && no_hit(11));
    assert(g_toggles2 == (scenario == 2 ? 0u : 1u));
    putp(5, 0x20, A(6));  // and back
    assert(cct_noclip_begin() && cct_noclip_move(p) && g_toggles == 1);
    putp(5, 0x20, A(11));
    cct_noclip_end();
    assert(!cct_noclip_active() && g_toggles == 2 && !no_hit(6));
    assert(no_hit(11) == (scenario == 2) && g_toggles2 == (scenario == 2 ? 0u : 2u));
  }
  port_reset();
  assert(cct_noclip_begin());
  p.y = NAN;
  assert(!cct_noclip_move(p) && g_moves == 0);
  p.y = INFINITY;
  assert(!cct_noclip_move(p));
  p.y = 100000;
  assert(!cct_noclip_move(p));
}

void test_ported_cct() {
  cct_set_test_hooks(&kPortHooks);
  set_active_env({&g_obj, kPortMain, &kPortBuild});
  test_port_fall();
  test_port_motion_record();
  test_port_noclip();
  cct_reset_state_for_test();
  cct_set_test_hooks(nullptr);
  set_active_env({});
}

void test_pause_mgr() {
  test::FakeMemory mem;
  const auto& build = kBuilds[1];
  const uptr kMain = 0x10000000;
  const uptr kMgr = 0x30000000;
  const uptr kTable = 0x30010000;

  mem.add_region(kMain + build.pause_mgr_ptr, 0x100);
  mem.add_region(kMgr, 0x100);
  mem.add_region(kTable, 20 * 0x20);

  assert(mem.write<uptr>(kMain + build.pause_mgr_ptr, kMgr).has_value());
  assert(mem.write<u64>(kMgr, 20ull).has_value());
  assert(mem.write<uptr>(kMgr + 8, kTable).has_value());

  // Populate 20 strictly sorted IDs containing kPauseDebug and kPauseGame.
  std::array<u32, 20> ids{};
  for (usize i = 0; i < 20; ++i)
    ids[i] = static_cast<u32>(0x10000000u + i * 0x05000000u);
  ids[5] = kPauseDebug;  // 0x2D67E2DA
  ids[18] = kPauseGame;  // 0xBA597383
  ids[19] = 0xFBAD2D6Au;
  for (usize i = 0; i < 20; ++i) {
    const uptr e = kTable + i * 0x20;
    assert(mem.write<u32>(e + 0x08, ids[i]).has_value());
    assert(mem.write<u32>(e + 0x0C, 0x10u).has_value());
    assert(mem.write<u32>(e + 0x10, 0x20u).has_value());
    assert(mem.write<u32>(e + 0x14, 0x01u).has_value());
  }

  set_active_env({&mem, kMain, &build});
  assert(pause_id("0xBA597383") == kPauseGame);
  assert(pause_count(kPauseDebug).value_or(-1) == 0);
  assert(pause_freeze(true));
  assert(pause_count(kPauseDebug).value_or(-1) == 1);
  // Third mask word has 0x01 | 0x02 = 0x03 propagated to mgr+0x38.
  assert(mem.read<u32>(kMgr + 0x38).value_or(0) == 0x03u);
  assert(pause_freeze(false));
  assert(pause_count(kPauseDebug).value_or(-1) == 0);
  assert(mem.read<u32>(kMgr + 0x38).value_or(1) == 0u);
  set_active_env({});
}

}  // namespace

int main() {
  test_cct_and_phive();
  test_ported_cct();
  test_pause_mgr();
  std::printf("test_cct: all checks passed\n");
  return 0;
}
