#include "features/saves/memfile.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

#include "app/binds.hpp"
#include "app/runtime.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "core/hash.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "features/link/age.hpp"
#include "features/scene/eventskip.hpp"
#include "features/scene/quests.hpp"
#include "features/scene/timeofday.hpp"
#include "features/scene/warp.hpp"
#include "game/offsets.hpp"
#include "game/actors.hpp"
#include "game/world.hpp"
#include "game/camera.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/phive.hpp"
#include "platform/fs.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

#include "game/generated/memfilefields.h"

#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "dev"
#endif

namespace gz::features {

namespace {

// GameDataMgr file 0 descriptor offsets.
constexpr u32 kGdMgrFileCount = 0xCC0u;
constexpr u32 kGdMgrFilesPtr = 0xCC8u;
constexpr u32 kGdDescStride = 0x80u;
constexpr u32 kGdDescBufSize = 0x50u;
constexpr u32 kGdDescWritten = 0x58u;
constexpr u32 kGdDescFlags = 0x78u;
constexpr u8 kGdFlagSaveWork = 0x04u;

// GameData field hashes.
constexpr u32 kFieldStartPos = "CurrentStartPosName"_mmh3;
constexpr u32 kFieldReqResetGimmick = 0x3FC35576u;
constexpr u32 kFieldAlreadyResetLoad = 0x8CD71F3Au;
constexpr u32 kFieldOverrideTraverse = 0x7325CE62u;
constexpr u32 kFieldOverrideTraversePos = "DebugParam.OverrideTraversePos"_mmh3;
constexpr u32 kFieldFwBanc = 0xB09FBD99u;
constexpr u32 kFieldFwPos = 0xBEB37B31u;

// Scene & component offsets (same on 1.0.0 and 1.1.1).
constexpr u32 kSceneAutoSave = 12;
constexpr u32 kSceneMinigame = 18;
constexpr u32 kSceneTimer = 19;
constexpr u32 kSceneWarpMgr = 22;

constexpr u32 kAutoSaveSlotB = 0x178u;
constexpr u32 kAutoSaveSlotA = 0x198u;

constexpr u32 kPlayerRestart = 0x18A4u;
constexpr u32 kPlayerFallOrig = 0x18D4u;
constexpr u32 kPlayerFallPeak = 0x18E0u;
constexpr u32 kPlayerFallDist = 0x190Cu;
constexpr u32 kBaseFallOrig = 0x1898u;
constexpr u32 kBaseFallDist = 0x189Cu;

constexpr u32 kPlayerNayruLeft = 0x1094u;
constexpr u32 kPlayerNayruTotal = 0x1098u;

constexpr u32 kProbePos = 0xE0u;
constexpr u32 kProbeCRecords = 0x950u;
constexpr u32 kProbeCRecBytes = 0x240u;
constexpr u32 kProbeCMaxLevel = 0xB90u;
constexpr u32 kProbeCOrigin = 0xB94u;
constexpr u32 kProbeCCell = 0xBACu;
constexpr u32 kProbeCFace = 0xBB8u;
constexpr u32 kProbeCExtraFlg = 0xBC0u;
constexpr u32 kProbeCExtraCnt = 0xD48u;
constexpr u32 kProbeCDist3 = 0x1158u;
constexpr u32 kProbeCDist2 = 0x115Cu;
constexpr u32 kProbeCPhase = 0x1160u;
constexpr usize kProbeMapSize = 0x1168u;
constexpr u32 kPlayerGndFlags = 0x13D0u;
constexpr u32 kPlayerGndFar = 0x2000000u;

// Timeouts & frame thresholds.
constexpr u32 kSaveWaitTimeout = 180u;
constexpr u32 kEventCancelTimeout = 5u * kGameFps;
constexpr u32 kGdLoadTimeout = 120u;
constexpr u32 kResetTimeout = 180u;
constexpr u32 kArrivalTimeout = 60u * kGameFps;
constexpr u32 kQuietFrames = 3u;
constexpr u32 kActorRestorePasses = 4u;
constexpr u32 kCameraWriteFrames = 10u;
constexpr u32 kCameraSettleMax = kGameFps;
constexpr u32 kCameraGuardFrames = 4u * kGameFps;
constexpr u32 kCameraGuardReapplies = 3u;
constexpr f32 kCameraNear = 0.1f;
constexpr f32 kCameraStill = 0.01f;

constinit MemfileStore g_memfile_store{};

// 4 MiB pool kept outside MemfileFeature so its zero-initialized backing stays in .bss.
constinit MemfilePool g_memfile_pool{};

constexpr usize kSessionScalarsMax = 1024;

uptr gd_file0_desc(const game::GameEnv& env, uptr& mgr_out, u32& buf_size_out) noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return 0;
  const uptr mgr = gd->manager();
  if (!mgr)
    return 0;
  auto& mem = *env.mem;
  auto count = mem.read<u32>(mgr + kGdMgrFileCount);
  const uptr files =
      mapped_ptr(mem, mgr + kGdMgrFilesPtr, kGdDescStride, platform::MemPerm::ReadWrite);
  if (!count || *count == 0 || !files)
    return 0;
  auto buf_size = mem.read<u32>(files + kGdDescBufSize);
  if (!buf_size || *buf_size < 64u || *buf_size > kGdMaxSaveBuf)
    return 0;
  mgr_out = mgr;
  buf_size_out = *buf_size;
  return files;
}

void world_hook(const game::GameEnv& env, u32 fn_off) noexcept {
  if (const uptr wm = game::world_manager())
    (void)env.call<void(uptr)>(fn_off, wm);
}

void navi_on_load(const game::GameEnv& env) noexcept {
  if (!env.build->navi_scene_ptr || !env.build->navi_get || !env.build->navi_on_load)
    return;
  const auto scene = env.singleton(env.build->navi_scene_ptr);
  if (!scene)
    return;
  const uptr navi = game::call_game<uptr(uptr)>(env.main_base, env.build->navi_get, scene->addr());
  if (navi >= 0x1000u)
    game::call_game<void(uptr)>(env.main_base, env.build->navi_on_load, navi);
}

uptr find_scene_component(const game::GameEnv& env, u32 index) noexcept {
  const auto comps = game::scene_components(env);
  return comps ? comps->at(env, index) : 0;
}

// The scene's AutoSaveMgr, when its save-position slots are mapped writable; else 0.
uptr autosave_mgr(const game::GameEnv& env) noexcept {
  const uptr m = find_scene_component(env, kSceneAutoSave);
  return env.has_vtable(m, env.build->vt_autosave) &&
                 env.mem->is_mapped(m, kAutoSaveSlotA + kSavePosSlotBytes,
                                    platform::MemPerm::ReadWrite)
             ? m
             : 0;
}

// Calls slot 6 of `m`'s vtable (the "apply everything" method) when it is a function of the game.
void call_vt_apply_all(const game::GameEnv& env, uptr m) noexcept {
  static constexpr std::array<u8, 0x20> kEverything{};
  if (auto* apply = env.virtual_fn<void(uptr, const void*)>(m, 6u * 8u))
    apply(m, kEverything.data());
}

void resync_scene_gd_component(const game::GameEnv& env, u32 index, u32 vt_off) noexcept {
  if (!vt_off)
    return;
  const uptr m = find_scene_component(env, index);
  if (!m)
    return;
  const uptr vt = env.main_base + vt_off;
  if (env.mem->read_ptr(m).value_or(0) != vt)
    return;
  call_vt_apply_all(env, m);
}

void refresh_warp_mgr(const game::GameEnv& env) noexcept {
  if (!env.build->vt_warp_mgr)
    return;
  const uptr m = find_scene_component(env, kSceneWarpMgr);
  if (!m)
    return;
  const uptr vt = env.main_base + env.build->vt_warp_mgr;
  if (!env.mem->is_mapped(m, 0xD0u, platform::MemPerm::ReadWrite) ||
      env.mem->read_ptr(m).value_or(0) != vt) {
    return;
  }
  call_vt_apply_all(env, m);
  if (env.build->warp_mgr_place) {
    if (auto gd = game::active_gamedata(); gd.has_value()) {
      auto cur_map = gd->get_str(game::field::kCurrentMap);
      auto fw_map = gd->get_str(kFieldFwBanc);
      if (cur_map && fw_map && !fw_map->empty() && *cur_map == fw_map->view()) {
        if (auto pos = gd->get_vec3(kFieldFwPos); pos.has_value()) {
          game::call_game<void(uptr, f32, f32, f32)>(env.main_base, env.build->warp_mgr_place, m,
                                                     pos->x, pos->y, pos->z);
        }
      }
    }
  }
}

void reset_preactor_flags(const game::GameEnv& env) noexcept {
  if (!env.build->preactor_update_flags)
    return;
  u8 yes = 1;
  std::array<u64, 10> node{};
  node[4] = reinterpret_cast<u64>(&yes);
  node[5] = reinterpret_cast<u64>(&yes);
  node[6] = reinterpret_cast<u64>(&yes);
  node[7] = reinterpret_cast<u64>(&yes);
  node[8] = reinterpret_cast<u64>(&yes);
  game::call_game<void(void*)>(env.main_base, env.build->preactor_update_flags, node.data());
}

bool player_and_base_components(const game::GameEnv& env, uptr& player_out,
                                uptr& base_out) noexcept {
  const uptr link = game::link_actor();
  if (!link)
    return false;
  auto& mem = *env.mem;
  const uptr player = game::actor_component(mem, link, game::off::kCompPlayer);
  const uptr base = game::actor_component(mem, link, game::off::kCompBase);
  if (!player || !base || !mem.is_mapped(player, 0x1914u, platform::MemPerm::ReadWrite) ||
      !mem.is_mapped(base, 0x18A4u, platform::MemPerm::ReadWrite) || mem.read_ptr(player + 0x18u).value_or(0) != link ||
      mem.read_ptr(base + 0x1340u).value_or(0) != link) {
    return false;
  }
  player_out = player;
  base_out = base;
  return true;
}

uptr probe_component(const game::GameEnv& env) noexcept {
  const uptr link = game::link_actor();
  if (!link)
    return 0;
  auto& mem = *env.mem;
  const uptr probe = game::actor_component(mem, link, game::off::kCompProbe);
  return (probe && mem.is_mapped(probe, kProbeMapSize, platform::MemPerm::ReadWrite)) ? probe : 0;
}

uptr global_random_ptr(const game::GameEnv& env) noexcept {
  if (!env.build->global_random_ptr)
    return 0;
  return mapped_ptr(*env.mem, env.main_base + env.build->global_random_ptr, 16u,
                    platform::MemPerm::ReadWrite);
}

void capture_session_fields(MemfileSlot& st, MemfilePool& pool) noexcept {
  st.s_scalars.reset();
  st.s_scalar_count = 0;
  st.s_strs.reset();
  st.s_str_count = 0;

  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;

  auto scratch = game_scratch();
  const auto scalars = scratch.array<SessionScalar>(kSessionScalarsMax);
  u32 n = 0;
  const int total = memfilefields_count < static_cast<int>(scalars.size())
                        ? memfilefields_count
                        : static_cast<int>(scalars.size());
  for (int i = 0; i < total; ++i) {
    const u32 hash = memfilefields[i].hash;
    SessionScalar sc{};
    sc.hash = hash;
    const auto put = [&](SessionKind kind, const auto& v) noexcept {
      sc.kind = static_cast<u8>(kind);
      sc.width = sizeof(v);
      std::memcpy(sc.val.data(), &v, sizeof(v));
      scalars[n++] = sc;
    };
    if (auto b = gd->get_bool(hash); b.has_value())
      put(SessionKind::Bool, static_cast<u8>(*b ? 1u : 0u));
    else if (auto v = gd->get_int(hash); v.has_value())
      put(SessionKind::Int, *v);
    else if (auto f = gd->get_float(hash); f.has_value())
      put(SessionKind::Float, *f);
    else if (auto e = gd->get_enum(hash); e.has_value())
      put(SessionKind::Enum, *e);
  }
  if (n > 0) {
    st.s_scalars = MemfileBuf::alloc_array<SessionScalar>(pool, n);
    if (st.s_scalars) {
      std::memcpy(st.s_scalars.data(), scalars.data(), n * sizeof(SessionScalar));
      st.s_scalar_count = n;
    }
  }
}

template <typename T>
T scalar_val(const SessionScalar& sc) noexcept {
  T v{};
  std::memcpy(&v, sc.val.data(), sizeof(T));
  return v;
}

void restore_session_fields(const MemfileSlot& st) noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  if (st.s_scalars && st.s_scalar_count > 0) {
    const auto* arr = st.s_scalars.as<SessionScalar>();
    for (u32 i = 0; i < st.s_scalar_count; ++i) {
      const auto& sc = arr[i];
      switch (static_cast<SessionKind>(sc.kind)) {
        case SessionKind::Bool:
          (void)gd->set_bool(sc.hash, sc.val[0] != 0);
          break;
        case SessionKind::Int:
          (void)gd->set_int(sc.hash, scalar_val<i32>(sc));
          break;
        case SessionKind::Float:
          (void)gd->set_float(sc.hash, scalar_val<f32>(sc));
          break;
        case SessionKind::Enum:
          (void)gd->set_enum(sc.hash, scalar_val<u32>(sc));
          break;
        case SessionKind::Vec3:
          (void)gd->set_vec3(sc.hash, scalar_val<Vec3>(sc));
          break;
        default:
          break;
      }
    }
  }
  if (st.s_strs && st.s_str_count > 0) {
    const auto* arr = st.s_strs.as<SessionStr>();
    for (u32 i = 0; i < st.s_str_count; ++i)
      (void)gd->set_str(arr[i].hash, std::string_view(arr[i].val.data()));
  }
}

