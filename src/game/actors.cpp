#include "game/actors.hpp"
#include "game/offsets.hpp"

#include <algorithm>
#include <array>

#include "core/math.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

constexpr int kWalkMaxDepth = 64;
constexpr int kWalkMaxVisits = 4096;



constexpr i32 kRingLookMax = 16;
constexpr u32 kInvincibleFromStart = 0xE89F6A7Cu;  // the ring entry of an actor that's never hurt
constexpr uptr kMainSizeMax = 0x5000000u;  // main's image is smaller than this

constexpr u32 kBymlMagic = 0x4259u;
constexpr u32 kBymlDict = 0xC1u;
constexpr u32 kBymlStrings = 0xC2u;
constexpr u32 kBymlString = 0xA0u;
constexpr u32 kBymlMaxEntries = 256u;

constexpr u32 kDeathFallIntoAbyss = 8u;
constexpr u32 kDeleteAsAi = 0u;
constexpr u32 kCreateQueue = 0u;
constexpr u32 kNodeQueue = 1u;
constexpr u32 kHandleMade = 3u;
constexpr u32 kHandleFailed = 4u;
constexpr u8 kCreatePos = 1u;
constexpr u8 kCreateRot = 2u;

constexpr u32 kQuadrupedCanRodeo = 0x8u;

struct ActorCreateArg {
  f32 pos[3];
  f32 rot[9];
  f32 scale[3];
  u32 pad3c;
  const char* instance_name;
  u8 opt[0x50];
  u8 flags;
  u8 pad[7];
};
static_assert(sizeof(ActorCreateArg) == 0xA0, "ActorCreateArg must be 0xA0 bytes");

bool readable(const GameEnv& env, uptr addr, usize size) noexcept {
  return addr != 0 && (addr & 7u) == 0 && env.mem->is_mapped(addr, size, platform::MemPerm::Read);
}

bool in_main(const GameEnv& env, uptr addr) noexcept {
  return addr >= env.main_base && addr - env.main_base < kMainSizeMax;
}

// The actor tree in order, as the game walks it: an iterative walk with a stack of the nodes still
// to visit, each node's whole same-key chain, at most kWalkMaxVisits entries in all; a tree deeper
// than kWalkMaxDepth isn't one any more and ends the walk. `visit` returns false to stop.
template <typename Visitor>
void walk_actor_tree(const GameEnv& env, Visitor&& visit) noexcept {
  if (!env || !env.build->actor_mgr_ptr)
    return;
  auto& mem = *env.mem;
  const uptr mgr = mem.read_ptr(env.main_base + env.build->actor_mgr_ptr).value_or(0);
  if (!readable(env, mgr + off::kActorMgrRoot, 8))
    return;
  std::array<uptr, kWalkMaxDepth> stack{};
  int depth = 0;
  int visits = 0;
  uptr node = env.read_ptr(mgr, off::kActorMgrRoot);
  while ((node || depth) && visits < kWalkMaxVisits) {
    while (node && depth < kWalkMaxDepth) {
      if (!readable(env, node, 16))
        return;
      stack[static_cast<usize>(depth++)] = node;
      node = env.read_ptr(node, off::kActorNodeLeft);
    }
    if (node)
      return;
    node = stack[static_cast<usize>(--depth)];
    for (uptr entry = node - off::kActorEntryNode.off; entry && visits < kWalkMaxVisits;
         entry = env.read_ptr(entry, off::kActorEntryNextDup)) {
      ++visits;
      if (!readable(env, entry, off::kActorEntrySize))
        break;
      if (const uptr actor = env.read_ptr(entry, off::kActorEntryActor))
        if (!visit(env.ptr(actor)))
          return;
    }
    node = env.read_ptr(node, off::kActorNodeRight);
  }
}

// The Life component itself, when its fields can be read.
uptr life_of(const GameEnv& env, uptr actor) noexcept {
  const uptr comps = readable(env, actor + off::kActorComponents, 8)
                         ? env.read_ptr(actor, off::kActorComponents)
                         : 0;
  const uptr life = readable(env, comps + off::kCompBase, 8)
                        ? env.read_ptr(comps, off::kCompBase)
                        : 0;
  return life && readable(env, life, off::kLifeReadable) ? life : 0;
}

