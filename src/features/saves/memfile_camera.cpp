#include "features/saves/memfile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

#include "core/math.hpp"
#include "game/camera.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"

namespace gz::features {

namespace {

using platform::MemPerm;

constexpr u32 kCameraBegin = 0x450u;
constexpr u32 kCameraEnd = 0x914u;
constexpr u32 kCameraViewBytes = 0x28u;
constexpr u32 kCameraTurnOff = 0x7F0u;
constexpr u32 kActionWindow = 0x800000u;
constexpr uptr kMainVtableMax = 0x6000000u;

constexpr std::array<u16, 5> kCameraViews = {0x450, 0x478, 0x4A0, 0x4C8, 0x4F0};
struct Range {
  u16 offset, size;
};
constexpr std::array<Range, 9> kCameraOrbit = {{
    {0x868, 0x30}, {0x898, 8}, {0x8A0, 4}, {0x8A4, 8}, {0x8AC, 4}, {0x8BC, 8}, {0x8C4, 4},
    {0x90C, 4}, {0x910, 4},
}};
struct Span {
  u16 begin, end;
};
constexpr std::array<Span, 2> kCompHeadRanges = {{{0x130, 0x1B4}, {0x208, 0x2F0}}};
constexpr std::array<Span, 3> kActionRanges = {{{0x14C, 0x170}, {0x188, 0x1A8}, {0x1C4, 0x1C8}}};

constinit bool g_log_why = false;
constinit std::array<uptr, kCameraActionsMax> g_put_actions{};
constinit i32 g_put_action_count = 0;

platform::IMemory& mem() noexcept { return *game::active_env().mem; }

uptr ptr(uptr addr) noexcept { return mem().read_ptr(addr).value_or(0); }

bool mapped(uptr addr, usize n, bool write = false) noexcept {
  return mem().is_mapped(addr, n, write ? platform::MemPerms{MemPerm::ReadWrite} : MemPerm::Read);
}

bool plain_float(f32 f) noexcept {
  const f32 a = f < 0 ? -f : f;
  return f == f && (a == 0 || (a > 1e-4f && a < 1e6f));
}

uptr camera_component(uptr actor, const char*& why) noexcept {
  const auto& env = game::active_env();
  if (!actor || (actor & 7u) || !mapped(actor + game::off::kActorComponents, 8)) {
    why = "no actor";
    return 0;
  }
  const uptr comps = ptr(actor + game::off::kActorComponents);
  if (!comps || (comps & 7u) || !mapped(comps + game::off::kPlayerCameraComponent, 8)) {
    why = "no components";
    return 0;
  }
  const uptr camera_c = ptr(comps + game::off::kPlayerCameraComponent);
  const usize state_span = game::off::kPlayerCameraState + kCameraEnd;
  const usize need = std::max(state_span, kCameraCompHead);
  if (!camera_c || (camera_c & 7u) || !mapped(camera_c, need, true)) {
    why = "no camera component";
    return 0;
  }
  const uptr vtable = ptr(camera_c);
  if (vtable < env.main_base || vtable - env.main_base >= kMainVtableMax) {
    why = "the component's vtable isn't main's";
    return 0;
  }
  return camera_c;
}

struct CameraLookup {
  uptr camera_c = 0, actor = 0, holder = 0, holder_actor = 0, link = 0;
};

// The player camera component and its actor: the camera holder's actor's when it has one, else
// Link's (`link` is asked only then). `why` says what was missing.
CameraLookup find_camera(uptr (*link)() noexcept, const char*& why) noexcept {
  CameraLookup f{};
  const auto& env = game::active_env();
  if (!env.valid())
    return f;
  if (env.build->player_camera_holder) {
    const uptr slot_p = ptr(env.main_base + env.build->player_camera_holder);
    f.holder = slot_p && mapped(slot_p, 8) ? ptr(slot_p) : 0;
    f.holder_actor = f.holder ? memfile_handle_actor(mem(), f.holder + 0x38u) : 0;
    f.camera_c = camera_component(f.holder_actor, why);
    if (f.camera_c)
      f.actor = f.holder_actor;
  }
  if (!f.camera_c) {
    f.link = link();
    f.camera_c = camera_component(f.link, why);
    if (f.camera_c)
      f.actor = f.link;
  }
  return f;
}

uptr resolve_camera(uptr* actor_out) noexcept {
  if (!game::active_env().valid())
    return 0;
  const char* why = "not known for this build";
  const CameraLookup f = find_camera(game::link_actor, why);
  if (g_log_why && !f.camera_c) {
    platform::log_printf("memfiles: player camera not found: %s (holder %lx actor %lx, Link %lx)", why,
                         static_cast<unsigned long>(f.holder), static_cast<unsigned long>(f.holder_actor),
                         static_cast<unsigned long>(f.link));
  }
  g_log_why = false;
  if (actor_out)
    *actor_out = f.actor;
  return f.camera_c;
}

uptr camera_c_now() noexcept { return resolve_camera(nullptr); }

uptr camera_state() noexcept {
  const uptr c = camera_c_now();
  return c ? c + game::off::kPlayerCameraState : 0;
}

bool camera_take(std::array<u8, kCameraBytes>& out) noexcept {
  const uptr state = camera_state();
  return state && mem().read_bytes(state + kCameraBegin, out).has_value();
}

bool camera_take_component(MemfileSlot& st) noexcept {
  const uptr camera_c = camera_c_now();
  if (!camera_c)
    return false;
  return mem().read_bytes(camera_c, st.comp_head).has_value() &&
         mem().read_bytes(camera_c + game::off::kPlayerCameraState + kCameraTurnOff, st.comp_turn)
             .has_value();
}

// Each f32 of [begin, end) copied from `src` to guest `dst` where both values are plain floats.
void copy_plain_floats(uptr dst, const u8* src, u32 begin, u32 end) noexcept {
  for (u32 o = begin; o < end; o += 4) {
    const f32 fa = load_le<f32>(src + o);
    const auto fb = mem().read<f32>(dst + o);
    if (fb && plain_float(fa) && plain_float(*fb))
      (void)mem().write<f32>(dst + o, fa);
  }
}

bool is_action(uptr p, uptr state) noexcept {
  const auto& env = game::active_env();
  if (!p || (p & 7u) || !mapped(p, kActionBytes, true) || ptr(p + 0x20) != state)
    return false;
  const uptr vt = ptr(p);
  return vt >= env.main_base && vt - env.main_base < kMainVtableMax;
}

void add_action_unique(std::array<uptr, kCameraActionsMax>& out, i32& n, uptr node) noexcept {
  if (std::ranges::contains(std::span(out).first(static_cast<usize>(n)), node))
    return;
  out[static_cast<usize>(n++)] = node;
}

// actor+0x270 -> +0x48 (AIComponent) -> +0x28 (AIControllerSet) -> entry+0x18 (AIControllerBase,
// +0x1F0 == actor) -> +0x18/+0x20 (unit slots, stride 0x18) -> unit (+0x08 == controller)
// +0x28/+0x30 (node slots, stride 0x18) -> node (+0x20 == state).
i32 camera_find_actions_direct(uptr actor, uptr state, std::array<uptr, kCameraActionsMax>& out) noexcept {
  const uptr comps = ptr(actor + game::off::kActorComponents);
  const uptr ai_comp = comps && !(comps & 7u) ? ptr(comps + 0x48) : 0;
  const uptr ctrl_set = ai_comp && !(ai_comp & 7u) ? ptr(ai_comp + 0x28) : 0;
  const u32 set_cnt = ctrl_set && !(ctrl_set & 7u) ? mem().read<u32>(ctrl_set).value_or(0) : 0;
  if (!set_cnt || set_cnt > 32)
    return 0;
  const uptr set_arr = ptr(ctrl_set + 0x08);
  if (!set_arr || (set_arr & 7u) || !mapped(set_arr, static_cast<usize>(set_cnt) * 8))
    return 0;

  i32 n = 0;
  for (u32 i = 0; i < set_cnt && n < static_cast<i32>(kCameraActionsMax); i++) {
    const uptr entry = ptr(set_arr + static_cast<usize>(i) * 8);
    const uptr ctrl_base = entry && !(entry & 7u) ? ptr(entry + 0x18) : 0;
    if (!ctrl_base || (ctrl_base & 7u) || !mapped(ctrl_base, 0x1F8) || ptr(ctrl_base + 0x1F0) != actor)
      continue;
    const u32 unit_cnt = mem().read<u32>(ctrl_base + 0x18).value_or(0);
    const uptr unit_slots = ptr(ctrl_base + 0x20);
    if (!unit_cnt || unit_cnt > 64 || !unit_slots || (unit_slots & 7u) ||
        !mapped(unit_slots, static_cast<usize>(unit_cnt) * 0x18))
      continue;
    for (u32 j = 0; j < unit_cnt && n < static_cast<i32>(kCameraActionsMax); j++) {
      const uptr unit = ptr(unit_slots + static_cast<usize>(j) * 0x18);
      if (!unit || (unit & 7u) || !mapped(unit, 0x40) || ptr(unit + 0x08) != ctrl_base)
        continue;
      const u32 node_cnt = mem().read<u32>(unit + 0x28).value_or(0);
      const uptr node_slots = ptr(unit + 0x30);
      if (!node_cnt || node_cnt > 1024 || !node_slots || (node_slots & 7u) ||
          !mapped(node_slots, static_cast<usize>(node_cnt) * 0x18))
        continue;
      for (u32 k = 0; k < node_cnt && n < static_cast<i32>(kCameraActionsMax); k++) {
        const uptr node = ptr(node_slots + static_cast<usize>(k) * 0x18);
        if (is_action(node, state))
          add_action_unique(out, n, node);
      }
    }
  }
  return n;
}

// A bounded scan around the component within its own writable memory region.
i32 camera_find_actions_scan(uptr camera_c, uptr state, std::array<uptr, kCameraActionsMax>& out) noexcept {
  const auto info = platform::region_at(camera_c);
  if (!info || !info->perm.has(MemPerm::Write))
    return 0;
  uptr lo = camera_c > info->base + kActionWindow ? camera_c - kActionWindow : info->base;
  uptr hi = info->base + info->size;
  if (hi < info->base)
    hi = ~uptr{0};
  if (camera_c <= ~uptr{0} - kActionWindow && hi > camera_c + kActionWindow)
    hi = camera_c + kActionWindow;
  lo = (lo + 7u) & ~uptr{7u};
  if (hi < lo + 0x28u)
    return 0;
  i32 n = 0;
  for (uptr w = lo + 0x20u; w + 8u <= hi && n < static_cast<i32>(kCameraActionsMax); w += 8u) {
    const uptr q = w - 0x20u;
    if (mem().read<u64>(w).value_or(0) == state && q + kActionBytes <= hi && is_action(q, state))
      out[static_cast<usize>(n++)] = q;
  }
  return n;
}

i32 camera_find_actions(std::array<uptr, kCameraActionsMax>& out) noexcept {
  uptr actor = 0;
  const uptr camera_c = resolve_camera(&actor);
  if (!camera_c || !actor)
    return 0;
  const uptr state = camera_c + game::off::kPlayerCameraState;
  i32 n = camera_find_actions_direct(actor, state, out);
  const char* how = "direct";
  if (!n) {
    n = camera_find_actions_scan(camera_c, state, out);
    how = "scan";
  }
  if (n)
    platform::log_printf("memfiles: %d camera action(s) found (%s)", n, how);
  else
    platform::log_printf("memfiles: no camera action node found");
  return n;
}

void camera_take_actions(MemfileSlot& st) noexcept {
  const auto& env = game::active_env();
  std::array<uptr, kCameraActionsMax> a{};
  st.camera_actions = camera_find_actions(a);
  for (i32 i = 0; i < st.camera_actions; i++) {
    const usize k = static_cast<usize>(i);
    st.action_vtable[k] = static_cast<u32>(ptr(a[k]) - env.main_base);
    st.action_node_idx[k] = mem().read<u16>(a[k] + 0x1C).value_or(0);
    (void)mem().read_bytes(a[k], st.action[k]);
  }
}

}  // namespace

uptr memfile_handle_actor(platform::IMemory& m, uptr handle) noexcept {
  if (!m.is_mapped(handle, 0x14u, MemPerm::Read) || m.read<i32>(handle + 0x10u).value_or(-1) == -1)
    return 0;
  const uptr entry = m.read_ptr(handle + 8u).value_or(0);
  if (!entry || (entry & 7u) || !m.is_mapped(entry, 0x4Cu, MemPerm::Read) ||
      m.read<u32>(entry + 0x48u).value_or(0) != m.read<u32>(handle + 0x10u).value_or(1)) {
    return 0;
  }
  return m.read_ptr(entry + 0x40u).value_or(0);
}

uptr memfile_camera_actor(uptr (*link)() noexcept) noexcept {
  const char* why = nullptr;
  return find_camera(link, why).actor;
}

void memfile_camera_log_why(bool on) noexcept { g_log_why = on; }

void memfile_camera_probe() noexcept { (void)camera_state(); }

void memfile_camera_take(MemfileSlot& st) noexcept {
  g_log_why = true;
  st.have_camera = camera_take(st.camera);
  st.have_component = camera_take_component(st);
  camera_take_actions(st);
  if (!memfile_camera_view(st.view))
    st.view.fill(0.0f);
}

bool memfile_camera_put(const MemfileSlot& st) noexcept {
  const auto& env = game::active_env();
  const uptr camera_c = camera_c_now();
  if (!camera_c)
    return false;
  const uptr state = camera_c + game::off::kPlayerCameraState;
  for (const auto& r : kCameraOrbit)
    (void)mem().write_bytes(state + r.offset, {st.camera.data() + r.offset - kCameraBegin, r.size});
  for (const u16 v : kCameraViews)
    (void)mem().write_bytes(state + v, {st.camera.data() + (0x450u - kCameraBegin), kCameraViewBytes});
  if (env.build->player_camera_snap)
    game::call_game<void(uptr)>(env.main_base, env.build->player_camera_snap, camera_c);
  return true;
}

void memfile_camera_put_component(const MemfileSlot& st) noexcept {
  const uptr camera_c = camera_c_now();
  if (!camera_c)
    return;
  for (const auto& r : kCompHeadRanges)
    copy_plain_floats(camera_c, st.comp_head.data(), r.begin, r.end);
  copy_plain_floats(camera_c + game::off::kPlayerCameraState + kCameraTurnOff, st.comp_turn.data(), 0,
                    kCameraTurnBytes);
}

void memfile_camera_put_actions(const MemfileSlot& st, bool find) noexcept {
  const auto& env = game::active_env();
  auto& a = g_put_actions;
  i32& n = g_put_action_count;
  const uptr state = camera_state();
  if (find)
    n = camera_find_actions(a);
  for (i32 i = 0; i < n; i++) {
    if (!state || !is_action(a[static_cast<usize>(i)], state)) {
      a[static_cast<usize>(i)] = a[static_cast<usize>(--n)];
      i--;
    }
  }
  for (i32 i = 0; i < n; i++) {
    const uptr node = a[static_cast<usize>(i)];
    const u32 vt = static_cast<u32>(ptr(node) - env.main_base);
    const u16 node_idx = mem().read<u16>(node + 0x1C).value_or(0);
    i32 match = -1;
    for (i32 k = 0; k < st.camera_actions && k < static_cast<i32>(kCameraActionsMax); k++) {
      const usize kk = static_cast<usize>(k);
      if (st.action_vtable[kk] == vt && st.action_node_idx[kk] == node_idx) {
        match = k;
        break;
      }
      if (match < 0 && st.action_vtable[kk] == vt)
        match = k;
    }
    if (match < 0)
      continue;
    for (const auto& r : kActionRanges)
      copy_plain_floats(node, st.action[static_cast<usize>(match)].data(), r.begin, r.end);
  }
}

bool memfile_camera_view(std::array<f32, 6>& out) noexcept {
  const uptr cam = game::active_camera();
  return cam && mapped(cam + 0x38, 24) && mem().read_bytes(cam + 0x38, bytes_of(out)).has_value();
}

// After an in-place load the camera's target eases towards Link's new place as if he'd moved
// fast: do what a map's arrival does instead, rebuilding the target from the actor it follows.
bool memfile_camera_arrive() noexcept {
  const auto& env = game::active_env();
  const uptr camera_c = camera_c_now();
  if (!camera_c || !env.build->player_camera_arrive || !mapped(camera_c + 0x38, 8))
    return false;
  const uptr followed = ptr(camera_c + 0x38);
  if (!followed || (followed & 7u) || !mapped(followed, 0xC8))
    return false;
  game::call_game<void(uptr)>(env.main_base, env.build->player_camera_arrive, camera_c);
  return true;
}

bool memfile_camera_at_gap(const f32* a, std::array<f32, 3>& last_at, f32& gap, f32& moved) noexcept {
  std::array<f32, 6> v{};
  if (!memfile_camera_view(v))
    return false;
  gap = moved = 0;
  for (usize i = 0; i < 3; i++) {
    const f32 d = v[3 + i] > a[i] ? v[3 + i] - a[i] : a[i] - v[3 + i];
    const f32 m = v[3 + i] > last_at[i] ? v[3 + i] - last_at[i] : last_at[i] - v[3 + i];
    gap = std::max(gap, d);
    moved = std::max(moved, m);
    last_at[i] = v[3 + i];
  }
  return true;
}

bool memfile_camera_angle_off(const MemfileSlot& st, f32& deg) noexcept {
  std::array<f32, 6> v{};
  if (!memfile_camera_view(v))
    return false;
  std::array<f32, 3> a{}, b{};
  for (usize i = 0; i < 3; i++) {
    a[i] = v[i] - v[3 + i];
    b[i] = st.view[i] - st.view[3 + i];
  }
  const f32 cx = a[1] * b[2] - a[2] * b[1], cy = a[2] * b[0] - a[0] * b[2], cz = a[0] * b[1] - a[1] * b[0];
  const f32 dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
  const f32 cross = fast_sqrtf(cx * cx + cy * cy + cz * cz);
  if (cross == 0 && dot == 0)
    return false;
  deg = std::atan2(cross, dot) * kRadToDeg;
  return true;
}

bool memfile_camera_drawn() noexcept {
  const uptr state = camera_state();
  std::array<f32, 6> v{};
  std::array<f32, 3> e{};
  if (!state || !memfile_camera_view(v) || !mem().read_bytes(state + 0x450, bytes_of(e)))
    return false;
  for (usize i = 0; i < 3; i++)
    if (v[i] - e[i] > 0.05f || e[i] - v[i] > 0.05f)
      return false;
  return true;
}

}  // namespace gz::features
