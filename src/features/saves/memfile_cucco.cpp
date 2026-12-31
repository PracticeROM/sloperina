#include <array>
#include <string_view>

#include "core/string.hpp"
#include "features/saves/memfile_actors_internal.hpp"
#include "game/cucco.hpp"
#include "platform/log.hpp"

// Cuccos in a memfile: a Cucco's home, its drowning (the stage and its counter, FINDINGS 9.47 and
// 9.50), its model's fade and its water contact, captured with the scene's actors and with the actor
// Link holds, and put back after a load by taking the Cucco into InterruptDrown and setting the
// stage's counters over the next frames.

namespace gz::features {

namespace memfile_detail {

namespace {

using game::kCuccoNodeFadeIn;
using game::kCuccoNodeInWater;
using game::kCuccoNodeJump;
using game::kCuccoNodeJumpAir;
using game::kCuccoNodeLand;
using game::kCuccoNodeLook;
using game::kCuccoNodeSink;

constexpr u32 kCompVis = 0x10u;
constexpr u32 kBsaActionHolder = 0x1B0u;
constexpr u32 kModelAlphaPrev = 0x84u;
constexpr u32 kModelFadeStep = 0x11Cu;
constexpr u32 kModelDirtyFlags = 0x120u;
constexpr u32 kModelFadeFlags = 0x128u;
constexpr u32 kModelFadeActive = 0x134u;
constexpr u32 kVisFadeFlags = 0xB0u;
constexpr u32 kBsaInterruptSlot = 0x3CD0u;  // [[[bsa+0x3CD0]]+0x18] = InterruptSeq AIController
constexpr u32 kActionVerbDrown = 0x9Du;
constexpr u16 kBsaVerbForceDirect = 0x501u;  // skip the OriginalActionVerbArg filter | restart | cancel

constexpr i32 kCuccoWatchMax = 4;
constexpr i32 kCuccoWatchFrames = 240;
constexpr i32 kDrownRestoreTimeout = 60;
constexpr i32 kDrownJobsMax = 8;

// --- the drowning module's unit and counters -----------------------------------------------------

uptr cucco_drown_unit(uptr actor, uptr* ctrl_out) noexcept {
  if (ctrl_out)
    *ctrl_out = 0;
  const uptr bsa = actor_bsa_comp(actor);
  if (!bsa)
    return 0;
  const uptr holder = ptr(bsa + kBsaActionHolder);
  const uptr ctrl = aligned_ok(holder) && mapped(holder, 0x88u) ? ptr(holder + 0x80u) : 0;
  if (!aligned_ok(ctrl) || !mapped(ctrl, 0x200u) || ptr(ctrl + 0x1F0u) != actor)
    return 0;
  u32 n_defs = 0;
  if (!rd32(ctrl + 0x168u, n_defs) || !n_defs || n_defs > 0x15Eu)
    return 0;
  const uptr defs = ptr(ctrl + 0x170u);
  if (!aligned_ok(defs) || !mapped(defs, static_cast<usize>(n_defs) * 8u))
    return 0;
  uptr def = 0;
  for (u32 i = 0; i < n_defs; ++i) {
    const uptr d = ptr(defs + static_cast<usize>(i) * 8u);
    const uptr file = aligned_ok(d) && mapped(d, 0x18u) ? ptr(d + 0x10u) : 0;
    if (!file || !mapped(file, 0x80u) || !bytes_equal_guest(file, "AIB ", 4))
      continue;
    const u32 pool = rd<u32>(file + 0x24u);
    if (pool < 0x80u || pool > 0x1000000u || !mapped(file + pool, 40))
      continue;
    std::array<char, 40> head{};
    if (!mem().read_bytes(file + pool, {reinterpret_cast<u8*>(head.data()), head.size()}))
      continue;
    if (istarts_with(std::string_view(head.data(), head.size()), game::kCuccoDrownModule)) {
      def = d;
      break;
    }
  }
  if (!def)
    return 0;
  u32 n_units = 0;
  if (!rd32(ctrl + 0x18u, n_units) || !n_units || n_units > 64u)
    return 0;
  const uptr units = ptr(ctrl + 0x20u);
  if (!aligned_ok(units) || !mapped(units, static_cast<usize>(n_units) * 0x18u))
    return 0;
  for (u32 j = 0; j < n_units; ++j) {
    const uptr unit = ptr(units + static_cast<usize>(j) * 0x18u);
    if (aligned_ok(unit) && mapped(unit, 0x90u) && ptr(unit + 0x10u) == def) {
      if (ctrl_out)
        *ctrl_out = ctrl;
      return unit;
    }
  }
  return 0;
}

uptr unit_counter_node(uptr unit, u16 idx) noexcept {
  if (!unit || !game::active_env().valid())
    return 0;
  const uptr vt = main_base() + build().vt_frame_counter_node;
  u32 n_nodes = 0;
  if (rd32(unit + 0x60u, n_nodes) && idx < n_nodes && n_nodes <= 512u) {
    const uptr arr = ptr(unit + 0x68u);
    if (aligned_ok(arr) && mapped(arr + static_cast<usize>(idx) * 8u, 8)) {
      const uptr node = ptr(arr + static_cast<usize>(idx) * 8u);
      if (aligned_ok(node) && mapped(node, 0x60u, true) && ptr(node) == vt && ptr(node + 8u) == unit &&
          rd<u16>(node + 0x1Cu) == idx)
        return node;
    }
  }
  // Fallback scan right after the unit (as drownview does).
  usize span = 0x8000u;
  while (span >= 0x1000u && !mapped(unit, span))
    span /= 2u;
  if (span < 0x1000u)
    return 0;
  for (uptr w = unit; w < unit + span; w += 8u) {
    if (rd<u64>(w) != vt)
      continue;
    if (mapped(w, 0x60u, true) && ptr(w + 8u) == unit && rd<u16>(w + 0x1Cu) == idx)
      return w;
  }
  return 0;
}

bool unit_node_counting(uptr unit, uptr node, u16 idx) noexcept {
  if (!unit || !node || !mapped(node, 0x60u))
    return false;
  // AIControllerUnit+0x88 bitmap: slot 7 (enter) clears bit idx, slot 9 (leave) sets bit idx.
  u32 bits = 0;
  if (rd32(unit + 0x80u, bits) && idx < bits && bits <= 512u) {
    const uptr bmp = ptr(unit + 0x88u);
    const uptr word_at = bmp + static_cast<usize>(idx >> 5) * 4u;
    if (bmp && !(bmp & 3u) && mapped(word_at, 4)) {
      if (rd<u32>(word_at) & (1u << (idx & 31u)))
        return false;
    }
  }
  if (!(rd<u32>(node + 0x18u) & 2u))
    return false;
  return rd<u8>(node + 0x1Eu) == rd<u8>(node + 0x58u);
}

// Module-local blackboard ([unit + 0x20], else [ctrl + 0x1F8]).
uptr unit_local_blackboard(uptr unit, uptr ctrl, bool write) noexcept {
  const uptr ubb = unit && mapped(unit + 0x20u, 8) ? ptr(unit + 0x20u) : 0;
  if (aligned_ok(ubb) && mapped(ubb, kBbStructLen, write))
    return ubb;
  const uptr cbb = ctrl && mapped(ctrl + 0x1F8u, 8) ? ptr(ctrl + 0x1F8u) : 0;
  return aligned_ok(cbb) && mapped(cbb, kBbStructLen, write) ? cbb : 0;
}

// --- fade and water contact ----------------------------------------------------------------------

uptr actor_vis_flags_addr(uptr actor, bool write) noexcept {
  const uptr vis = actor_comp(actor, kCompVis);
  return vis && mapped(vis + kVisFadeFlags, 1, write) ? vis + kVisFadeFlags : 0;
}

void capture_model_fade(uptr actor, MemfileCucco& c, bool in_drown) noexcept {
  const uptr model = actor_model_comp(actor, false);
  if (!model)
    return;
  const f32 alpha = rd<f32>(model + kModelAlpha);
  const f32 step = rd<f32>(model + kModelFadeStep);
  const u32 fflags = rd<u32>(model + kModelFadeFlags);
  const u8 active = rd<u8>(model + kModelFadeActive);
  const uptr vis_p = actor_vis_flags_addr(actor, false);
  const u8 vflags = vis_p ? rd<u8>(vis_p) : 0;
  if (!(alpha >= 0.0f && alpha <= 1.0f))
    return;
  // Ignore the normal LOD spawn fade-in (bit 0x04, active 0) on Cuccos that aren't drowning.
  const bool fading_out_or_hidden = (fflags & 0x08u) || active || (vflags & 0x30u);
  const bool fading_any = fading_out_or_hidden || alpha < 0.999f || (fflags & 0x0Cu);
  if (in_drown ? fading_any : fading_out_or_hidden) {
    c.flags |= kCuccoFFade;
    c.model_alpha = alpha;
    c.model_fade_step = (step > 0.0f && step <= 1.0f) ? step : (1.0f / 6.0f);
    c.model_fade_flags = fflags;
    c.model_fade_active = active;
    c.model_vis_flags = vflags;
  }
}

void restore_model_fade(uptr actor, const MemfileCucco& c) noexcept {
  if (!(c.flags & kCuccoFFade))
    return;
  const uptr model = actor_model_comp(actor, true);
  if (!model)
    return;
  const f32 alpha = c.model_alpha;
  if (!(alpha >= 0.0f && alpha <= 1.0f))
    return;
  const f32 step = (c.model_fade_step > 0.0f && c.model_fade_step <= 1.0f) ? c.model_fade_step : (1.0f / 6.0f);
  wr<f32>(model + kModelAlpha, alpha);
  wr<f32>(model + kModelAlphaPrev, alpha);
  wr<f32>(model + kModelFadeStep, step);
  const u32 fflags = (rd<u32>(model + kModelFadeFlags) & ~0x40CCu) | (c.model_fade_flags & 0x40CCu);
  wr<u32>(model + kModelFadeFlags, fflags);
  wr<u32>(model + kModelDirtyFlags, rd<u32>(model + kModelDirtyFlags) | 0x2500u);
  wr<u8>(model + kModelFadeActive, c.model_fade_active);
  if (const uptr vis_p = actor_vis_flags_addr(actor, true)) {
    const u8 cur = rd<u8>(vis_p);
    wr<u8>(vis_p, static_cast<u8>((cur & ~0x30u) | (c.model_vis_flags & 0x30u)));
  }
}

uptr actor_water_contact_info(uptr actor, bool write) noexcept {
  if (!actor || !mapped(actor + kActorComponents, 8))
    return 0;
  const uptr comps = ptr(actor + kActorComponents);
  const uptr phys = aligned_ok(comps) && mapped(comps + kCompPhysics, 8) ? ptr(comps + kCompPhysics) : 0;
  const uptr p20 = aligned_ok(phys) && mapped(phys + 0x20u, 8) ? ptr(phys + 0x20u) : 0;
  const uptr cct = aligned_ok(p20) && mapped(p20 + 0x10u, 8) ? ptr(p20 + 0x10u) : 0;
  const uptr c8 = aligned_ok(cct) && mapped(cct + 0x08u, 8) ? ptr(cct + 0x08u) : 0;
  const uptr wi = aligned_ok(c8) && mapped(c8 + 0x38u, 8) ? ptr(c8 + 0x38u) : 0;
  return aligned_ok(wi) && mapped(wi, 0x1D2u, write) ? wi : 0;
}

void capture_water_contact(uptr actor, MemfileCucco& out) noexcept {
  const uptr wi = actor_water_contact_info(actor, false);
  if (!wi)
    return;
  const u16 f1d0 = rd<u16>(wi + 0x1D0u);
  const u8 f190 = rd<u8>(wi + 0x190u);
  f32 depth = rd<f32>(wi + 0x120u);
  if (depth != depth || depth < -1e6f || depth > 1e6f)
    depth = 0.0f;
  if ((out.flags & kCuccoFDrown) || (f1d0 & 1u) || (f190 & 1u)) {
    out.water_1d0 = f1d0;
    out.water_190 = f190;
    out.water_depth = depth;
    out.flags |= kCuccoFWater;
  }
}

void restore_water_contact(uptr actor, const MemfileCucco& c) noexcept {
  if (!(c.flags & kCuccoFWater))
    return;
  const uptr wi = actor_water_contact_info(actor, true);
  if (!wi)
    return;
  wr<u16>(wi + 0x1D0u, c.water_1d0);
  wr<u8>(wi + 0x190u, c.water_190);
  if (c.water_depth == c.water_depth && c.water_depth > -1e6f && c.water_depth < 1e6f)
    wr<f32>(wi + 0x120u, c.water_depth);
}

// --- the jobs that follow a load -----------------------------------------------------------------

struct DrownJob {
  bool active = false;
  uptr actor = 0;
  MemfileCucco cucco{};
  i32 frames = 0;
  i32 delay = 0;
  bool lwc_set = false;
  bool logged_req = false;
  bool logged_enter = false;
};

struct CuccoWatch {
  bool active = false;
  uptr actor = 0;
  i32 frames = 0;
  u32 last_state = 0;
  u32 last_verb = 0;
  u8 last_force_ret = 0;
  bool logged_fade = false;
  std::array<f32, 3> last_pos{};
};

struct CuccoPostLoad {
  std::array<DrownJob, kDrownJobsMax> drown_jobs{};
  std::array<CuccoWatch, kCuccoWatchMax> cucco_watches{};
};

constinit CuccoPostLoad g_post{};

void watch_nearby_cucco(uptr actor, const MemfileSlot& st) noexcept {
  if (!actor || !st.have_pos || !mapped(actor + kActorPos, 12))
    return;
  std::array<f32, 3> p{};
  (void)read_pod(mem(), actor + kActorPos, p);
  const f32 dx = p[0] - static_cast<f32>(st.x), dy = p[1] - static_cast<f32>(st.y),
            dz = p[2] - static_cast<f32>(st.z);
  if (dx * dx + dy * dy + dz * dz > 15.0f * 15.0f)
    return;
  for (const auto& w : g_post.cucco_watches)
    if (w.active && w.actor == actor)
      return;
  for (auto& w : g_post.cucco_watches) {
    if (w.active)
      continue;
    const u32 astate = actor_state(actor);
    const u32 verb = actor_cur_verb(actor);
    u8 fr = 0;
    (void)bb_read_bool(actor_own_blackboard(actor), "DoForceReturnHome", fr);
    const f32 alpha = actor_model_alpha(actor);
    w = CuccoWatch{true, actor, 0, astate, verb, fr, alpha < 0.95f, p};
    platform::log_printf("memfiles: watch cucco %#lx pos=%.1f,%.1f,%.1f state=%u verb=%#x alpha=%.2f force_ret=%u",
                         static_cast<unsigned long>(actor), static_cast<double>(p[0]), static_cast<double>(p[1]),
                         static_cast<double>(p[2]), static_cast<unsigned>(astate), static_cast<unsigned>(verb),
                         static_cast<double>(alpha), static_cast<unsigned>(fr));
    return;
  }
}

bool cucco_fade_active(const MemfileCucco& c) noexcept {
  return (c.flags & kCuccoFFade) &&
         (c.model_alpha < 0.999f || (c.model_fade_flags & 0x0Cu) || c.model_fade_active ||
          (c.model_vis_flags & 0x30u));
}

// The drown module's Enter sets IsForceWarp = !IsSafeLandedFromDrown: early stages want 1 (no
// straight jump to FadeOut + SINK), SINK/FADE_IN/LAND want 0.
bool cucco_want_force_warp(const MemfileCucco& c) noexcept {
  if (c.active_node == kCuccoNodeSink || c.active_node == kCuccoNodeFadeIn || c.active_node == kCuccoNodeLand)
    return true;
  if (c.active_node == 0xFFFFu)
    return cucco_fade_active(c);
  return false;
}

void cucco_prep_drown_enter(uptr actor, const MemfileCucco& c) noexcept {
  if (const uptr own_bb = actor_own_blackboard(actor))
    (void)bb_write_bool(own_bb, "IsSafeLandedFromDrown", cucco_want_force_warp(c) ? 0u : 1u);
}

u32 bsa_slot0_verb(uptr bsa) noexcept {
  if (!bsa || !mapped(bsa + kBsaActionSlots, 8))
    return 0;
  const uptr slot0 = ptr(bsa + kBsaActionSlots);
  if (!aligned_ok(slot0) || !mapped(slot0, 0x50u))
    return 0;
  const u32 v28 = rd<u32>(slot0 + 0x28u), v4c = rd<u32>(slot0 + 0x4Cu);
  return v28 == 0x11Au ? v4c : v28;
}

bool aib_file_has_name(uptr file, const char* needle) noexcept {
  if (!file || !mapped(file, 0x80u) || !bytes_equal_guest(file, "AIB ", 4))
    return false;
  const u32 pool = rd<u32>(file + 0x24u);
  const u32 fn_off = rd<u32>(file + 0x08u);
  const std::array<u32, 2> offs = {pool, fn_off && fn_off < 0x100000u ? pool + fn_off : 0u};
  for (const u32 off : offs) {
    if (off < 0x80u || off > 0x1000000u)
      continue;
    const usize span = mapped(file + off, 96) ? 96u : (mapped(file + off, 32) ? 32u : 0u);
    if (!span)
      continue;
    std::array<char, 96> name{};
    if (!mem().read_bytes(file + off, {reinterpret_cast<u8*>(name.data()), span}))
      continue;
    for (usize i = 0; i < span && name[i]; ++i)
      if (istarts_with(std::string_view(name.data() + i, span - i), needle))
        return true;
  }
  return false;
}

// An AIController's AINB name, through its root unit or its definitions array.
bool ai_wrapper_has_name(uptr wrapper, const char* needle) noexcept {
  if (!aligned_ok(wrapper) || !mapped(wrapper, 0x1B0u, true))
    return false;
  const uptr p = ptr(wrapper + 0x20u);
  const uptr unit = aligned_ok(p) && mapped(p, 8) ? ptr(p) : 0;
  const uptr def = aligned_ok(unit) && mapped(unit, 0x18u) ? ptr(unit + 0x10u) : 0;
  const uptr file = aligned_ok(def) && mapped(def, 0x18u) ? ptr(def + 0x10u) : 0;
  if (aib_file_has_name(file, needle))
    return true;
  u32 n_defs = 0;
  if (rd32(wrapper + 0x168u, n_defs) && n_defs && n_defs <= 0x15Eu) {
    const uptr defs = ptr(wrapper + 0x170u);
    if (aligned_ok(defs) && mapped(defs, static_cast<usize>(n_defs) * 8u)) {
      for (u32 i = 0; i < n_defs; ++i) {
        const uptr d = ptr(defs + static_cast<usize>(i) * 8u);
        const uptr f = aligned_ok(d) && mapped(d, 0x18u) ? ptr(d + 0x10u) : 0;
        if (aib_file_has_name(f, needle))
          return true;
      }
    }
  }
  return false;
}

uptr bsa_interruptseq_ctrl(uptr actor, uptr bsa) noexcept {
  if (!bsa || !mapped(bsa + kBsaInterruptSlot, 8))
    return 0;
  const uptr p1 = ptr(bsa + kBsaInterruptSlot);
  const uptr p2 = aligned_ok(p1) && mapped(p1, 8) ? ptr(p1) : 0;
  const uptr w = aligned_ok(p2) && mapped(p2, 0x20u) ? ptr(p2 + 0x18u) : 0;
  if (ai_wrapper_has_name(w, "interruptseq"))
    return w;
  if (aligned_ok(w) && mapped(w, 0x200u, true) && ptr(w + 0x1F0u) == actor)
    return w;
  return 0;
}

// Enters InterruptDrown (0x9D) through InterruptSeq, as the game does (FINDINGS 9.50); falls back
// to BSAComponent::setActionVerb with flags 0x501.
int cucco_trigger_drown_interrupt(uptr actor, uptr bsa, const MemfileCucco& c, int* via_out) noexcept {
  if (via_out)
    *via_out = 0;
  cucco_prep_drown_enter(actor, c);
  if (bsa && game::active_env().valid() && build().ai_controller_update) {
    const uptr intseq = bsa_interruptseq_ctrl(actor, bsa);
    const uptr comps = mapped(actor + kActorComponents, 8) ? ptr(actor + kActorComponents) : 0;
    const uptr phys = aligned_ok(comps) && mapped(comps + kCompPhysics, 8) ? ptr(comps + kCompPhysics) : 0;
    const uptr p20 = aligned_ok(phys) && mapped(phys + 0x20u, 8) ? ptr(phys + 0x20u) : 0;
    if (intseq && aligned_ok(p20) && mapped(p20, 0x18u)) {
      const uptr cct = ptr(p20 + 0x10u);
      uptr winfo = 0, water = 0;
      u16 orig_1d0 = 0;
      u8 orig_190 = 0;
      f32 orig_depth = 0.0f, orig_f78 = 0.0f, orig_f38 = 0.0f;
      bool armed = false;

      if (aligned_ok(cct) && mapped(cct + 0x08u, 8)) {
        const uptr c8 = ptr(cct + 0x08u);
        const uptr wi = aligned_ok(c8) && mapped(c8 + 0x38u, 8) ? ptr(c8 + 0x38u) : 0;
        if (aligned_ok(wi) && mapped(wi, 0x1D2u, true)) {
          winfo = wi;
          orig_1d0 = rd<u16>(winfo + 0x1D0u);
          orig_190 = rd<u8>(winfo + 0x190u);
          orig_depth = rd<f32>(winfo + 0x120u);
          wr<u16>(winfo + 0x1D0u, static_cast<u16>(orig_1d0 | 1u));
          wr<u8>(winfo + 0x190u, static_cast<u8>(orig_190 | 1u));
          wr<f32>(winfo + 0x120u, 100.0f);
          armed = true;
        }
      } else if (mapped(p20, 0x198u)) {
        const uptr body = ptr(p20 + 0x190u);
        if (aligned_ok(body) && mapped(body, 0x218u)) {
          const uptr w = ptr(body + 0x210u);
          if (aligned_ok(w) && mapped(w, 0x7Cu, true)) {
            const f32 body_y = rd<f32>(body + 0x9Cu);
            water = w;
            orig_f78 = rd<f32>(water + 0x78u);
            orig_f38 = rd<f32>(water + 0x38u);
            wr<f32>(water + 0x78u, 1.0f);
            wr<f32>(water + 0x38u, body_y + 100.0f);
            armed = true;
          }
        }
      }

      if (armed) {
        // Clear slot0's "already requested this frame" so the interrupt's enter isn't rejected.
        if (mapped(bsa + kBsaActionSlots, 8)) {
          const uptr slot0 = ptr(bsa + kBsaActionSlots);
          if (aligned_ok(slot0) && mapped(slot0 + kBsaSlotFlags, 1, true))
            wr<u8>(slot0 + kBsaSlotFlags, static_cast<u8>(rd<u8>(slot0 + kBsaSlotFlags) & ~2u));
        }
        // Clear bit 3 ("forbid interrupt") on cur_verb's flag entry for the call.
        const u32 sv = bsa_slot0_verb(bsa);
        uptr vflag_p = 0;
        u8 orig_vflag = 0;
        if (sv < 282u && mapped(bsa + 0x4B0u + static_cast<usize>(sv) * 16u + 9u, 1, true)) {
          vflag_p = bsa + 0x4B0u + static_cast<usize>(sv) * 16u + 9u;
          orig_vflag = rd<u8>(vflag_p);
          if (orig_vflag & 8u)
            wr<u8>(vflag_p, static_cast<u8>(orig_vflag & ~8u));
          else
            vflag_p = 0;
        }

        f32 dt0 = 1.0f / 60.0f, dt1 = 1.0f / 60.0f;
        if (mapped(bsa + 0x38u, 8)) {
          const f32 a = rd<f32>(bsa + 0x38u), b = rd<f32>(bsa + 0x3Cu);
          if (a == a && a > 0.0f && a < 10.0f)
            dt0 = a;
          if (b == b && b > 0.0f && b < 10.0f)
            dt1 = b;
        }

        if (g_hooks && g_hooks->ai_ctrl_update)
          g_hooks->ai_ctrl_update(intseq, dt0, dt1);
        else
          game::call_game<void(uptr, f32, f32)>(main_base(), build().ai_controller_update, intseq, dt0, dt1);

        if (vflag_p)
          wr<u8>(vflag_p, orig_vflag);
        if (winfo) {
          wr<u16>(winfo + 0x1D0u, orig_1d0);
          wr<u8>(winfo + 0x190u, orig_190);
          wr<f32>(winfo + 0x120u, orig_depth);
        } else if (water) {
          wr<f32>(water + 0x78u, orig_f78);
          wr<f32>(water + 0x38u, orig_f38);
        }

        if (bsa_slot0_verb(bsa) == kActionVerbDrown) {
          if (via_out)
            *via_out = 1;
          return 0;
        }
      }
    }
  }
  if (via_out)
    *via_out = 2;
  return bsa_request_verb(bsa, kActionVerbDrown, 0, kBsaVerbForceDirect);
}

void set_counter_elapsed(uptr node, f32 val) noexcept {
  if (node && mapped(node + 0x20u, 4, true))
    wr<f32>(node + 0x20u, val);
}

void step_drown_job(DrownJob& j) noexcept {
  if (!mapped(j.actor, kActorPreActor + 8u)) {
    j.active = false;
    return;
  }
  const u32 state = actor_state(j.actor);
  if (state >= 7u) {
    j.active = false;
    return;
  }
  if (j.delay > 0) {
    j.delay--;
    return;
  }
  j.frames++;
  if (j.frames > kDrownRestoreTimeout) {
    platform::log_printf("memfiles: drown_job timeout %#lx want=%u verb=%#x slot0=%#x state=%u",
                         static_cast<unsigned long>(j.actor), static_cast<unsigned>(j.cucco.active_node),
                         static_cast<unsigned>(actor_cur_verb(j.actor)),
                         static_cast<unsigned>(bsa_slot0_verb(actor_bsa_comp(j.actor))), static_cast<unsigned>(state));
    j.active = false;
    return;
  }
  // Wait for LOD-paused / waking Cuccos (state 5/6) to reach state 4 before spending verb retries.
  // Keep IsSafeLandedFromDrown prepared until InterruptDrown enters (held BB re-apply can clobber it).
  if (state != 4u) {
    cucco_prep_drown_enter(j.actor, j.cucco);
    return;
  }
  uptr ctrl = 0;
  const uptr unit = cucco_drown_unit(j.actor, &ctrl);
  if (!unit || !ctrl)
    return;
  const uptr bsa = actor_bsa_comp(j.actor);
  u32 cur_verb = 0;
  const bool in_drown = bsa && rd32(bsa + kBsaCurVerb, cur_verb) && cur_verb == kActionVerbDrown;
  if (!in_drown) {
    cucco_prep_drown_enter(j.actor, j.cucco);
    // InterruptSeq may have switched slot0 last frame: give bsa+0x54 a tick to confirm it.
    if (bsa_slot0_verb(bsa) == kActionVerbDrown && j.frames < 4)
      return;
    if (j.frames <= 20) {
      int via = 0;
      const int rc = cucco_trigger_drown_interrupt(j.actor, bsa, j.cucco, &via);
      if (!j.logged_req) {
        j.logged_req = true;
        platform::log_printf("memfiles: drown_job req %#lx node=%u ctr=%.1f lwc=%d verb=%#x slot0=%#x via=%d rc=%d",
                             static_cast<unsigned long>(j.actor), static_cast<unsigned>(j.cucco.active_node),
                             static_cast<double>(j.cucco.counter_val), static_cast<int>(j.cucco.landing_water_count),
                             static_cast<unsigned>(cur_verb), static_cast<unsigned>(bsa_slot0_verb(bsa)), via, rc);
      }
    }
    return;
  }
  if (!j.logged_enter) {
    j.logged_enter = true;
    platform::log_printf("memfiles: drown_job entered %#lx want=%u ctr=%.1f lwc=%d (+%df)",
                         static_cast<unsigned long>(j.actor), static_cast<unsigned>(j.cucco.active_node),
                         static_cast<double>(j.cucco.counter_val), static_cast<int>(j.cucco.landing_water_count),
                         j.frames);
  }
  // Keep the saved WaterContactInfo applied while entering and fast-forwarding InterruptDrown.
  restore_water_contact(j.actor, j.cucco);

  const uptr local_bb = unit_local_blackboard(unit, ctrl, true);
  const u16 want = j.cucco.active_node;
  if (want == 0xFFFFu) {
    if (cucco_fade_active(j.cucco))
      restore_model_fade(j.actor, j.cucco);
    j.active = false;
    return;
  }

  const uptr n35 = unit_counter_node(unit, kCuccoNodeInWater);
  const uptr n125 = unit_counter_node(unit, kCuccoNodeLook);
  const uptr n77 = unit_counter_node(unit, kCuccoNodeJump);
  const uptr n14 = unit_counter_node(unit, kCuccoNodeSink);
  const uptr n18 = unit_counter_node(unit, kCuccoNodeFadeIn);
  const uptr n31 = unit_counter_node(unit, kCuccoNodeLand);

  if (want == kCuccoNodeInWater) {
    if (n35 && unit_node_counting(unit, n35, kCuccoNodeInWater)) {
      set_counter_elapsed(n35, j.cucco.counter_val);
      j.active = false;
    }
    return;
  }
  if (want == kCuccoNodeLook) {
    if (n35 && unit_node_counting(unit, n35, kCuccoNodeInWater))
      set_counter_elapsed(n35, 30.0f);
    if (n125 && unit_node_counting(unit, n125, kCuccoNodeLook)) {
      set_counter_elapsed(n125, j.cucco.counter_val);
      j.active = false;
    }
    return;
  }
  if (want == kCuccoNodeJump) {
    if (n35 && unit_node_counting(unit, n35, kCuccoNodeInWater))
      set_counter_elapsed(n35, 30.0f);
    if (n125 && unit_node_counting(unit, n125, kCuccoNodeLook)) {
      if (local_bb && !j.lwc_set) {
        (void)bb_write_s32(local_bb, "LandingWaterCount", j.cucco.landing_water_count);
        j.lwc_set = true;
      }
      set_counter_elapsed(n125, 120.0f);
    }
    if (n77 && unit_node_counting(unit, n77, kCuccoNodeJump)) {
      if (local_bb && !j.lwc_set) {
        (void)bb_write_s32(local_bb, "LandingWaterCount", j.cucco.landing_water_count);
        j.lwc_set = true;
      }
      set_counter_elapsed(n77, j.cucco.counter_val);
      const uptr n119 = unit_counter_node(unit, kCuccoNodeJumpAir);
      if (n119 && unit_node_counting(unit, n119, kCuccoNodeJumpAir)) {
        if (j.cucco.air_val >= 0.0f)
          set_counter_elapsed(n119, j.cucco.air_val);
        else if (j.cucco.counter_val >= 10.0f)
          set_counter_elapsed(n119, 10.0f);
      }
      j.active = false;
    }
    return;
  }

  // SINK, FADE_IN or LAND: skip the jump loop through IsForceWarp / LandingWaterCount = 4.
  if (local_bb) {
    (void)bb_write_bool(local_bb, "IsForceWarp", 1);
    (void)bb_write_s32(local_bb, "LandingWaterCount", 4);
  }
  if (n35 && unit_node_counting(unit, n35, kCuccoNodeInWater))
    set_counter_elapsed(n35, 30.0f);
  if (n125 && unit_node_counting(unit, n125, kCuccoNodeLook))
    set_counter_elapsed(n125, 120.0f);
  if (n77 && unit_node_counting(unit, n77, kCuccoNodeJump))
    set_counter_elapsed(n77, 600.0f);

  if (want == kCuccoNodeSink) {
    if (n14 && unit_node_counting(unit, n14, kCuccoNodeSink)) {
      set_counter_elapsed(n14, j.cucco.counter_val);
      restore_model_fade(j.actor, j.cucco);
      j.active = false;
    }
    return;
  }
  if (n14 && unit_node_counting(unit, n14, kCuccoNodeSink))
    set_counter_elapsed(n14, 60.0f);
  if (want == kCuccoNodeFadeIn) {
    if (n18 && unit_node_counting(unit, n18, kCuccoNodeFadeIn)) {
      set_counter_elapsed(n18, j.cucco.counter_val);
      restore_model_fade(j.actor, j.cucco);
      j.active = false;
    }
    return;
  }
  if (n18 && unit_node_counting(unit, n18, kCuccoNodeFadeIn))
    set_counter_elapsed(n18, 10.0f);
  if (want == kCuccoNodeLand && n31 && unit_node_counting(unit, n31, kCuccoNodeLand)) {
    set_counter_elapsed(n31, j.cucco.counter_val);
    restore_model_fade(j.actor, j.cucco);
    j.active = false;
  }
}

}  // namespace

bool capture_cucco_state(uptr actor, u64 instance_id, u32 name_hash, MemfileCucco& out) noexcept {
  out = MemfileCucco{};
  out.instance_id = instance_id;
  out.name_hash = name_hash;
  out.active_node = 0xFFFFu;
  out.air_val = -1.0f;
  out.model_alpha = 0.0f;
  if (read_home_pos(actor, out.home_pos))
    out.flags |= kCuccoFHome;

  uptr ctrl = 0;
  const uptr unit = cucco_drown_unit(actor, &ctrl);
  if (unit && ctrl) {
    static constexpr std::array<u16, 6> kOrder = {
        kCuccoNodeSink, kCuccoNodeFadeIn, kCuccoNodeLand, kCuccoNodeJump, kCuccoNodeLook, kCuccoNodeInWater,
    };
    const uptr bsa = actor_bsa_comp(actor);
    u32 cur_verb = 0;
    const bool in_drown = bsa && rd32(bsa + kBsaCurVerb, cur_verb) && cur_verb == kActionVerbDrown;
    for (const u16 idx : kOrder) {
      const uptr n = unit_counter_node(unit, idx);
      if (n && unit_node_counting(unit, n, idx)) {
        const f32 val = rd<f32>(n + 0x20u);
        if (val == val && val >= 0.0f && val < 10000.0f) {
          out.active_node = idx;
          out.counter_val = val;
          out.flags |= kCuccoFDrown;
          break;
        }
      }
    }
    if (in_drown && !(out.flags & kCuccoFDrown))
      out.flags |= kCuccoFDrown;
    if (out.active_node == kCuccoNodeJump) {
      const uptr air = unit_counter_node(unit, kCuccoNodeJumpAir);
      if (air && unit_node_counting(unit, air, kCuccoNodeJumpAir)) {
        const f32 aval = rd<f32>(air + 0x20u);
        if (aval == aval && aval >= 0.0f && aval < 1000.0f)
          out.air_val = aval;
      }
    }
    if (const uptr local_bb = unit_local_blackboard(unit, ctrl, false)) {
      i32 lwc = 0;
      if (bb_read_s32(local_bb, "LandingWaterCount", lwc))
        out.landing_water_count = lwc;
    }
  }
  capture_model_fade(actor, out, (out.flags & kCuccoFDrown) != 0);
  capture_water_contact(actor, out);
  if (out.flags & (kCuccoFDrown | kCuccoFFade)) {
    platform::log_printf(
        "memfile save: cucco id=%#lx flags=%#x node=%u ctr=%.1f lwc=%d alpha=%.2f fflags=%#x fact=%u vflags=%#x "
        "w=(%#x,%#x,%.2f)",
        static_cast<unsigned long>(instance_id), static_cast<unsigned>(out.flags),
        static_cast<unsigned>(out.active_node), static_cast<double>(out.counter_val),
        static_cast<int>(out.landing_water_count), static_cast<double>(out.model_alpha),
        static_cast<unsigned>(out.model_fade_flags), static_cast<unsigned>(out.model_fade_active),
        static_cast<unsigned>(out.model_vis_flags), static_cast<unsigned>(out.water_1d0),
        static_cast<unsigned>(out.water_190), static_cast<double>(out.water_depth));
  }
  return out.flags != 0;
}

void queue_drown_job(uptr actor, const MemfileCucco& c, i32 delay) noexcept {
  if (!actor || !(c.flags & kCuccoFDrown))
    return;
  for (const auto& j : g_post.drown_jobs)
    if (j.active && j.actor == actor)
      return;
  for (auto& j : g_post.drown_jobs) {
    if (j.active)
      continue;
    j = DrownJob{};
    j.active = true;
    j.actor = actor;
    j.cucco = c;
    j.delay = delay;
    cucco_prep_drown_enter(actor, c);
    if (delay <= 0 && mapped(actor + kActorState, 4) && actor_state(actor) == 4u) {
      const uptr bsa = actor_bsa_comp(actor);
      u32 cur_verb = 0;
      if (bsa && (!rd32(bsa + kBsaCurVerb, cur_verb) || cur_verb != kActionVerbDrown)) {
        int via = 0;
        const int rc = cucco_trigger_drown_interrupt(actor, bsa, c, &via);
        j.logged_req = true;
        platform::log_printf("memfiles: drown_job req %#lx node=%u ctr=%.1f lwc=%d verb=%#x slot0=%#x via=%d rc=%d",
                             static_cast<unsigned long>(actor), static_cast<unsigned>(c.active_node),
                             static_cast<double>(c.counter_val), static_cast<int>(c.landing_water_count),
                             static_cast<unsigned>(cur_verb), static_cast<unsigned>(bsa_slot0_verb(bsa)), via, rc);
      }
    }
    return;
  }
}

void restore_scene_cucco(const MemfileSlot& st, uptr actor, u64 id, u32 nhash) noexcept {
  const bool is_held = st.held.valid && st.held.instance_id && st.held.instance_id == id;
  const auto* cuccos = st.cuccos ? st.cuccos.as<MemfileCucco>() : nullptr;
  for (u32 ci = 0; cuccos && ci < st.cucco_count; ++ci) {
    const MemfileCucco& cc = cuccos[ci];
    if (cc.instance_id != id || (cc.name_hash && cc.name_hash != nhash))
      continue;
    if (cc.flags & kCuccoFHome)
      (void)write_home_pos(actor, cc.home_pos);
    // The held Cucco's drown/fade waits for the held phase: the bind would interrupt it.
    if (!is_held) {
      if (cc.flags & kCuccoFDrown)
        queue_drown_job(actor, cc, 0);
      else if (cucco_fade_active(cc))
        restore_model_fade(actor, cc);
    }
    break;
  }
  watch_nearby_cucco(actor, st);
}

void apply_held_cucco_state(uptr target, const MemfileHeld& h) noexcept {
  if (h.cucco.flags & kCuccoFHome)
    (void)write_home_pos(target, h.cucco.home_pos);
  if (h.cucco.flags & kCuccoFWater)
    restore_water_contact(target, h.cucco);
  if (!(h.cucco.flags & kCuccoFDrown) && cucco_fade_active(h.cucco))
    restore_model_fade(target, h.cucco);
}

void clear_cucco_jobs() noexcept {
  g_post.drown_jobs = {};
  g_post.cucco_watches = {};
}

void step_drown_jobs() noexcept {
  for (auto& j : g_post.drown_jobs)
    if (j.active)
      step_drown_job(j);
}

void step_cucco_watches() noexcept {
  for (auto& w : g_post.cucco_watches) {
    if (!w.active)
      continue;
    w.frames++;
    if (w.frames > kCuccoWatchFrames || !mapped(w.actor, kActorPreActor + 8u)) {
      if (w.frames <= kCuccoWatchFrames)
        platform::log_printf("memfiles: cucco +%df %#lx unmapped", w.frames, static_cast<unsigned long>(w.actor));
      w.active = false;
      continue;
    }
    const u32 ast = actor_state(w.actor);
    const u32 verb = actor_cur_verb(w.actor);
    u8 fr = 0;
    (void)bb_read_bool(actor_own_blackboard(w.actor), "DoForceReturnHome", fr);
    const f32 alpha = actor_model_alpha(w.actor);
    std::array<f32, 3> p{};
    if (mapped(w.actor + kActorPos, 12))
      (void)read_pod(mem(), w.actor + kActorPos, p);
    const f32 dx = p[0] - w.last_pos[0], dy = p[1] - w.last_pos[1], dz = p[2] - w.last_pos[2];
    const bool jumped = dx * dx + dy * dy + dz * dz > 25.0f;
    const bool fade_now = alpha < 0.95f && !w.logged_fade;
    if (ast != w.last_state || verb != w.last_verb || fr != w.last_force_ret || fade_now || jumped) {
      platform::log_printf(
          "memfiles: cucco +%df %#lx state=%u->%u verb=%#x->%#x alpha=%.2f force_ret=%u pos=%.1f,%.1f,%.1f",
          w.frames, static_cast<unsigned long>(w.actor), static_cast<unsigned>(w.last_state),
          static_cast<unsigned>(ast), static_cast<unsigned>(w.last_verb), static_cast<unsigned>(verb),
          static_cast<double>(alpha), static_cast<unsigned>(fr), static_cast<double>(p[0]), static_cast<double>(p[1]),
          static_cast<double>(p[2]));
      w.last_state = ast;
      w.last_verb = verb;
      w.last_force_ret = fr;
      if (fade_now)
        w.logged_fade = true;
      w.last_pos = p;
    }
    if (ast >= 7u)
      w.active = false;
  }
}

}  // namespace memfile_detail

}  // namespace gz::features