// The life component's timed invincibility object, when it's the class Link's is.
uptr life_timers(const GameEnv& env, uptr life) noexcept {
  auto& mem = *env.mem;
  const uptr timers = env.read_ptr(life, off::kLifeTimers);
  if (!readable(env, timers, off::kTimerSlots.off + off::kTimerSlotCount * off::kTimerSlotSize))
    return 0;
  const uptr vt = mem.read_ptr(timers).value_or(0);
  if (!in_main(env, vt))
    return 0;
  const uptr link = link_actor();
  const uptr link_life = link ? life_of(env, link) : 0;
  const uptr link_timers = link_life ? env.read_ptr(link_life, off::kLifeTimers) : 0;
  if (!readable(env, link_timers, 8) || mem.read_ptr(link_timers).value_or(0) != vt)
    return 0;
  return timers;
}

// Whether the life component is invincible now (a timer running, or a reason in either ring);
// `from_start` when a reason is that it's never hurt (its life then means nothing).
bool life_invincible(const GameEnv& env, uptr life, bool& from_start) noexcept {
  auto& mem = *env.mem;
  bool invincible = false;
  from_start = false;
  if (const uptr timers = life_timers(env, life))
    for (u32 k = 0; k < off::kTimerSlotCount; ++k) {
      const f32 left = mem.read<f32>(timers + off::kTimerSlots + k * off::kTimerSlotSize).value_or(0.0f);
      if (left > 0.0f && left < 100000.0f)
        invincible = true;
    }
  for (const auto ring_off : {off::kLifeInvRing0, off::kLifeInvRing1}) {
    const uptr ring = life + ring_off;
    const i32 count = env.read_or(ring, off::kRingCount);
    if (count <= 0)
      continue;
    invincible = true;
    const i32 capacity = env.read_or(ring, off::kRingCapacity);
    const i32 first = env.read_or(ring, off::kRingFirst, -1);
    const uptr data = env.read_or(ring, off::kRingData);
    if (capacity <= 0 || count > capacity || first < 0 || first >= capacity || data == 0 ||
        (data & 3) ||
        !mem.is_mapped(data, static_cast<usize>(capacity) * 4u, platform::MemPerm::Read))
      continue;
    for (i32 i = 0; i < count && i < kRingLookMax; ++i)
      if (mem.read<u32>(data + static_cast<uptr>((first + i) % capacity) * 4u).value_or(0) ==
          kInvincibleFromStart)
        from_start = true;
  }
  return invincible;
}

bool read_actor_info(const GameEnv& env, platform::GamePtr<void> actor, ActorInfo& info) noexcept {
  info = {};
  info.ptr = actor.addr();
  const uptr addr = actor.addr();
  if (!readable(env, addr, off::kActorPos.end()))
    return false;
  if (auto id = env.read_opt(addr, off::kActorId); id.has_value())
    info.id = *id;
  if (auto st = env.read_opt(addr, off::kActorState); st.has_value())
    info.state = *st;
  if (auto pos = env.read_opt(addr, off::kActorPos); pos.has_value())
    info.pos = *pos;

  if (const uptr name_ptr = env.read_ptr(addr, off::kActorName)) {
    if (const auto name = env.read_cstr<64>(name_ptr))  // (one at a region's end too)
      info.name.assign(name->view());
  }
  if (info.name.empty())
    info.name.assign("?");

  // A Life component's vtable isn't required to be vt_life (Link's): an enemy's may be a kind of
  // it. Its two parameter objects (current and max life) must be objects of the game's, with a vtable
  // in main.
  auto& mem = *env.mem;
  const bool comps_ok = readable(env, addr + off::kActorComponents, 8);
  const uptr comps = comps_ok ? env.read_ptr(addr, off::kActorComponents) : 0;
  const bool slot_ok = comps_ok && readable(env, comps + off::kCompBase, 8);
  const uptr life = slot_ok ? env.read_ptr(comps, off::kCompBase) : 0;
  if (!slot_ok) {
    info.life_read = LifeRead::NoComponents;
  } else if (!life) {
    info.life_read = LifeRead::NoLifeComponent;
  } else if (!readable(env, life, off::kLifeMax.end())) {
    info.life_read = LifeRead::Unreadable;
  } else {
    const uptr cur = env.read_ptr(life, off::kLifeCurrent);
    const uptr top = env.read_ptr(life, off::kLifeMax);
    if (readable(env, cur, off::kParamValue.end()) && readable(env, top, off::kParamValue.end()) &&
        in_main(env, mem.read_ptr(cur).value_or(0)) && in_main(env, mem.read_ptr(top).value_or(0))) {
      info.hp = env.read_or(cur, off::kParamValue);
      info.max_hp = env.read_or(top, off::kParamValue);
      info.has_life = true;
      info.life_read = LifeRead::Ok;
    } else {
      info.life_read = LifeRead::NoValues;
    }
  }
  if (info.has_life) {
    bool from_start = false;
    if (const uptr l = life_of(env, addr))
      info.invincible = life_invincible(env, l, from_start);
    const uptr death = readable(env, comps + off::kCompDeath, 8)
                           ? env.read_ptr(comps, off::kCompDeath)
                           : 0;
    const bool has_death = death && readable(env, death, off::kComponentActor.end()) &&
                           env.read_ptr(death, off::kComponentActor) == addr;
    info.killable = !from_start && has_death;
  }
  info.killable = info.killable && info.has_life && info.max_hp > 0;
  return true;
}