void capture_link_extra(const game::GameEnv& env, MemfileSlot& st) noexcept {
  auto& mem = *env.mem;
  const uptr link = game::link_actor();
  if (link) {
    if (auto v = game::cct_velocity(link); v.has_value()) {
      st.vel = *v;
      st.have_vel = true;
    }
  }

  uptr player = 0, base = 0;
  if (player_and_base_components(env, player, base)) {
    const std::array<uptr, 6> fall_addrs = {player + kPlayerFallOrig, player + kPlayerFallPeak,
                                            player + game::off::kPlayerJsHeight, player + kPlayerFallDist,
                                            base + kBaseFallOrig,     base + kBaseFallDist};
    for (usize i = 0; i < fall_addrs.size(); ++i)
      st.fall[i] = mem.read<f32>(fall_addrs[i]).value_or(0.0f);
    st.have_fall = true;

    if (mem.read_bytes(player + kPlayerRestart, st.player_restart))
      st.have_restart = true;

    auto nl = mem.read<f32>(player + kPlayerNayruLeft);
    auto nt = mem.read<f32>(player + kPlayerNayruTotal);
    if (nl && nt && finite_coord(*nl) && finite_coord(*nt)) {
      st.nayru_left = *nl;
      st.nayru_total = *nt;
      st.have_nayru = true;
    }
  }

  if (const uptr autosave = autosave_mgr(env)) {
    if (mem.read_bytes(autosave + kAutoSaveSlotA, st.savepos_a) &&
        mem.read_bytes(autosave + kAutoSaveSlotB, st.savepos_b)) {
      st.have_savepos = true;
    }
  }

  if (uptr rng = global_random_ptr(env)) {
    if (read_pod(mem, rng, st.rng) &&
        (st.rng[0] | st.rng[1] | st.rng[2] | st.rng[3]) != 0) {
      st.have_rng = true;
    }
  }

  if (uptr probe = probe_component(env)) {
    st.void_ring_hit = mem.read<u8>(probe + game::off::kProbeCHit).value_or(0) & 1u;
    (void)read_pod(mem, probe + game::off::kProbeCPoint, st.void_ring_point);
    (void)read_pod(mem, probe + kProbeCOrigin, st.void_ring_origin);
    (void)read_pod(mem, probe + kProbeCCell, st.void_ring_cell);
    st.void_ring_face = mem.read<i32>(probe + kProbeCFace).value_or(0);
    st.void_ring_phase = mem.read<u32>(probe + kProbeCPhase).value_or(0) % 10u;
    st.have_void_ring =
        !st.void_ring_hit || (finite_coords(st.void_ring_point) && finite_coords(st.void_ring_origin));
  }
}

