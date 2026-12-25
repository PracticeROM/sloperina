#include "core/binary.hpp"
#include "game/events.hpp"

#include <algorithm>
#include <array>

#include "core/alloc.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/offsets.hpp"
#include "game/patch_abi.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

constexpr u32 kVtableFirstEntry = 0x10;

alignas(16) std::array<u8, off::kEventReqSize> g_request{};
FixedString<72> g_map_buf{};
FixedString<72> g_spawn_buf{};
FixedString<72> g_spawn_air_buf{};
FixedString<72> g_arrival_buf{};

void set_game_string(u8* field, std::string_view src) noexcept {
  char* dst = *reinterpret_cast<char**>(field);
  const u32 cap = load(field, off::kGameStringCap);
  if (!dst || cap == 0)
    return;
  const usize n = src.size() < cap - 1 ? src.size() : cap - 1;
  if (n > 0)
    memcpy(dst, src.data(), n);
  dst[n] = '\0';
}

bool add_param(std::string_view name, u32 type, const void* value) noexcept {
  u8* const req = g_request.data();
  const u32 count = load(req, off::kEventReqNParams);
  const u32 cap = load(req, off::kEventReqParamsCap);
  u8* arr = reinterpret_cast<u8*>(load(req, off::kEventReqParams));
  if (!arr || count >= cap)
    return false;
  u8* entry = arr + static_cast<usize>(count) * off::kEventParamSize;
  set_game_string(entry + off::kEventParamName.off, name);
  store(entry, off::kEventParamType, type);
  if (type == kEventParamBool)
    *reinterpret_cast<u8*>(entry + off::kEventParamValue.off) = *static_cast<const bool*>(value) ? 1u : 0u;
  else
    *reinterpret_cast<const void**>(entry + off::kEventParamValue.off) = value;
  store(req, off::kEventReqNParams, count + 1);
  return true;
}

constexpr u32 kMgrBusy = 1u << 14;

// What the manager's acceptance (1.1.1 main+0xD7A9D0) refuses on: its flags' bit 0, the running event's
// name other than the request's, or any running event for a request that isn't a sub-event.
void log_refusal(const GameEnv& env, uptr manager) noexcept {
  const u32 flags = env.read_or(manager, off::kEventMgrFlags);
  const uptr name = env.read_or(manager, off::kEventMgrEventName);
  const u32 cap = env.read_or(manager, off::kEventMgrEventNameCap);
  FixedString<64> pending("?");
  if (name && cap) {
    if (const auto text = env.read_cstr<64>(name)) {
      pending.assign(sv_slice(text->view(), 0, cap - 1));
    }
  }
  platform::log_printf("event request refused with manager flags %x, running event \"%s\", event running %d",
                       static_cast<unsigned>(flags), pending.c_str(),
                       env.read_or(manager, off::kEventMgrEvent) != 0 ? 1 : 0);
}

template <typename SetupFn>
bool submit_event_request(std::string_view event_name, SetupFn&& setup) noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  auto mgr = env.singleton(env.build->event_mgr_ptr);
  if (!mgr.has_value())
    return false;

  memset(g_request.data(), 0, g_request.size());
  call_game<void(void*)>(env.main_base, env.build->event_req_ctor, g_request.data());
  ScopeExit destroy_req([&]() noexcept {
    const uptr base_vt = env.main_base + env.build->event_req_sub_vt + kVtableFirstEntry;
    *reinterpret_cast<uptr*>(g_request.data() + off::kEventReqSubB.off) = base_vt;
    call_game<void(void*)>(env.main_base, env.build->event_req_sub_dtor,
                           g_request.data() + off::kEventReqSubB.off);
    *reinterpret_cast<uptr*>(g_request.data() + off::kEventReqSubA.off) = base_vt;
    call_game<void(void*)>(env.main_base, env.build->event_req_sub_dtor,
                           g_request.data() + off::kEventReqSubA.off);
  });
  set_game_string(g_request.data() + off::kEventReqName.off, event_name);

  if (!setup(env))
    return false;

  const bool ok = call_game<bool(void*, void*)>(env.main_base, env.build->event_req_submit,
                                                reinterpret_cast<void*>(mgr->addr()), g_request.data());
  if (!ok)
    log_refusal(env, mgr->addr());
  return ok;
}