bool read_byml_string(const GameEnv& env, uptr table, u32 idx, FixedString<64>& out) noexcept {
  out.clear();
  if ((table & 3u) != 0)
    return false;
  auto head = env.ptr<u32>(table).read();
  if (!head.has_value() || (*head & 0xFFu) != kBymlStrings || idx >= (*head >> 8))
    return false;
  auto off = env.ptr<u32>(table + 4u + 4u * idx).read();
  if (!off.has_value())
    return false;
  const uptr s = table + *off;
  for (usize i = 0; i < 63; ++i) {
    auto ch = env.ptr<char>(s + i).read();
    if (!ch.has_value())
      return false;
    if (*ch == '\0')
      return true;
    out.push_back(*ch);
  }
  return true;
}

// True for actors in the running state band (spawned/updating), false if unreadable.
bool is_running(platform::GamePtr<void> actor) noexcept {
  const auto st = active_env().read_opt(actor.addr(), off::kActorState);
  return st.has_value() && *st >= kActorStateRunning && *st <= kActorStateRunningLast;
}

bool delete_actor(const GameEnv& env, uptr actor) noexcept {
  return call_game<bool(uptr, u32)>(env.main_base, env.build->actor_delete, actor, kDeleteAsAi);
}

bool is_deletable_name(std::string_view name) noexcept {
  return name.starts_with("Npc_") || name.starts_with("Obj_") || name.starts_with("Item_");
}

bool spawn_request(std::string_view name, Vec3 pos, f32 yaw_degrees, uptr* handle, u32 queue,
                   u32* result) noexcept {
  u32 local_res = ~0u;
  if (result)
    *result = local_res;
  const auto& env = active_env();
  if (!env || name.empty())
    return false;
  auto mgr = env.main_ptr(env.build->actor_create_mgr_ptr).follow();
  if (!mgr.has_value() || !env.mem->is_mapped(mgr->addr(), 0x110, platform::MemPerm::Read))
    return false;

  const f32 a = yaw_degrees * kDegToRad;
  const f32 s = sinf(a);
  const f32 c = cosf(a);

  ActorCreateArg arg{};
  arg.pos[0] = pos.x;
  arg.pos[1] = pos.y;
  arg.pos[2] = pos.z;
  const std::array<f32, 9> rot = {c, 0.0f, s, 0.0f, 1.0f, 0.0f, -s, 0.0f, c};
  std::ranges::copy(rot, arg.rot);
  arg.instance_name = "";
  arg.flags = kCreatePos | kCreateRot;

  FixedString<64> name_cstr(name);
  const char* the_name = name_cstr.c_str();
  const bool ok = call_game<bool(uptr, const char* const*, const ActorCreateArg*, uptr*, u32, uptr,
                                 uptr, uptr, bool, u32*, uptr*)>(
      env.main_base, env.build->actor_create, mgr->addr(), &the_name, &arg, handle, queue, 0, 0, 0,
      false, &local_res, nullptr);
  if (result)
    *result = local_res;
  platform::log_printf("actors: create request %s at %.2f %.2f %.2f: %s (result %u)",
                       name_cstr.c_str(), static_cast<double>(pos.x), static_cast<double>(pos.y),
                       static_cast<double>(pos.z), ok ? "queued" : "refused",
                       static_cast<unsigned>(local_res));
  return ok;
}

}  // namespace