void restore_link_extra(const game::GameEnv& env, const MemfileSlot& st) noexcept {
  auto& mem = *env.mem;
  const uptr link = game::link_actor();
  uptr player = 0, base = 0;
  const bool have_pb = player_and_base_components(env, player, base);

  if (st.have_fall && have_pb) {
    const std::array<uptr, 6> fall_addrs = {player + kPlayerFallOrig, player + kPlayerFallPeak,
                                            player + game::off::kPlayerJsHeight, player + kPlayerFallDist,
                                            base + kBaseFallOrig,     base + kBaseFallDist};
    for (usize i = 0; i < fall_addrs.size(); ++i)
      (void)mem.write<f32>(fall_addrs[i], st.fall[i]);
  } else if (link) {
    (void)game::cct_clear_fall_distance(link);
  }

  if (st.have_restart && have_pb)
    (void)mem.write_bytes(player + kPlayerRestart, st.player_restart);

  if (st.have_nayru && have_pb) {
    if (st.nayru_left <= 0.0f && env.build->player_nayru_reset) {
      game::call_game<void(uptr)>(env.main_base, env.build->player_nayru_reset, player);
    } else {
      (void)mem.write<f32>(player + kPlayerNayruLeft, st.nayru_left);
      (void)mem.write<f32>(player + kPlayerNayruTotal, st.nayru_total);
    }
  }

  if (st.have_savepos) {
    if (const uptr autosave = autosave_mgr(env)) {
      (void)mem.write_bytes(autosave + kAutoSaveSlotA, st.savepos_a);
      (void)mem.write_bytes(autosave + kAutoSaveSlotB, st.savepos_b);
    }
  }

  if (st.have_rng && (st.rng[0] | st.rng[1] | st.rng[2] | st.rng[3]) != 0) {
    if (uptr rng = global_random_ptr(env))
      (void)write_pod(mem, rng, st.rng);
  }

  if (st.have_void_ring) {
    if (uptr probe = probe_component(env)) {
      std::array<u8, kProbeCRecBytes> zeros{};
      (void)mem.write_bytes(probe + kProbeCRecords, zeros);
      (void)mem.write<i32>(probe + kProbeCMaxLevel, -1);
      (void)mem.write<u32>(probe + kProbeCExtraFlg, 0u);
      (void)mem.write<i32>(probe + kProbeCExtraCnt, -1);
      (void)mem.write<u8>(probe + game::off::kProbeCHit, st.void_ring_hit & 1u);
      (void)write_pod(mem, probe + game::off::kProbeCPoint, st.void_ring_point);
      (void)write_pod(mem, probe + kProbeCOrigin, st.void_ring_origin);
      (void)write_pod(mem, probe + kProbeCCell, st.void_ring_cell);
      (void)mem.write<i32>(probe + kProbeCFace, st.void_ring_face);
      (void)mem.write<u32>(probe + kProbeCPhase, st.void_ring_phase % 10u);
      if (have_pb) {
        if (auto gf = mem.read<u32>(player + kPlayerGndFlags))
          (void)mem.write<u32>(player + kPlayerGndFlags, *gf & ~kPlayerGndFar);
      }
      if (st.void_ring_hit) {
        std::array<f32, 3> qpos{};
        if (read_pod(mem, probe + kProbePos, qpos)) {
          const f32 dx = qpos[0] - st.void_ring_point[0];
          const f32 dy = qpos[1] - st.void_ring_point[1];
          const f32 dz = qpos[2] - st.void_ring_point[2];
          (void)mem.write<f32>(probe + kProbeCDist3, fast_sqrtf(dx * dx + dy * dy + dz * dz));
          (void)mem.write<f32>(probe + kProbeCDist2, fast_sqrtf(dx * dx + dz * dz));
        }
      }
    }
  }

  if (st.have_vel && link)
    (void)game::cct_set_velocity(link, st.vel);
}