constexpr u64 kFlowTimeline = 1ull << 25;
constexpr u64 kFlowStop = 1ull << 11;
constexpr u32 kPlayerSkipReq = 1u << 5;

uptr event_manager(const GameEnv& env) noexcept {
  const auto mgr = env.singleton(env.valid() ? u32{env.build->event_mgr_ptr} : 0u);
  return mgr ? mgr->addr() : 0;
}

// The event manager's active event and its flow array (count validated, current index in range).
struct FlowTable {
  uptr ev = 0;
  uptr flows = 0;
  i32 count = 0;
  u32 cur = 0;

  uptr flow(platform::IMemory& mem, u32 i) const noexcept {
    const auto f = mem.read_ptr(flows + static_cast<usize>(i) * 8u);
    return (f && *f >= 0x1000u) ? *f : 0;
  }
};

// `need_current`: the current index must name one of the flows (the name and the end read it; the
// skip walks every flow and doesn't).
std::optional<FlowTable> read_flow_table(const GameEnv& env, bool need_current = true) noexcept {
  const uptr mgr = event_manager(env);
  if (!mgr)
    return std::nullopt;
  auto& mem = *env.mem;
  const uptr ev = game::read_ptr(&mem, mgr, off::kEventMgrEvent);
  if (ev < 0x1000u)
    return std::nullopt;
  const uptr flows_at = ev + off::kEventFlows;
  auto flows = mem.read_ptr(flows_at);
  auto count = mem.read<i32>(static_cast<uptr>(static_cast<isize>(flows_at) + off::kFlowCount));
  auto cur = game::read_opt(&mem, flows_at, off::kFlowIndex);
  if (!flows || *flows < 0x1000u || !count || *count < 1 || *count > 64 || !cur ||
      (need_current && *cur >= static_cast<u32>(*count))) {
    return std::nullopt;
  }
  return FlowTable{ev, *flows, *count, *cur};
}

// The flow's name, "?" when it has none.
FixedString<64> flow_name(const GameEnv& env, uptr flow) noexcept {
  const uptr name = env.read_ptr(flow, off::kFlowName);
  auto text = name ? env.read_cstr<64>(name).value_or(FixedString<64>{}) : FixedString<64>{};
  if (text.empty())
    text.assign("?");
  return text;
}

// Asks the flow's timeline player to skip, if the flow is playing a timeline; with `log`, a line
// about the flow (flow i of the table's).
EventSkip skip_timeline(const GameEnv& env, uptr flow, const FlowTable& table, u32 i,
                        bool log) noexcept {
  auto& mem = *env.mem;
  auto flags = game::read_opt(&mem, flow, off::kFlowFlags);
  const uptr player = game::read_ptr(&mem, flow, off::kFlowPlayer);
  if (!flags || player < 0x1000u)
    return EventSkip::None;
  const uptr vt = mem.read_ptr(player).value_or(0);
  const uptr fn = vt >= 0x1000u ? mem.read_ptr(vt + off::kFlowPlayerVtSkip).value_or(0) : 0;
  const auto state = game::read_opt(&mem, player, off::kFlowPlayerState);
  auto requests = game::read_opt(&mem, player, off::kFlowPlayerRequests);
  if (fn < 0x1000u || !state || !requests)
    return EventSkip::None;
  const bool timeline = (*flags & kFlowTimeline) != 0;
  if (timeline) {
    reinterpret_cast<void (*)(uptr)>(fn)(player);
    requests = game::read_or(&mem, player, off::kFlowPlayerRequests, *requests);
  }
  if (log)
    platform::log_printf(
        "eventskip: flow %u/%u%s %s: flags %llx, player state %u, requests %x, player vtable main+%lx",
        static_cast<unsigned>(i) + 1, static_cast<unsigned>(table.count),
        i == table.cur ? " (current)" : "", flow_name(env, flow).c_str(),
        static_cast<unsigned long long>(*flags), static_cast<unsigned>(*state),
        static_cast<unsigned>(*requests), static_cast<unsigned long>(vt - env.main_base));
  if (!timeline)
    return EventSkip::NoTimeline;
  return (*requests & kPlayerSkipReq) != 0 ? EventSkip::Timeline : EventSkip::Refused;
}

}  // namespace