usize for_each_actor(FnRef<bool(const ActorInfo&)> fn) noexcept {
  const auto& env = active_env();
  if (!env)
    return 0;
  usize seen = 0;
  walk_actor_tree(env, [&](platform::GamePtr<void> actor) noexcept {
    ActorInfo info{};
    if (!read_actor_info(env, actor, info))
      return true;
    ++seen;
    return fn(info);
  });
  return seen;
}

usize actors_named(std::string_view name, std::span<uptr> out) noexcept {
  const auto& env = active_env();
  if (!env || name.empty() || out.empty())
    return 0;
  usize count = 0;
  // Any state, as the game keeps them (an enemy still underground included).
  walk_actor_tree(env, [&](platform::GamePtr<void> actor) noexcept {
    if (count >= out.size())
      return false;
    ActorInfo info{};
    if (read_actor_info(env, actor, info) && info.name.view() == name)
      out[count++] = actor.addr();
    return count < out.size();
  });
  return count;
}

usize actors_near_point(Vec3 center, f32 radius, std::span<ActorNear> out) noexcept {
  const auto& env = active_env();
  if (!env || out.empty())
    return 0;
  const uptr link = link_actor();
  usize count = 0;
  // Running actors with a name, Link left out.
  walk_actor_tree(env, [&](platform::GamePtr<void> actor) noexcept {
    if (actor.addr() == link || !is_running(actor))
      return true;
    const uptr name = env.read_ptr(actor.addr(), off::kActorName);
    if (!name || !env.mem->is_mapped(name, 8, platform::MemPerm::Read))
      return true;
    auto pos = env.read_opt(actor.addr(), off::kActorPos);
    if (!pos.has_value())
      return true;
    const f32 distance = (*pos - center).length();
    if (!(distance <= radius))  // (a position that isn't a number: left out)
      return true;

    ActorInfo info{};
    if (!read_actor_info(env, actor, info))
      return true;
    const ActorNear entry{
        .ptr = actor.addr(),
        .pos = info.pos,
        .distance = distance,
        .name = info.name,
        .hp = info.hp,
        .max_hp = info.max_hp,
        .has_life = info.has_life,
    };

    // Insertion-sort by distance into `out`.
    usize ins = std::min(count, out.size() - 1);
    if (count == out.size() && entry.distance >= out[ins].distance)
      return true;
    if (count < out.size())
      ++count;
    while (ins > 0 && entry.distance < out[ins - 1].distance) {
      out[ins] = out[ins - 1];
      --ins;
    }
    out[ins] = entry;
    return true;
  });
  return count;
}

usize actors_near(f32 radius, std::span<ActorNear> out) noexcept {
  auto pos = link_drawn_pos();
  if (!pos.has_value())
    return 0;
  return actors_near_point(*pos, radius, out);
}

bool actor_read(uptr target, ActorInfo& out) noexcept {
  out = {};
  const auto& env = active_env();
  if (!env || !target)
    return false;
  bool found = false;
  walk_actor_tree(env, [&](platform::GamePtr<void> actor) noexcept {
    if (actor.addr() != target)
      return true;
    found = read_actor_info(env, actor, out);
    return false;
  });
  return found;
}

void actor_combat(uptr actor, bool& invincible, bool& killable) noexcept {
  invincible = killable = false;
  const auto& env = active_env();
  if (!env || !actor)
    return;
  ActorInfo info{};
  bool from_start = false;
  if (const uptr life = life_of(env, actor))
    invincible = life_invincible(env, life, from_start);
  if (from_start || !read_actor_info(env, env.ptr(actor), info) || !info.has_life || info.max_hp <= 0)
    return;
  const uptr comps = env.read_ptr(actor, off::kActorComponents);
  const uptr death = readable(env, comps + off::kCompDeath, 8)
                         ? env.read_ptr(comps, off::kCompDeath)
                         : 0;
  killable = death && readable(env, death, off::kComponentActor.end()) &&
             env.read_ptr(death, off::kComponentActor) == actor;
}