void restore_vitals_and_clock(const MemfileSlot& st) noexcept {
  if (st.have_life) {
    if (auto hp = game::link_health(); hp.has_value())
      (void)hp->cur.write(st.life);
  }
  if (st.have_magic) {
    if (auto gd = game::active_gamedata(); gd.has_value())
      (void)gd->set_int(game::field::kMagic.hash, st.magic);
  }
  if (st.have_time)
    timeofday_feature().set_seconds(st.time_sec);
}

void place_link_from_slot(const MemfileSlot& st) noexcept {
  if (!st.have_pos)
    return;
  const Vec3 target{static_cast<f32>(st.x), static_cast<f32>(st.y), static_cast<f32>(st.z)};
  if (auto cct = game::link_cct(); cct.has_value()) {
    (void)game::cct_set_position(*cct, target);
  }
}

std::string_view active_game_version() noexcept {
  const auto env = game::active_env();
  return (env.valid() && env.build) ? env.build->version : std::string_view{"1.0.0"};
}

}  // namespace

bool memfile_link_at(const MemfileSlot&, i32) noexcept { return true; }
bool memfile_move_link(const MemfileSlot& st) noexcept {
  place_link_from_slot(st);
  return true;
}
void memfile_restore_link_extra(const MemfileSlot& st) noexcept {
  const auto env = game::active_env();
  if (env.valid())
    restore_link_extra(env, st);
}

constinit MemfileFeature g_memfile{};
MemfileStore& MemfileFeature::store() noexcept { return g_memfile_store; }

MemfilePool& MemfileFeature::pool() noexcept { return g_memfile_pool; }

bool MemfileFeature::loading() const noexcept {
  return !std::holds_alternative<Idle>(state_) && !std::holds_alternative<SavingGd>(state_) &&
         !std::holds_alternative<CameraGuard>(state_);
}

void MemfileFeature::set_status(std::string_view msg) noexcept {
  status_.assign(msg);
  if (!msg.empty())
    platform::log_printf("memfiles: %.*s", static_cast<int>(msg.size()), msg.data());
}

