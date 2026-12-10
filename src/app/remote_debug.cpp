#include "app/remote_debug.hpp"

#include <array>
#include <cmath>

#include "app/remote_args.hpp"
#include "core/binary.hpp"
#include "features/views/guardview.hpp"
#include "game/actors.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "game/phive.hpp"
#include "platform/memory.hpp"
#include "render/nvn_hook.hpp"

namespace gz::app::remote {

namespace {

constexpr usize kMaxNamed = 8;
constexpr i32 kMaxFound = 24;
constexpr u32 kCompScan = 0x800;
constexpr u32 kCompBytes = 0x2000;
constexpr u32 kInnerBytes = 0x200;
constexpr u32 kAttention = 0x578;
constexpr u32 kAttentionSlot = 0x1A70;
constexpr u32 kAttentionSender = 0x160;
constexpr u32 kActorId = 0x18;
constexpr u32 kBsaFlags = 0x24;
constexpr u32 kCompAs = 0x40;
constexpr u32 kAsSlotSize = 0x48;
constexpr u32 kHoldGuard = 0x10;
constexpr u32 kOwnerState = 0x70;

constinit std::array<uptr, kMaxNamed> g_named{};
constinit std::array<u8, kCompBytes> g_comp{};
constinit std::array<u8, kInnerBytes> g_inner{};

platform::IMemory* memory() noexcept {
  const auto& env = game::active_env();
  return env ? env.mem : nullptr;
}

// The 8-aligned pointer stored at addr, or 0.
uptr rd_ptr(platform::IMemory& mem, uptr addr) noexcept {
  const uptr p = game::read_ptr(&mem, addr);
  return (p & 7) ? 0 : p;
}

void hex(StringSink& out, u64 v) noexcept {
  out.cat("0x", Hex{v, 0, false});
}

bool run_actor(std::string_view args, StringSink& out) noexcept {
  const std::string_view name = next_token(args);
  const usize n = name.empty() ? 0 : game::actors_named(name, g_named);
  for (usize i = 0; i < n; ++i) {
    out.cat("actor: ", name, ' ');
    hex(out, g_named[i]);
    out.cat(" instance ", game::actor_instance_id(g_named[i]).value_or(0), " rails ");
    out.cat(features::guardview_feature().rails_of(g_named[i]), '\n');
  }
  out.cat(n ? "actor: " : "err: actor: ", n, " named ", name, '\n');
  return n > 0;
}

bool run_attention(std::string_view /*args*/, StringSink& out) noexcept {
  platform::IMemory* mem = memory();
  if (!mem)
    return reply_err(out, "attention: no game");
  const uptr link = game::link_actor();
  const uptr comps = link ? rd_ptr(*mem, link + game::off::kActorComponents) : 0;
  const uptr attention = comps ? rd_ptr(*mem, comps + kAttention) : 0;
  const uptr record = attention ? rd_ptr(*mem, attention + kAttentionSlot) : 0;
  const uptr target = record ? rd_ptr(*mem, record + 8) : 0;
  out.cat("attention: link ");
  hex(out, link);
  out.cat(" components ");
  hex(out, comps);
  out.cat(" attention ");
  hex(out, attention);
  out.cat(" slot ");
  hex(out, attention ? attention + kAttentionSlot : 0);
  out.cat(" record ");
  hex(out, record);
  out.cat(" target ");
  hex(out, target);
  out.cat(" main ");
  hex(out, game::active_env().main_base);
  out.push_back('\n');
  return true;
}

// Each of Link's components ([[link+0x270]+k]) read 0x2000 bytes deep and one pointer further,
// for the value, and (for an actor's address) its components, its attention sender and its id.
bool run_findref(std::string_view args, StringSink& out) noexcept {
  platform::IMemory* mem = memory();
  const u64 value = ArgReader(args).hex().value_or(0);
  const uptr link = game::link_actor();
  const uptr components = (mem && link) ? rd_ptr(*mem, link + game::off::kActorComponents) : 0;
  if (!value || !components)
    return reply_err(out, "findref: a hex value, with Link there");
  std::array<u64, 4> values{value, 0, 0, 0};
  static constexpr std::array<std::string_view, 4> kWhat{"actor", "components", "sender", "id"};
  if (!(value & 7) && mem->is_mapped(value + game::off::kActorComponents, 8, platform::MemPerm::Read)) {
    values[1] = rd_ptr(*mem, value + game::off::kActorComponents);
    values[2] = values[1] ? rd_ptr(*mem, values[1] + kAttentionSender) : 0;
    values[3] = game::read_or<u32>(mem, value + kActorId);
  }
  i32 found = 0;
  auto report = [&](usize w, u32 k, u32 o, std::optional<u32> p) noexcept {
    out.cat("findref: ", kWhat[w], p ? " at [[comp+" : " at [comp+");
    hex(out, k);
    out.cat("]+");
    hex(out, o);
    if (p) {
      out.cat("]+");
      hex(out, *p);
    }
    out.push_back('\n');
    ++found;
  };
  for (u32 k = 0; k < kCompScan && found < kMaxFound; k += 8) {
    if (!mem->is_mapped(components + k, 8, platform::MemPerm::Read))
      break;
    const uptr c = rd_ptr(*mem, components + k);
    if (!c || !mem->read_bytes(c, g_comp).has_value())
      continue;
    for (u32 o = 0; o < kCompBytes && found < kMaxFound; o += 4) {
      for (usize w = 0; w < values.size(); ++w) {
        if (!values[w])
          continue;
        const bool hit = w == 3 ? load_le<u32>(g_comp.data() + o) == static_cast<u32>(values[w])
                                : !(o & 7) && o + 8 <= kCompBytes && load_le<u64>(g_comp.data() + o) == values[w];
        if (hit)
          report(w, k, o, std::nullopt);
      }
      if ((o & 7) || o + 8 > kCompBytes)
        continue;
      const u64 v = load_le<u64>(g_comp.data() + o);
      if (!v || (v & 7) || v < 0x1000u || !mem->read_bytes(v, g_inner).has_value())
        continue;
      for (u32 p = 0; p < kInnerBytes && found < kMaxFound; p += 8)
        for (usize w = 0; w < 3; ++w)
          if (values[w] && load_le<u64>(g_inner.data() + p) == values[w])
            report(w, k, o, p);
    }
  }
  out.cat("findref: ", found, " found\n");
  return true;
}

bool run_peek(std::string_view args, StringSink& out) noexcept {
  platform::IMemory* mem = memory();
  ArgReader in(args);
  const auto addr_opt = in.hex();
  const i64 size = in.dec_or(64).value_or(0);
  if (!addr_opt || size < 8 || size > 256)
    return reply_err(out, "peek: a hex address, then how many bytes (up to 256)");
  const uptr addr = *addr_opt & ~static_cast<u64>(7);
  std::array<u8, 256> buf{};
  if (!mem || !addr ||
      !mem->read_bytes(addr, std::span<u8>(buf.data(), static_cast<usize>(size))).has_value()) {
    return reply_err(out, "peek: 0x", Hex{addr, 0, false}, " isn't readable");
  }
  out.cat("peek ");
  hex(out, addr);
  out.cat(' ', size, '\n');
  for (i64 o = 0; o + 8 <= size; o += 16) {
    out.cat("+", Hex{static_cast<u64>(o), 3, false}, ' ');
    out.cat(Hex{load_le<u64>(buf.data() + static_cast<usize>(o)), 16, false});
    if (o + 16 <= size) {
      out.cat(' ', Hex{load_le<u64>(buf.data() + static_cast<usize>(o + 8)), 16, false});
    }
    out.push_back('\n');
  }
  return true;
}

bool run_nohit(std::string_view args, StringSink& out) noexcept {
  platform::IMemory* mem = memory();
  ArgReader in(args);
  const u64 owner = in.hex().value_or(0);
  const auto on = in.dec();
  if (!mem || !owner || !on || *on < 0 || *on > 1 ||
      !mem->is_mapped(owner + kOwnerState, 8, platform::MemPerm::Read) ||
      !game::cct_force_no_hit(game::CctHandles{.body = owner}, *on != 0)) {
    return reply_err(out, "nohit: a body owner (hex), then 0 or 1");
  }
  out.cat("nohit ");
  hex(out, owner);
  out.cat(' ', *on, '\n');
  return true;
}

// An actor's BSA flags (bit 5 guard), which of its animation slots hold a guard event, its facing
// and its life.
bool run_guardbits(std::string_view args, StringSink& out) noexcept {
  platform::IMemory* mem = memory();
  const std::string_view name = next_token(args);
  const usize n = (mem && !name.empty()) ? game::actors_named(name, g_named) : 0;
  for (usize i = 0; i < n; ++i) {
    const uptr actor = g_named[i];
    const uptr comps = rd_ptr(*mem, actor + game::off::kActorComponents);
    const uptr bsa = comps ? rd_ptr(*mem, comps + game::off::kCompActions) : 0;
    const u32 flags = bsa ? game::read_or<u32>(mem, bsa + kBsaFlags) : 0;
    const f32 rot2 = game::read_or<f32>(mem, actor + game::off::kActorRot + 2 * 4);
    const f32 rot8 = game::read_or<f32>(mem, actor + game::off::kActorRot + 8 * 4);
    f32 yaw = std::atan2(rot2, rot8) * 57.29578f;
    if (yaw < 0)
      yaw += 360.0f;
    const uptr as = comps ? rd_ptr(*mem, comps + kCompAs) : 0;
    const uptr a1 = as ? rd_ptr(*mem, as + 0x18) : 0;
    const uptr ctl = a1 ? rd_ptr(*mem, a1 + 0x18) : 0;
    const u32 n_slots = ctl ? game::read_or<u32>(mem, ctl + 0x18) : 0;
    const uptr slots = ctl ? rd_ptr(*mem, ctl + 0x20) : 0;
    u32 holds = 0;
    for (u32 k = 0; slots && k < n_slots && k < 8; ++k) {
      const uptr e = rd_ptr(*mem, slots + k * kAsSlotSize);
      const uptr h = e ? rd_ptr(*mem, e + 0x58) : 0;
      if (h && (game::read_or<u32>(mem, h + 0x40) & kHoldGuard))
        holds |= 1u << k;
    }
    game::ActorInfo a{};
    const bool got = game::actor_read(actor, a);
    out.cat("guardbits ");
    hex(out, actor);
    out.cat(": bsa ");
    hex(out, bsa);
    out.cat(" flags ");
    hex(out, flags);
    out.cat(" guard ");
    out.append_int((flags >> 5) & 1);
    out.cat(", as slots ", n_slots, " guard holds ");
    hex(out, holds);
    out.cat(", facing ", Fixed{yaw, 1}, ", life ", got && a.has_life ? a.hp : -1, " at ");
    out.cat(Fixed{got ? a.pos.x : 0.0f, 2}, ' ', Fixed{got ? a.pos.z : 0.0f, 2}, '\n');
  }
  out.cat("guardbits: ", n, '\n');
  return true;
}

// hudtest <hex target> <hex cmd, 0 for any> <nth bind> | off
bool run_hudtest(std::string_view args, StringSink& out) noexcept {
  ArgReader in(args);
  const std::string_view what = in.word();
  uptr target = 0, cmd = 0;
  i64 bind = 0;
  if (!iequals(what, "off")) {
    const auto t = parse_u64(what, 16);
    const auto c = in.hex_or(0);
    const auto k = in.dec_or(0);
    if (!t || !c || !k || *k < 0)
      return reply_err(out, "hudtest: a hex target, a hex command buffer (0 for any) and the nth bind; or off");
    target = *t;
    cmd = *c;
    bind = *k;
  }
  render::nvn_set_hud_test(target, cmd, static_cast<int>(bind));
  out.cat("hudtest ");
  hex(out, target);
  out.push_back(' ');
  hex(out, cmd);
  out.cat(' ', bind, '\n');
  return true;
}

bool run_rtbinds(std::string_view /*args*/, StringSink& out) noexcept {
  std::array<uptr, 16> cmds{};
  std::array<int, 16> runs{};
  const usize n = render::nvn_hud_binds(cmds, runs);
  for (usize i = 0; i < n; ++i) {
    out.cat("rtbinds: cmd ");
    hex(out, cmds[i]);
    out.cat(": ", runs[i], " binds\n");
  }
  out.cat("rtbinds: ", n, " command buffers\n");
  render::nvn_hud_bind_log(out);
  return true;
}

}  // namespace

std::span<const RemoteVerb> debug_verbs() noexcept {
  static constexpr std::array<RemoteVerb, 8> kVerbs{{
    {"actor", run_actor},
    {"attention", run_attention},
    {"findref", run_findref},
    {"peek", run_peek},
    {"nohit", run_nohit},
    {"guardbits", run_guardbits},
    {"hudtest", run_hudtest},
    {"rtbinds", run_rtbinds},
  }};
  return kVerbs;
}

}  // namespace gz::app::remote