bool actor_pack_name(uptr actor, FixedString<64>& out) noexcept {
  out.clear();
  const auto& env = active_env();
  if (!env || !actor)
    return false;
  const uptr name_p = env.read_ptr(actor, off::kActorPackName);
  std::array<u8, 64> raw{};
  if (!name_p || !env.mem->read_bytes(name_p, raw).has_value())
    return false;
  // A pack name is [A-Za-z0-9_]+, ended within its 64 bytes.
  for (usize i = 0; i < raw.size(); ++i) {
    const char c = static_cast<char>(raw[i]);
    if (!c) {
      if (!i)
        return false;
      out.assign({reinterpret_cast<const char*>(raw.data()), i});
      return true;
    }
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
      return false;
  }
  return false;
}

std::optional<u64> actor_instance_id(uptr actor) noexcept {
  const auto& env = active_env();
  if (!env || !actor)
    return std::nullopt;
  auto id = env.read_at(actor, {off::kActorPreActor}, off::kPreActorInstanceId);
  if (!id.has_value() || *id == 0 || *id == ~0ull || *id == 0xFFFFFFFFull)
    return std::nullopt;
  return *id;
}

std::optional<std::array<f32, 12>> actor_bone_matrix(uptr actor, const char* bone) noexcept {
  // Returned through x8 as the game's code calls it: the part and the bone.
  struct BoneRef {
    u16 part, bone;
    u32 unused[7];
  };
  const auto& env = active_env();
  if (!env || !actor)
    return std::nullopt;
  auto rd = [&](uptr a) noexcept -> uptr {
    return a >= 0x1000u ? env.mem->read_ptr(a).value_or(0) : 0;
  };
  const uptr components = env.read_ptr(actor, off::kActorComponents);
  const uptr mc = components ? env.read_ptr(components, off::kCompModelHolder) : 0;
  auto* get_model = env.virtual_fn<uptr(uptr)>(mc, off::kModelGetterSlot);
  if (!get_model)
    return std::nullopt;
  const uptr model = get_model(mc);
  const auto part_count = model ? env.read_opt(model, off::kModelPartCount)
                                 : std::nullopt;
  if (!part_count)
    return std::nullopt;
  const char* name = bone;
  BoneRef ref{};
  ref.part = 0xFFFFu;
  ref.bone = 0xFFFFu;
  ref = call_game<BoneRef(uptr, const char* const*)>(env.main_base, env.build->bone_find, model,
                                                     &name);
  if (ref.part == 0xFFFFu || ref.bone == 0xFFFFu || static_cast<i32>(ref.part) >= *part_count)
    return std::nullopt;
  const uptr parts = env.read_ptr(model, off::kModelParts);
  const uptr part = parts ? rd(parts + ref.part * 8u) : 0;
  const uptr skeleton = part ? rd(part) : 0;
  auto* matrix = env.virtual_fn<void(uptr, f32*, int)>(skeleton, off::kSkeletonMatrixSlot);
  if (!matrix)
    return std::nullopt;
  alignas(16) std::array<f32, 12> out{};
  matrix(skeleton, out.data(), static_cast<i16>(ref.bone));
  const f32 scale = out[1] * out[1] + out[5] * out[5] + out[9] * out[9];
  if (!(scale > 0.01f && scale < 100.0f))
    return std::nullopt;
  return out;
}

uptr actor_find_instance(u64 instance_id) noexcept {
  const auto& env = active_env();
  if (!env || !instance_id)
    return 0;
  uptr found = 0;
  walk_actor_tree(env, [&](platform::GamePtr<void> actor) noexcept {
    if (!is_running(actor))
      return true;
    if (auto id = actor_instance_id(actor.addr()); id.has_value() && *id == instance_id) {
      found = actor.addr();
      return false;
    }
    return true;
  });
  return found;
}