void MemfileFeature::clear_slot(usize idx) noexcept {
  if (idx >= kMemfileSlots)
    return;
  store().slots[idx].clear();
}

void MemfileFeature::format_slot_text(usize idx, StringSink& out) const noexcept {
  if (idx >= kMemfileSlots)
    return;
  out.cat(static_cast<i64>(idx + 1), ": ");
  const auto& s = store().slots[idx];
  if (!s.occupied) {
    out.cat("empty");
    return;
  }
  out.cat(s.map.view());
  if (s.is_child.has_value())
    out.cat(*s.is_child ? " (child)" : " (adult)");
}

bool MemfileFeature::save_slot(usize idx) noexcept {
  if (idx >= kMemfileSlots)
    return false;
  if (!std::holds_alternative<Idle>(state_)) {
    render::post_notice("memfile is busy");
    return false;
  }
  const auto env = game::active_env();
  auto gd = game::active_gamedata();
  if (!env.valid() || !gd.has_value()) {
    render::post_notice("can't save memfile: game data not found");
    return false;
  }

  auto map = gd->get_str(game::field::kCurrentMap);
  if (!map.has_value() || map->empty()) {
    render::post_notice("can't save memfile: not in a map");
    return false;
  }

  store().staging.clear();
  auto& s = store().staging;
  s.occupied = true;
  s.map = *map;
  if (auto start = gd->get_str(kFieldStartPos); start.has_value())
    s.start = *start;

  if (auto p = game::link_drawn_pos(); p.has_value()) {
    s.x = p->x;
    s.y = p->y;
    s.z = p->z;
    s.have_pos = true;
  }
  if (auto f = game::link_facing(); f.has_value()) {
    s.fx = f->fx;
    s.fz = f->fz;
  }
  if (auto hp = game::link_health(); hp.has_value()) {
    if (auto cur = hp->cur.read(); cur.has_value()) {
      s.life = *cur;
      s.have_life = true;
    }
  }
  if (auto mp = gd->get_int(game::field::kMagic.hash); mp.has_value()) {
    s.magic = *mp;
    s.have_magic = true;
  }
  if (auto t = timeofday_feature().get_seconds(); t.has_value()) {
    s.time_sec = *t;
    s.have_time = true;
  }
  if (auto child = gd->get_bool(game::field::kIsChildhood); child.has_value())
    s.is_child = *child;

  if (session_)
    capture_session_fields(s, g_memfile_pool);
  capture_link_extra(env, s);
  capture_camera_state(env, s);
  if (actors_) {
    (void)capture_actors(s, g_memfile_pool);
    (void)capture_held_actor(s, g_memfile_pool);
  }

  // Kick GameDataMgr binary serializer into a RAII PoolBuf.
  uptr mgr = 0;
  u32 buf_size = 0;
  if (env.build->gd_request_save && gd_file0_desc(env, mgr, buf_size)) {
    world_hook(env, env.build->wm_on_save);
    auto staging = MemfileBuf::alloc(g_memfile_pool, buf_size);
    if (staging && game::call_game<bool(void*, void*, int)>(
                       env.main_base, env.build->gd_request_save, reinterpret_cast<void*>(mgr),
                       staging.data(), 0)) {
      saving_staging_ = std::move(staging);
      SavingGd sg{};
      sg.slot_idx = idx;
      sg.timeout.start(kSaveWaitTimeout);
      state_ = sg;
      set_status("saving...");
      return true;
    }
  }

  // Direct commit when GameDataMgr async save is unavailable (e.g., host test).
  store().slots[idx] = std::move(store().staging);
  store().staging.clear();
  set_status("saved");
  render::post_noticef("memfile %u saved", static_cast<unsigned>(idx + 1));
  return true;
}

void MemfileFeature::start_gd_load(usize idx, bool fast) noexcept {
  const auto env = game::active_env();
  const auto& s = store().slots[idx];
  uptr mgr = 0;
  u32 buf_size = 0;
  if (env.valid() && s.save_buf && !s.save_buf.empty() && env.build->gd_request_load &&
      gd_file0_desc(env, mgr, buf_size)) {
    if (game::call_game<bool(void*, const void*, int)>(
            env.main_base, env.build->gd_request_load, reinterpret_cast<void*>(mgr),
            s.save_buf.data(), 0)) {
      LoadingGd lg{};
      lg.slot_idx = idx;
      lg.fast_reload = fast;
      lg.timeout.start(kGdLoadTimeout);
      state_ = lg;
      return;
    }
  }

  begin_direct_load(idx, fast, false);
}

// Loads a slot without the GD binary blob (or after it was applied): a fast gimmick reset, or a
// warp to the saved map. `refresh_warp` also re-syncs the WarpMgr on the fast path.
void MemfileFeature::begin_direct_load(usize idx, bool fast, bool refresh_warp) noexcept {
  const auto env = game::active_env();
  const auto& s = store().slots[idx];
  if (auto gd = game::active_gamedata(); gd.has_value()) {
    if (fast) {
      if (env.valid()) {
        reset_preactor_flags(env);
        if (refresh_warp)
          refresh_warp_mgr(env);
      }
      (void)gd->set_bool(kFieldReqResetGimmick, true);
      FastWaitReset fw{};
      fw.slot_idx = idx;
      fw.timeout.start(kResetTimeout);
      state_ = fw;
    } else {
      if (s.is_child.has_value())
        (void)gd->set_bool(game::field::kIsChildhood, *s.is_child);
      (void)gd->set_bool(kFieldAlreadyResetLoad, true);
      if (s.have_pos) {
        (void)gd->set_bool(kFieldOverrideTraverse, true);
        (void)gd->set_vec3(kFieldOverrideTraversePos,
                           Vec3{static_cast<f32>(s.x), static_cast<f32>(s.y), static_cast<f32>(s.z)});
      }
      const std::string_view start_pt = s.start.empty() ? std::string_view{"StartPos_Default"}
                                                        : s.start.view();
      warp_feature().start_warp(s.map.view(), start_pt, false, {}, true);
      WaitLoading wl{};
      wl.slot_idx = idx;
      wl.old_actor = game::link_actor();
      wl.timeout.start(kArrivalTimeout);
      state_ = wl;
    }
  } else {
    state_ = Idle{};
  }
}