bool event_active_or_busy() noexcept {
  const auto& env = active_env();
  const uptr mgr = event_manager(env);
  if (!mgr)
    return false;
  return env.read_ptr(mgr, off::kEventMgrEvent) != 0 ||
         (env.read_or(mgr, off::kEventMgrFlags) & kMgrBusy) != 0;
}

FixedString<64> current_event_flow_name() noexcept {
  const auto& env = active_env();
  const auto table = read_flow_table(env);
  const uptr flow = table ? table->flow(*env.mem, table->cur) : 0;
  if (!flow)
    return {};
  const uptr name = env.read_ptr(flow, off::kFlowName);
  if (!name)
    return {};
  auto text = env.read_cstr<64>(name).value_or(FixedString<64>{});
  if (text.empty())
    text.assign("?");
  return text;
}

EventSkip skip_event_timelines(bool log) noexcept {
  const auto& env = active_env();
  const auto table = read_flow_table(env, false);
  if (!table)
    return EventSkip::None;
  EventSkip best = EventSkip::None;
  for (i32 i = 0; i < table->count; ++i)
    if (const uptr flow = table->flow(*env.mem, static_cast<u32>(i)))
      best = std::max(best, skip_timeline(env, flow, *table, static_cast<u32>(i), log));
  return best;
}

bool end_current_event() noexcept {
  const auto& env = active_env();
  const auto table = read_flow_table(env);
  if (!table)
    return false;
  auto& mem = *env.mem;
  const uptr cur = table->flow(mem, table->cur);
  if (!cur)
    return false;
  const auto flags = game::read_opt(&mem, cur, off::kFlowFlags);
  if (!flags.has_value() || !game::write(&mem, cur, off::kFlowFlags, *flags | kFlowStop))
    return false;
  return game::write(&mem, table->ev, off::kEventEndRequested, 1u);
}

EventSkip skip_current_event() noexcept {
  const EventSkip r = skip_event_timelines(true);
  if (r != EventSkip::NoTimeline)
    return r;
  return end_current_event() ? EventSkip::Ended : EventSkip::None;
}

std::optional<bool> read_event_running() noexcept {
  const auto& env = active_env();
  if (!env)
    return std::nullopt;
  const auto mgr = env.follow_main(env.build->event_mgr_ptr, {0, 0});
  if (!mgr)
    return std::nullopt;
  return env.read_opt(*mgr, off::kEventMgrEvent).transform([](uptr event) { return event != 0; });
}

bool request_banc_change(std::string_view map_name, std::string_view spawn_name,
                         std::string_view arrival_event) noexcept {
  return submit_event_request("Dm_SY_BancChangeGo", [&](const GameEnv&) noexcept {
    g_map_buf.assign(map_name);
    g_spawn_buf.assign(spawn_name);
    g_spawn_air_buf.assign(spawn_name);
    g_spawn_air_buf.cat("_Air");
    g_arrival_buf.assign(arrival_event);
    const bool check_air = false;

    return add_param("NextBanc", kEventParamString, g_map_buf.c_str()) &&
           add_param("NextStartPos", kEventParamString, g_spawn_buf.c_str()) &&
           add_param("NextStartPosAir", kEventParamString, g_spawn_air_buf.c_str()) &&
           add_param("BootEventName", kEventParamString, g_arrival_buf.c_str()) &&
           add_param("IsCheckAir", kEventParamBool, &check_air);
  });
}

bool request_event(std::string_view event_name) noexcept {
  return submit_event_request(event_name, [](const GameEnv&) noexcept { return true; });
}

bool request_event_from(std::string_view event_name, const Mat34& starter_mtx,
                        uptr starter_actor) noexcept {
  const auto& env = active_env();
  if (!env)
    return false;
  return submit_event_request(event_name, [&](const GameEnv& e) noexcept {
    store(g_request.data(), off::kEventReqStarterMtx, starter_mtx);
    if (starter_actor != 0) {
      if (const uptr entry = e.read_ptr(starter_actor, off::kActorHandleEntry)) {
        if (auto id = e.read_opt(entry, off::kHandleEntryId); id.has_value()) {
          u8* link = g_request.data() + off::kEventReqSubA.off;
          store(link, off::kHandleEntry, entry);
          store(link, off::kHandleId, *id);
        }
      }
    }
    return true;
  });
}

}  // namespace gz::game