bool actor_layout_string(uptr actor, std::string_view key, FixedString<64>& out) noexcept {
  out.clear();
  const auto& env = active_env();
  if (!env || !actor)
    return false;
  const uptr pre = env.read_ptr(actor, off::kActorPreActor);
  if (!pre)
    return false;

  auto file = env.read_opt(pre, off::kPreActorDynamic);
  auto node_off = env.read_opt(pre, off::kPreActorDynamicNode);
  auto node_type = env.read_opt(pre, off::kPreActorDynamicType);
  if (!file.has_value() || !node_off.has_value() || !node_type.has_value() || *file == 0 ||
      (*file & 3u) != 0 || (*node_off & 3u) != 0 || *node_type != kBymlDict) {
    return false;
  }
  auto magic = env.ptr<u32>(*file).read();
  auto keys_off = env.ptr<u32>(*file + 4u).read();
  auto strings_off = env.ptr<u32>(*file + 8u).read();
  auto head = env.ptr<u32>(*file + *node_off).read();
  if (!magic.has_value() || (*magic & 0xFFFFu) != kBymlMagic || !keys_off.has_value() ||
      !strings_off.has_value() || !head.has_value() || (*head & 0xFFu) != kBymlDict ||
      (*head >> 8) > kBymlMaxEntries) {
    return false;
  }

  const u32 count = *head >> 8;
  for (u32 i = 0; i < count; ++i) {
    const uptr e = *file + *node_off + 4u + 8u * i;
    auto entry = env.ptr<u32>(e).read();
    auto val = env.ptr<u32>(e + 4u).read();
    if (!entry.has_value() || !val.has_value())
      return false;
    FixedString<64> name;
    if (!read_byml_string(env, *file + *keys_off, *entry & 0xFFFFFFu, name))
      continue;
    if (name.view() != key)
      continue;
    return (*entry >> 24) == kBymlString && read_byml_string(env, *file + *strings_off, *val, out);
  }
  return false;
}

bool actor_running(uptr actor) noexcept {
  const auto& env = active_env();
  ActorInfo info{};
  return env && actor_read(actor, info) && is_running(env.ptr(actor));
}

ActorKillResult actor_kill(uptr actor) noexcept {
  const auto& env = active_env();
  if (!env)
    return ActorKillResult::Unknown;
  ActorInfo info{};
  if (!actor_read(actor, info))
    return ActorKillResult::Gone;
  if (actor == link_actor())
    return ActorKillResult::NotAllowed;

  auto& mem = *env.mem;
  const uptr comps = readable(env, actor + off::kActorComponents, 8)
                         ? env.read_ptr(actor, off::kActorComponents)
                         : 0;
  uptr death = readable(env, comps + off::kCompDeath, 8)
                   ? env.read_ptr(comps, off::kCompDeath)
                   : 0;
  if (death && readable(env, death, off::kComponentActor.end()) &&
      in_main(env, mem.read_ptr(death).value_or(0)) &&
      env.read_ptr(death, off::kComponentActor) == actor) {
    const bool ok = call_game<bool(uptr*, u32, u32)>(env.main_base, env.build->death_request,
                                                     &death, kDeathFallIntoAbyss, 0u);
    platform::log_printf("actors: death request (FallIntoAbyss) to %s %#lx: %s", info.name.c_str(),
                         static_cast<unsigned long>(actor), ok ? "taken" : "refused");
    return ok ? ActorKillResult::Death : ActorKillResult::DeathRefused;
  }
  if (!is_deletable_name(info.name.view()))
    return ActorKillResult::NotAllowed;
  const bool ok = delete_actor(env, actor);
  platform::log_printf("actors: delete request to %s %#lx (no Death component): %s",
                       info.name.c_str(), static_cast<unsigned long>(actor),
                       ok ? "taken" : "refused");
  return ok ? ActorKillResult::Deleted : ActorKillResult::DeleteRefused;
}