bool MemfileFeature::load_slot(usize idx) noexcept {
  if (idx >= kMemfileSlots)
    return false;
  if (!store().slots[idx].occupied) {
    render::post_notice("that memfile is empty");
    return false;
  }
  if (!std::holds_alternative<Idle>(state_) && !std::holds_alternative<CameraGuard>(state_)) {
    render::post_notice("memfile is busy");
    return false;
  }
  state_ = Idle{};
  begin_held_restore();

  const auto& s = store().slots[idx];
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return false;

  const auto cur_map = gd->get_str(game::field::kCurrentMap);
  const bool cur_child = gd->get_bool(game::field::kIsChildhood).value_or(true);
  const bool same_map_age = cur_map.has_value() && *cur_map == s.map.view() &&
                            (!s.is_child.has_value() || cur_child == *s.is_child);
  const bool fast = fast_reload_ && same_map_age;

  set_status(fast ? "loading (fast)..." : "loading...");

  if (!eventskip_feature().flow_name().empty()) {
    eventskip_feature().end_now();
    CancelEvent ce{};
    ce.slot_idx = idx;
    ce.fast_reload = fast;
    ce.timeout.start(kEventCancelTimeout);
    state_ = ce;
    return true;
  }

  start_gd_load(idx, fast);
  return true;
}

void MemfileFeature::begin_post_load(usize idx, bool fast) noexcept {
  const auto env = game::active_env();
  const auto& s = store().slots[idx];

  if (session_)
    restore_session_fields(s);
  restore_vitals_and_clock(s);
  place_link_from_slot(s);
  if (env.valid())
    restore_link_extra(env, s);

  if (actors_ && s.have_actors) {
    RestoreActors ra{};
    ra.slot_idx = idx;
    ra.fast_reload = fast;
    ra.pass = 0;
    state_ = ra;
  } else if (actors_ && s.held.valid) {
    begin_held_restore();
    state_ = RestoreHeld{idx, fast};
  } else {
    enter_camera_or_done(idx, fast);
  }
}

// Starts the camera restore if the slot has one; otherwise the load is complete.
void MemfileFeature::enter_camera_or_done(usize idx, bool fast) noexcept {
  if (store().slots[idx].have_camera) {
    RestoreCamera rc{};
    rc.slot_idx = idx;
    rc.fast_reload = fast;
    rc.timeout.start(kCameraSettleMax);
    state_ = rc;
    return;
  }
  set_status("loaded");
  render::post_noticef("memfile %u loaded", static_cast<unsigned>(idx + 1));
  state_ = Idle{};
}

void MemfileFeature::finish_camera_restore(usize idx, bool fast) noexcept {
  set_status("loaded");
  render::post_noticef("memfile %u loaded", static_cast<unsigned>(idx + 1));
  if (!fast && store().slots[idx].have_camera) {
    CameraGuard cg{};
    cg.slot_idx = idx;
    cg.frames_left = kCameraGuardFrames;
    cg.reapplies = 0;
    state_ = cg;
  } else {
    state_ = Idle{};
  }
}

void MemfileFeature::handle_binds() noexcept {
  auto& binds = app::binds();
  const bool next = binds.triggered(app::Command::MemfileNext);
  if (next || binds.triggered(app::Command::MemfilePrev)) {
    active_slot_ = (active_slot_ + (next ? 1 : kMemfileSlots - 1)) % kMemfileSlots;
    std::array<char, 64> sbuf{};
    StringSink ss(sbuf);
    format_slot_text(active_slot_, ss);
    render::post_noticef("memfile slot %s", ss.view().data());
  } else if (binds.triggered(app::Command::MemfileSave)) {
    (void)save_slot(active_slot_);
  } else if (binds.triggered(app::Command::MemfileLoad)) {
    (void)load_slot(active_slot_);
  }
}

// Waiting for the game to finish writing the GameData save into the staging buffer.
void MemfileFeature::frame(SavingGd& sg, const game::GameEnv& env) noexcept {
  uptr mgr = 0;
  u32 buf_size = 0;
  const uptr desc0 = env.valid() ? gd_file0_desc(env, mgr, buf_size) : 0;
  const u8 flags = (desc0 && env.valid()) ? env.mem->read<u8>(desc0 + kGdDescFlags).value_or(0) : 0;
  if (desc0 && (flags & kGdFlagSaveWork) == 0) {
    const u32 written = env.mem->read<u32>(desc0 + kGdDescWritten).value_or(0);
    const usize final_sz =
        (written > 0 && written <= saving_staging_.size()) ? written : saving_staging_.size();
    saving_staging_.shrink(final_sz);
    store().staging.save_buf = std::move(saving_staging_);
    store().slots[sg.slot_idx] = std::move(store().staging);
    store().staging.clear();
    set_status("saved");
    render::post_noticef("memfile %u saved", static_cast<unsigned>(sg.slot_idx + 1));
    state_ = Idle{};
    return;
  }
  if (sg.timeout.tick()) {
    saving_staging_.reset();
    store().staging.clear();
    set_status("save timed out");
    render::post_notice("memfile save timed out");
    state_ = Idle{};
  }
}

// A few frames after the GameData load: resyncs the managers that cache GameData, then loads.
void MemfileFeature::frame(LoadingGd& lg, const game::GameEnv& env) noexcept {
  if (!lg.timeout.tick() && lg.timeout.remaining > kGdLoadTimeout - 5u)
    return;
  const usize idx = lg.slot_idx;
  const bool fast = lg.fast_reload;
  if (env.valid()) {
    world_hook(env, env.build->wm_on_load);
    navi_on_load(env);
    resync_scene_gd_component(env, kSceneTimer, env.build->vt_timer_mgr);
    resync_scene_gd_component(env, kSceneMinigame, env.build->vt_minigame_mgr);
  }
  (void)quests_feature().sync_on_load();
  begin_direct_load(idx, fast, true);
}

// Fast reload: until the gimmick reset request has come and gone, or the game has run a while.
void MemfileFeature::frame(FastWaitReset& fw) noexcept {
  auto gd = game::active_gamedata();
  const bool req = gd ? gd->get_bool(kFieldReqResetGimmick).value_or(false) : false;
  if (req)
    fw.saw_req = true;
  if (!gd || !gd->game_paused())
    ++fw.unpaused_frames;
  if ((fw.saw_req && !req) || fw.unpaused_frames >= 12u || fw.timeout.tick())
    begin_post_load(fw.slot_idx, true);
}

// Until the map has unloaded and loaded again and Link has been there kQuietFrames frames.
void MemfileFeature::frame(WaitLoading& wl) noexcept {
  auto gd = game::active_gamedata();
  const bool loading_banc =
      gd ? gd->get_bool(game::field::kIsLoadingBanc.hash).value_or(false) : false;
  const uptr cur_link = game::link_actor();
  if (loading_banc || (wl.old_actor && cur_link != wl.old_actor))
    wl.saw_unload = true;
  bool done = false;
  if (wl.saw_unload && !loading_banc && cur_link != 0)
    done = ++wl.quiet_frames >= kQuietFrames;
  else
    wl.quiet_frames = 0;
  if (done || wl.timeout.tick()) {
    if (gd)
      (void)gd->set_bool(kFieldOverrideTraverse, false);
    begin_post_load(wl.slot_idx, false);
  }
}

void MemfileFeature::frame(RestoreActors& ra) noexcept {
  const bool first = (ra.pass == 0);
  const bool last = (ra.pass + 1 >= kActorRestorePasses);
  restore_actors_pass(store().slots[ra.slot_idx], ra.slot_idx, first, last);
  place_link_from_slot(store().slots[ra.slot_idx]);
  ++ra.pass;
  if (!last)
    return;
  const usize idx = ra.slot_idx;
  const bool fast = ra.fast_reload;
  if (store().slots[idx].held.valid) {
    begin_held_restore();
    state_ = RestoreHeld{idx, fast};
  } else {
    enter_camera_or_done(idx, fast);
  }
}

// Writes the saved camera until it has reached the saved view or stopped moving.
void MemfileFeature::frame(RestoreCamera& rc, const game::GameEnv& env) noexcept {
  const auto& s = store().slots[rc.slot_idx];
  if (env.valid())
    apply_camera_state(env, s);
  ++rc.frames;
  bool settled = false;
  if (rc.frames >= kCameraWriteFrames) {
    if (auto pose = game::CameraSteer::read_pose(); pose.has_value()) {
      const f32 ax = static_cast<f32>(pose->at[0]);
      const f32 ay = static_cast<f32>(pose->at[1]);
      const f32 az = static_cast<f32>(pose->at[2]);
      const f32 gap =
          std::max({std::fabs(ax - s.view[3]), std::fabs(ay - s.view[4]), std::fabs(az - s.view[5])});
      const f32 moved = std::max({std::fabs(ax - rc.last_at[0]), std::fabs(ay - rc.last_at[1]),
                                  std::fabs(az - rc.last_at[2])});
      rc.last_at = {ax, ay, az};
      settled = gap <= kCameraNear || moved <= kCameraStill;
    } else {
      settled = true;
    }
  }
  if (settled || rc.timeout.tick())
    finish_camera_restore(rc.slot_idx, rc.fast_reload);
}

// After a load: puts the saved camera back when the game turns it too far, a few times at most.
void MemfileFeature::frame(CameraGuard& cg, const game::GameEnv& env) noexcept {
  if (cg.frames_left == 0) {
    state_ = Idle{};
    return;
  }
  --cg.frames_left;
  if (cg.reapplies < kCameraGuardReapplies && camera_angle_exceeded(store().slots[cg.slot_idx])) {
    if (env.valid())
      apply_camera_state(env, store().slots[cg.slot_idx]);
    ++cg.reapplies;
  }
}

void MemfileFeature::on_frame(bool menu_open) noexcept {
  if (!menu_open)
    handle_binds();
  const auto env = game::active_env();
  // Each state's frame() may replace state_ last thing, after its last use of the state.
  std::visit(Overloaded{
                 [](Idle&) noexcept {},
                 [&](SavingGd& s) noexcept { frame(s, env); },
                 [&](CancelEvent& ce) noexcept {
                   if (eventskip_feature().flow_name().empty() || ce.timeout.tick())
                     start_gd_load(ce.slot_idx, ce.fast_reload);
                 },
                 [&](LoadingGd& s) noexcept { frame(s, env); },
                 [&](FastWaitReset& s) noexcept { frame(s); },
                 [&](WaitLoading& s) noexcept { frame(s); },
                 [&](RestoreActors& s) noexcept { frame(s); },
                 [&](RestoreHeld& rh) noexcept {
                   if (step_held_restore(store().slots[rh.slot_idx], rh.slot_idx, 0))
                     enter_camera_or_done(rh.slot_idx, rh.fast_reload);
                 },
                 [&](RestoreCamera& s) noexcept { frame(s, env); },
                 [&](CameraGuard& s) noexcept { frame(s, env); },
             },
             state_);
}