ActorKillResult actor_despawn(uptr actor) noexcept {
  const auto& env = active_env();
  if (!env)
    return ActorKillResult::Unknown;
  ActorInfo info{};
  if (!actor_read(actor, info))
    return ActorKillResult::Gone;
  const std::string_view n = info.name.view();
  if (actor == link_actor() ||
      !(is_deletable_name(n) || n.starts_with("Enemy_") || n.starts_with("Animal_"))) {
    return ActorKillResult::NotAllowed;
  }
  const bool ok = delete_actor(env, actor);
  platform::log_printf("actors: despawn (delete request) to %s %#lx: %s", info.name.c_str(),
                       static_cast<unsigned long>(actor), ok ? "taken" : "refused");
  return ok ? ActorKillResult::Deleted : ActorKillResult::DeleteRefused;
}

bool actor_remove(uptr actor) noexcept {
  const auto& env = active_env();
  ActorInfo info{};
  if (!env || !actor_read(actor, info) || actor == link_actor())
    return false;
  const bool ok = delete_actor(env, actor);
  platform::log_printf("actors: delete request to %s %#lx: %s", info.name.c_str(),
                       static_cast<unsigned long>(actor), ok ? "taken" : "refused");
  return ok;
}

bool actor_spawn_handle(std::string_view name, Vec3 pos, f32 yaw_degrees, uptr& handle,
                        u32* result) noexcept {
  handle = 0;
  const auto& env = active_env();
  if (!env)
    return false;
  if (spawn_request(name, pos, yaw_degrees, &handle, kNodeQueue, result))
    return true;
  if (handle) {
    call_game<void(uptr*)>(env.main_base, env.build->actor_handle_release, &handle);
    handle = 0;
  }
  return false;
}

SpawnPollResult actor_spawn_poll(uptr& handle, uptr& actor_out) noexcept {
  actor_out = 0;
  const auto& env = active_env();
  if (!env || !handle)
    return SpawnPollResult::Failed;
  auto state = env.ptr<u16>(handle).read();
  if (!state.has_value())
    return SpawnPollResult::Failed;
  if (*state == kHandleMade) {
    actor_out = call_game<uptr(uptr*, u32, u32)>(env.main_base, env.build->actor_handle_take,
                                                 &handle, 1u, 0u);
    handle = 0;
    return actor_out ? SpawnPollResult::Made : SpawnPollResult::Failed;
  }
  if (*state == kHandleFailed) {
    call_game<void(uptr*)>(env.main_base, env.build->actor_handle_release, &handle);
    handle = 0;
    return SpawnPollResult::Failed;
  }
  return SpawnPollResult::Waiting;
}

void actor_spawn_cancel(uptr& handle) noexcept {
  const auto& env = active_env();
  if (handle && env)
    call_game<void(uptr*, u32)>(env.main_base, env.build->actor_handle_cancel, &handle, 1u);
  handle = 0;
}

bool actor_own_horse(uptr horse) noexcept {
  const auto& env = active_env();
  ActorInfo info{};
  if (!env || !actor_read(horse, info))
    return false;
  auto scene = env.main_ptr(env.build->scene_mgr_ptr).follow();
  if (!scene.has_value())
    return false;
  const uptr mgr =
      call_game<uptr(uptr)>(env.main_base, env.build->owned_horse_mgr_get, scene->addr());
  if (!mgr || !env.mem->is_mapped(mgr + off::kHorseMgrOwned, 4, platform::MemPerm::Read))
    return false;
  call_game<void(uptr, uptr)>(env.main_base, env.build->owned_horse_register, mgr, horse);
  auto owned_id = env.ptr(mgr, off::kHorseMgrOwned).read();
  const bool owned = owned_id.has_value() && *owned_id == info.id;
  platform::log_printf("actors: %s %#lx as the owned horse: %s", info.name.c_str(),
                       static_cast<unsigned long>(horse), owned ? "taken" : "refused");
  return owned;
}

bool actor_calm_horse(uptr horse) noexcept {
  const auto& env = active_env();
  if (!env || !horse)
    return false;
  const auto quad = env.follow(horse, {off::kActorComponents, off::kCompQuadruped});
  if (!quad)
    return false;
  const auto bits = env.read_opt(*quad, off::kQuadrupedBits);
  if (!bits || (*bits & kQuadrupedCanRodeo) == 0)
    return false;
  return env.write(*quad, off::kQuadrupedBits, *bits & ~kQuadrupedCanRodeo);
}

}  // namespace gz::game