// --- SD card export/import ---------------------------------------------------------------------

bool MemfileFeature::export_slot(usize idx, platform::IFileSystem& fs, std::string_view path,
                                 std::string_view name) noexcept {
  if (idx >= kMemfileSlots || !store().slots[idx].occupied) {
    render::post_notice("that memfile is empty");
    return false;
  }
  auto buf = encode_szm_alloc(store().slots[idx], name, active_game_version(), PACKAGE_VERSION, g_memfile_pool);
  if (!buf) {
    set_status(szm_error_message(buf.error()));
    render::post_notice(szm_error_message(buf.error()));
    return false;
  }
  (void)platform::ensure_dir_path(fs, kSzmDir);
  if (!fs.write_file(path, buf->span()).has_value()) {
    set_status("couldn't write memfile");
    render::post_notice("couldn't write the memfile to the SD card");
    return false;
  }
  set_status("exported");
  FixedString<48> nbuf{};
  nbuf.assign(name);
  render::post_noticef("memfile %u exported as %s", static_cast<unsigned>(idx + 1), nbuf.c_str());
  return true;
}

bool MemfileFeature::import_slot(usize idx, platform::IFileSystem& fs,
                                 std::string_view path) noexcept {
  if (idx >= kMemfileSlots)
    return false;
  // The decode goes into the staging slot (not a ~11 KiB local): it's only in use while a save
  // is being captured.
  if (std::holds_alternative<SavingGd>(state_)) {
    set_status("busy saving");
    return false;
  }
  auto fail = [this](std::string_view msg) noexcept {
    set_status(msg);
    render::post_notice(msg);
    return false;
  };
  auto file = fs.open_scoped_file(path, platform::OpenMode::Read);
  if (!file.has_value())
    return fail("couldn't open that memfile");
  const auto fsize = file->size();
  if (!fsize.has_value() || *fsize <= 0 || *fsize > static_cast<i64>(kGdMaxSaveBuf + (1u << 20)))
    return fail("couldn't read that memfile");
  auto buf = MemfileBuf::alloc(g_memfile_pool, static_cast<usize>(*fsize));
  if (!buf)
    return fail(szm_error_message(SzmError::OutOfMemory));
  const auto n = file->read_at(0, buf.span());
  if (!n.has_value())
    return fail("couldn't read that memfile");
  auto& loaded = store().staging;
  loaded.clear();
  auto res = decode_szm({buf.data(), *n}, loaded, active_game_version(), g_memfile_pool);
  if (!res.has_value() && res.error() == SzmError::OutOfMemory && store().slots[idx].occupied) {
    store().slots[idx].clear();
    loaded.clear();
    res = decode_szm({buf.data(), *n}, loaded, active_game_version(), g_memfile_pool);
  }
  if (!res.has_value()) {
    loaded.clear();
    return fail(szm_error_message(res.error()));
  }
  store().slots[idx] = std::move(loaded);
  loaded.clear();
  set_status("imported");
  return true;
}

// --- Settings & Remote -------------------------------------------------------------------------

void MemfileFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("memfile_fast_reload", fast_reload_);
  s.visit("memfile_session", session_);
  s.visit("memfile_actors", actors_);
}

bool MemfileFeature::remote_memfile(std::string_view args, StringSink& out) noexcept {

  const auto next_tok = [](std::string_view& s) noexcept { return next_token(s); };

  auto sub = next_tok(args);
  auto parse_slot = [&](std::string_view tok) noexcept -> usize {
    if (tok.empty())
      return active_slot_;
    const int n = static_cast<int>(tok[0] - '1');
    return (n >= 0 && n < static_cast<int>(kMemfileSlots)) ? static_cast<usize>(n) : active_slot_;
  };

  if (sub == "save") {
    const usize idx = parse_slot(next_tok(args));
    out.cat(save_slot(idx) ? "ok" : "err");
    return true;
  }
  if (sub == "load") {
    const usize idx = parse_slot(next_tok(args));
    out.cat(load_slot(idx) ? "ok" : "err");
    return true;
  }
  if (sub == "slot") {
    auto tok = next_tok(args);
    if (!tok.empty())
      active_slot_ = parse_slot(tok);
    out.cat(static_cast<i64>(active_slot_ + 1));
    return true;
  }
  if (sub == "status") {
    out.cat(status_.empty() ? "idle" : status_.view());
    return true;
  }
  if (sub == "clear") {
    clear_slot(parse_slot(next_tok(args)));
    out.cat("ok");
    return true;
  }
  const std::pair<std::string_view, bool*> toggles[] = {
      {"fast", &fast_reload_}, {"session", &session_}, {"actors", &actors_}};
  for (const auto& [key, flag] : toggles) {
    if (sub != key)
      continue;
    const auto tok = next_tok(args);
    if (!tok.empty())
      *flag = (tok != "0" && tok != "off");
    out.cat(*flag ? "on" : "off");
    return true;
  }
  out.cat("usage: memfile <save|load|slot|clear|status|fast|session|actors> [1-5]");
  return true;
}

std::span<const app::FeatureVerb> MemfileFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("memfile", &MemfileFeature::remote_memfile)};
  return kVerbs;
}

}  // namespace gz::features
