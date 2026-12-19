#include "core/binary.hpp"
#include "features/views/interactview.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <string_view>

#include "app/lang.hpp"
#include "app/remote.hpp"
#include "app/remote_args.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "features/debug/placer.hpp"
#include "features/saves/memfile.hpp"
#include "game/actors.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"
#include "render/overlay3d.hpp"
#include "render/overlay_palette.hpp"

#include "game/generated/data.h"

// What A does near an actor comes from its attention clients (data_interact_*): each an action and
// areas that must all hold. A fan "from Link" is in front of him (the actor within its radius and
// angle of his facing, and its height band); seen round the actor that's a disc he stands in. A fan
// "from the actor" is in front of the actor; a box is in the actor's own axes; a sphere is round it.
// "Sized" areas count the actor's model box in. Each client's region is sampled along rays round
// the actor in its own frame: filled for what A does, outlined for what only counts Z-targeting,
// dashed where it breaks walking away (each reach plus its margin).

namespace gz::features {

namespace {

using Part = InteractViewFeature::Part;

constexpr f32 kRange = 20.0f;   // actors further from Link aren't drawn
constexpr int kMaxActors = 24;  // the nearest this many with interactions
constexpr int kNearRead = 96;
constexpr int kScanFrames = 15;
constexpr int kMaxClients = 4;
constexpr int kRays = 40;
constexpr f32 kStep = 0.05f;
constexpr f32 kMaxReach = 12.0f;
constexpr f32 kLift = 0.06f;
constexpr u32 kActorModelBox = 0x3B8;  // min xyz, max xyz in its own axes
constexpr int kDoorSlices = kRays / 2;
constexpr render::BudgetedOverlay::Style kDrawStyle{
    .max_lines = 900, .max_faces = 900, .line_width = 2.4f, .face_alpha = render::palette::kRangeFaceAlpha};

// Link's components +0x578: attention; +0x1A70 the A target's record, +0x1A60 ZL's (pointing back
// at +0x1A70 with none); a record's actor at +8.
constexpr u32 kLinkAttention = 0x578;
constexpr u32 kAttentionDoAction = 0x1A70;
constexpr u32 kAttentionLockOn = 0x1A60;
constexpr u32 kTargetActor = 0x08;
// Attention sender [comps+0x160] +0x3C: a byte per DoActionType, non-zero when switched off.
constexpr u32 kCompSender = 0x160;
constexpr u32 kSenderOff = 0x3C;

enum : u8 { kFan = 0, kCylinderFan = 1, kSphere = 2, kBox = 3 };

constexpr std::array<std::string_view, 29> kDoActions = {
    "None",        "Talk",          "Awake",       "Lift",         "OpenDoor",       "OpenShutter",
    "OpenTreasureBox", "PickUp",    "Take",        "Sleep",        "Check",          "Buy",
    "Ride",        "PullOut",       "Crawl",       "Grab",         "BringAlong",     "UseBeansHole",
    "Catch",       "PutIn",         "OpenForEvent", "Rematch",     "Touch",          "GrabSword",
    "OpenChainLock", "BlueFireTarget", "FatalBlow", "BlueFishTarget", "DiggingHoleTour",
};

// Along ray k (2 pi k / kRays round from the actor's front): where the region starts and ends;
// outer < 0 for none.
struct Region {
  std::array<f32, kRays> inner{};
  std::array<f32, kRays> outer{};
};

struct Model {
  Vec3 lo{};
  Vec3 hi{};
  f32 half = 0.0f;
};

struct Shown {
  uptr actor = 0;
  const interact_actor_t* row = nullptr;
  Model model{};
  Vec3 pos{};
  std::array<f32, 2> front{};
  std::array<f32, 2> side{};
  int n_clients = 0;
  std::array<Region, kMaxClients> regions{};
  std::array<Region, kMaxClients> held{};
  std::array<bool, kMaxClients> in_range{};
  std::array<bool, kMaxClients> off{};
  bool target = false;     // the game's A target now
  bool candidate = false;  // what ZL would take
  bool holds_door = false;
};

// An actor's own switches (the actor browser's options), one a part, off until turned on.
struct Choice {
  uptr actor = 0;
  std::array<bool, InteractViewFeature::kParts> shown{};
};
constexpr usize kMaxChoices = 16;

struct State {
  game::PerActorSet<Choice, kMaxChoices> choices{};
  uptr selected_before = 0;
  std::array<Shown, kMaxActors> shown{};
  std::array<Shown, kMaxActors> was{};
  int n_shown = 0;
  int scan_wait = 0;
  FixedVec<uptr, kMaxActors> found{};
  std::array<game::ActorNear, kNearRead> near{};
};

constinit State g{};

platform::IMemory* mem() noexcept { return game::active_env().mem; }

// The 8-aligned pointer stored at addr, or 0: for a structure it then reads.
uptr read_ptr(uptr addr) noexcept {
  const uptr p = game::read_ptr(mem(), addr);
  return (p & 7u) ? 0 : p;
}

// The pointer stored at addr (an 8-aligned slot) as it is, whatever it points at: 0 when unreadable.
uptr stored_ptr(uptr addr) noexcept { return game::read_ptr(mem(), addr); }

const interact_actor_t* row_of(std::string_view name) noexcept {
  const auto actors = game::data::interact_actors();
  int lo = 0, hi = static_cast<int>(actors.size()) - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    const int c = name.compare(static_cast<std::string_view>(actors[mid].actor));
    if (c == 0)
      return &actors[mid];
    if (c < 0)
      hi = mid - 1;
    else
      lo = mid + 1;
  }
  return nullptr;
}

// By its pack's name, else its own (chests run as TBox_Field_Iron).
const interact_actor_t* row_of_named(uptr actor, std::string_view name) noexcept {
  FixedString<64> pack{};
  if (game::actor_pack_name(actor, pack)) {
    if (const auto* row = row_of(pack.view()))
      return row;
  }
  return name.empty() ? nullptr : row_of(name);
}

const interact_client_t& client_of(const Shown& s, int c) noexcept {
  return game::data::interact_clients_for(*s.row)[c];
}

bool action_off(uptr actor, const char* action) noexcept {
  int type = -1;
  for (usize i = 0; action && i < kDoActions.size() && type < 0; ++i) {
    if (kDoActions[i] == action)
      type = static_cast<int>(i);
  }
  if (type <= 0)
    return false;
  const uptr sender = read_ptr(read_ptr(actor + game::off::kActorComponents) + kCompSender);
  if (!sender)
    return false;
  return mem()->read<u8>(sender + kSenderOff + static_cast<u32>(type)).value_or(0) != 0;
}

uptr attention_actor(u32 slot) noexcept {
  const uptr comps = read_ptr(game::link_actor() + game::off::kActorComponents);
  const uptr attention = comps ? read_ptr(comps + kLinkAttention) : 0;
  const uptr record = attention ? read_ptr(attention + slot) : 0;
  if (!record || record == attention + kAttentionDoAction)
    return 0;
  return read_ptr(record + kTargetActor);
}

// --- regions -------------------------------------------------------------------------------------

// Its model box; one the game wouldn't take (inside out, or not a model's) counts as none.
Model read_model(uptr actor) noexcept {
  Model m{};
  m.half = 0.01f;
  std::array<f32, 6> box{};
  if (!mem() || !mem()->read_bytes(actor + kActorModelBox,
                                   bytes_of(box)))
    return m;
  for (const f32 v : box) {
    if (!(v > -50.0f && v < 50.0f))
      return m;
  }
  if (box[0] > box[3] || box[1] > box[4] || box[2] > box[5])
    return m;
  m.lo = {box[0], box[1], box[2]};
  m.hi = {box[3], box[4], box[5]};
  f32 half = 0.0f;
  for (const f32 v : {m.lo.x, m.hi.x, m.lo.z, m.hi.z})
    half = half > std::abs(v) ? half : std::abs(v);
  m.half = half > 0.0f ? half : 0.01f;
  return m;
}

bool same_model(const Model& a, const Model& b) noexcept {
  return std::abs(a.lo.x - b.lo.x) <= 0.02f && std::abs(a.lo.y - b.lo.y) <= 0.02f &&
         std::abs(a.lo.z - b.lo.z) <= 0.02f && std::abs(a.hi.x - b.hi.x) <= 0.02f &&
         std::abs(a.hi.y - b.hi.y) <= 0.02f && std::abs(a.hi.z - b.hi.z) <= 0.02f;
}

interact_area_t sized_area(const interact_area_t& a, const Model& m) noexcept {
  interact_area_t out = a;
  if (!a.sized)
    return out;
  if (a.shape == kBox) {
    out.lo[0] += m.lo.x, out.lo[1] += m.lo.y, out.lo[2] += m.lo.z;
    out.hi[0] += m.hi.x, out.hi[1] += m.hi.y, out.hi[2] += m.hi.z;
  } else {
    out.radius += m.half;
  }
  return out;
}

// The point (x across, z ahead) in the actor's frame, in one area as the ground sees it.
bool in_area(const interact_area_t& a, f32 x, f32 z, bool held) noexcept {
  const f32 d2 = x * x + z * z, radius = a.radius + (held ? a.margin : 0.0f);
  switch (a.shape) {
    case kBox: {
      const f32 m = held ? a.margin : 0.0f;
      return x >= a.lo[0] - m && x <= a.hi[0] + m && z >= a.lo[2] - m && z <= a.hi[2] + m;
    }
    case kSphere:
      return d2 < radius * radius;
    default:
      if (d2 >= radius * radius)
        return false;
      if (a.from_link || a.angle >= 360.0f)
        return true;
      return std::abs(atan2f(x, z) * kRadToDeg) <= a.angle;
  }
}

bool in_client(const interact_client_t& c, const Model& m, f32 x, f32 z, bool held) noexcept {
  for (const interact_area_t& a : game::data::interact_areas_for(c)) {
    if (!in_area(sized_area(a, m), x, z, held))
      return false;
  }
  return true;
}

f32 reach_of(const interact_client_t& c, const Model& m) noexcept {
  f32 reach = kMaxReach;
  for (const interact_area_t& area : game::data::interact_areas_for(c)) {
    const interact_area_t a = sized_area(area, m);
    f32 r = a.shape == kBox ? 0.0f : a.radius + a.margin;
    if (a.shape == kBox) {
      for (int k = 0; k < 3; k += 2) {
        r = std::max(-a.lo[k] + a.margin, r);
        r = std::max(a.hi[k] + a.margin, r);
      }
      r *= 1.42f;
    }
    reach = std::min(r, reach);
  }
  return reach;
}

void make_region(const interact_client_t& c, const Model& m, Region& r, bool held) noexcept {
  const f32 reach = reach_of(c, m);
  for (int k = 0; k < kRays; ++k) {
    const f32 a = 2.0f * kPi * static_cast<f32>(k) / kRays, sx = sinf(a), cz = cosf(a);
    r.inner[k] = 0.0f;
    r.outer[k] = -1.0f;
    for (f32 d = kStep / 2; d <= reach + kStep; d += kStep) {
      if (in_client(c, m, sx * d, cz * d, held)) {
        if (r.outer[k] < 0.0f)
          r.inner[k] = std::max(d - kStep / 2, 0.0f);
        r.outer[k] = d;
      } else if (r.outer[k] >= 0.0f) {
        break;
      }
    }
  }
}

// held: Link already has its attention, so each reach holds to its margin and a lock-on stops
// checking the angle.
bool link_in_area(const Shown& s, const interact_area_t& a, Vec3 link, f64 fx, f64 fz, bool held,
                  bool lock_on) noexcept {
  const f32 radius = a.radius + (held ? a.margin : 0.0f);
  const f32 dx = s.pos.x - link.x, dy = s.pos.y - link.y, dz = s.pos.z - link.z;
  const f32 x = -(dx * s.side[0] + dz * s.side[1]), z = -(dx * s.front[0] + dz * s.front[1]);
  const f32 across = dist_xz(s.pos, link);
  switch (a.shape) {
    case kBox:
      return in_area(a, x, z, held) && -dy >= a.lo[1] && -dy <= a.hi[1];
    case kSphere:
      return dist_sq(s.pos, link) < radius * radius;
    default:
      if (across >= radius)
        return false;
      if (a.from_link) {
        if (across > 1e-3f && !(held && lock_on)) {
          const f32 c = static_cast<f32>((dx * fx + dz * fz) / across);
          const f32 off = atan2f(static_cast<f32>(dx * fz - dz * fx) / across, c) * kRadToDeg;
          if (std::abs(off) > a.angle)
            return false;
        }
        return a.shape == kCylinderFan || (dy <= a.top && dy >= -a.bottom);
      }
      return in_area(a, x, z, held) && dy <= a.bottom && -dy <= a.top;
  }
}

bool link_in_client(const Shown& s, const interact_client_t& c, Vec3 link, f64 fx, f64 fz,
                    bool held) noexcept {
  for (const interact_area_t& area : game::data::interact_areas_for(c)) {
    const interact_area_t a = sized_area(area, s.model);
    if (!link_in_area(s, a, link, fx, fz, held, c.lock_on != 0))
      return false;
  }
  return true;
}

// --- each frame ----------------------------------------------------------------------------------

const interact_actor_t* row_of_actor(uptr actor) noexcept {
  game::ActorInfo a{};
  return actor && game::actor_read(actor, a) ? row_of_named(actor, a.name.view()) : nullptr;
}

bool own_of(uptr actor, int part) noexcept {
  const Choice* c = g.choices.find(actor);
  return c && c->shown[part];
}

bool shows(uptr actor, int part) noexcept {
  const auto& iv = interactview_feature();
  return own_of(actor, part) || (iv.shown && iv.parts[part]);
}

bool shows_any(uptr actor) noexcept {
  for (int p = 0; p < InteractViewFeature::kParts; ++p)
    if (shows(actor, p))
      return true;
  return false;
}


void add_found(uptr actor) noexcept {
  if (std::ranges::contains(g.found, actor))
    return;
  if (!g.found.full())
    (void)g.found.push_back(actor);
}

// The actors near Link, and near the actor browser's spot while it's on (the one it's on first),
// and those with a choice of their own wherever they are.
void scan() noexcept {
  g.found.clear();
  g.choices.drop_gone();
  const auto& placer = placer_feature();
  const uptr selected = placer.selected();
  if (selected && row_of_actor(selected) && shows_any(selected))
    add_found(selected);
  const std::optional<Vec3> spot = placer.spot();
  for (int pass = 0; pass < 2; ++pass) {
    const usize n = pass == 0 ? game::actors_near(kRange, std::span<game::ActorNear>(g.near))
                    : spot    ? game::actors_near_point(*spot, kRange, std::span<game::ActorNear>(g.near))
                              : 0;
    for (usize i = 0; i < n && !g.found.full(); ++i) {
      const auto& a = g.near[i];
      if (!a.name.empty() && row_of_named(a.ptr, a.name.view()) && shows_any(a.ptr))
        add_found(a.ptr);
    }
  }
  for (const Choice& c : g.choices)
    if (shows_any(c.actor))
      add_found(c.actor);
}

// --- a door's close countdown (FINDINGS 9.38) -----------------------------------------------------
// A SelectorDoorCanClose node keeps a float at node+0x20: CloseWaitFrame (135) while anyone holds
// the door open, counted down once nobody does; the door closes at 0. A door has two: one in its
// own AI (a module made the first time the door opens, then kept) and one in the event Link's
// opening runs (made for that event). Both are found by their class: the vtable at +0, the unit at
// +8 (the unit's +8 its controller, whose +0x1F0 is the door). They're looked for in the door's AI
// controllers' units, and in the heap a slice a frame while a door is watched or being shut. The
// watch shows whichever node is counting, else the event's, else the door's own.

constexpr u32 kDoorNodeTimer = 0x20;
constexpr u32 kDoorNodeRadius = 0x40;    // -> DoorRadius (an input: a pointer)
constexpr usize kDoorScanSlice = 2u << 20;
constexpr int kDoorWalkFrames = 6;
constexpr int kDoorCtrlFrames = 120;
constexpr usize kUnitNodesSpan = 0x4000;
constexpr uptr kDoorScanNear = 64u << 20;
constexpr usize kDoorNodes = 4;
constexpr usize kDoorCtrls = 6;
constexpr int kDoorRebindFrames = 60;

// Opening: the door's attention sender ([[door+0x270]+0x160]) reserved for its OpenDoor action by
// the door's own handle for a moment, as an NPC opens it; then put back as it was.
constexpr u32 kSenderReserved = 0xAC;
constexpr u32 kSenderAction = 0xB0;
constexpr u32 kSenderHandle = 0xB8;
constexpr u32 kSenderSaved = 0xA8;
constexpr u32 kReserveOpenDoor = 0x9AB0000u + 4;
constexpr int kOpenHold = 20;
// Shutting: every count set to 0 and DoorRadius pointed at a 0 of ours, so nobody near holds it.
constexpr int kCloseHold = 90;
constexpr int kCloseLookMax = 240;
constexpr f32 kDoorOpenDeg = 6.0f;
constexpr u32 kBbBoolCount = 0x188;
constexpr u32 kBbBoolNames = 0x190;
constexpr u32 kBbBoolValues = 0x1A0;

struct DoorNode {
  uptr node = 0;
  f32 last = 0.0f;
  int quiet = 1000;  // frames since it changed
  bool own = false;  // the door's own AI's, not an event's
};

struct HeldNode {
  uptr node = 0, radius = 0, door = 0;
};

struct Doors {
  uptr watched = 0, hint = 0;
  u64 watched_id = 0;
  int rebind = 0;
  uptr scan_at = 0, scan_start = 0, heap_lo = 0, heap_hi = 0, region_end = 0;
  bool wrapped = false;
  FixedVec<DoorNode, kDoorNodes> nodes{};
  uptr nodes_door = 0;
  FixedVec<uptr, kDoorCtrls> ctrls{};
  uptr close_door = 0;
  int close_look = 0, close_hold = 0;
  FixedVec<HeldNode, kDoorNodes> held{};
  bool walk_now = false;
  uptr open_door = 0, open_sender = 0;
  int open_hold = 0;
  std::array<u8, 0x28> open_saved{};
  bool was_loading = false;
  int walk_wait = 0, ctrl_wait = 0;
};

constinit Doors dr{};
alignas(8) constinit const f32 g_no_radius = 0.0f;
constinit std::array<u64, kUnitNodesSpan / 8> g_unit_span{};

uptr ptr8(uptr a) noexcept { return game::aligned_ptr(a) ? read_ptr(a) : 0; }

bool mapped_r(uptr p, usize n) noexcept { return mem()->is_mapped(p, n, platform::MemPerm::Read); }

u64 door_vt() noexcept {
  const auto& env = game::active_env();
  return env.main_base + env.build->door_close_node_vtable;
}

bool door_node_of(uptr node, uptr door) noexcept {
  if (!game::aligned_ptr(node) || !mapped_r(node, 0x48) || read_ptr(node) != door_vt())
    return false;
  const uptr ctrl = ptr8(ptr8(node + 8) + 8);
  return ctrl && ptr8(ctrl + 0x1F0) == door;
}

// The controller of the door's AIComponent (actor+0x270 -> +0x48 -> +0x28 -> first entry +0x18).
uptr own_controller(uptr door) noexcept {
  const uptr comps = ptr8(door + 0x270);
  const uptr ai = comps ? ptr8(comps + 0x48) : 0;
  const uptr set = ai ? ptr8(ai + 0x28) : 0;
  const uptr entries = set ? ptr8(set + 8) : 0;
  const uptr entry = entries ? ptr8(entries) : 0;
  return entry ? ptr8(entry + 0x18) : 0;
}

bool is_ctrl_of(uptr p, uptr actor) noexcept { return game::aligned_ptr(p) && ptr8(p + 0x1F0) == actor; }

void add_ctrl(uptr c) noexcept {
  if (std::ranges::contains(dr.ctrls, c))
    return;
  if (!dr.ctrls.full())
    (void)dr.ctrls.push_back(c);
}

// The door's AI controllers: its AIComponent's, and those its components hold, directly or through
// a holder's +0x18 (the event performer's, for Link's walk-through event).
void find_controllers(uptr door) noexcept {
  dr.ctrls.clear();
  if (const uptr own = own_controller(door); is_ctrl_of(own, door))
    add_ctrl(own);
  const uptr comps = ptr8(door + 0x270);
  if (!comps)
    return;
  std::array<uptr, 0x400 / 8> table{};
  if (!mem()->read_bytes(comps, bytes_of(table)))
    return;
  for (const uptr c : table) {
    if (!game::aligned_ptr(c) || !mapped_r(c, 0x100))
      continue;
    if (is_ctrl_of(c, door))
      add_ctrl(c);
    std::array<uptr, 0x100 / 8> inner{};
    if (!mem()->read_bytes(c, bytes_of(inner)))
      continue;
    for (const uptr p : inner) {
      if (!game::aligned_ptr(p) || p == door || p == comps)
        continue;
      if (is_ctrl_of(p, door))
        add_ctrl(p);
      else if (const uptr q = ptr8(p + 0x18); is_ctrl_of(q, door))
        add_ctrl(q);
    }
  }
}

f32 node_count(uptr node) noexcept { return mem()->read<f32>(node + kDoorNodeTimer).value_or(0.0f); }

void add_door_node(uptr node, uptr door) noexcept {
  if (std::ranges::contains(dr.nodes, node, &DoorNode::node))
    return;
  DoorNode& n = dr.nodes.insert_evict_front(DoorNode{});
  n.node = node;
  n.last = node_count(node);
  n.quiet = 1000;
  n.own = ptr8(ptr8(node + 8) + 8) == own_controller(door);
  dr.hint = node;
  platform::log_printf("door close watch: %#lx's node %#lx (%s)", static_cast<unsigned long>(door),
                       static_cast<unsigned long>(node), n.own ? "its own AI" : "an event's");
}

// Its controllers' units' nodes, and the memory just after each unit (a module's nodes are made
// there), looked through for close nodes.
void walk_controllers(uptr door) noexcept {
  const u64 want = door_vt();
  for (const uptr ctrl : dr.ctrls) {
    const u32 count = is_ctrl_of(ctrl, door) ? mem()->read<u32>(ctrl + 0x18).value_or(0) : 0;
    const uptr units = count && count <= 64 ? ptr8(ctrl + 0x20) : 0;
    for (u32 j = 0; units && j < count; ++j) {
      const uptr unit = ptr8(units + 0x18u * j);
      if (!unit || ptr8(unit + 8) != ctrl)
        continue;
      const u32 n = mem()->read<u32>(unit + 0x28).value_or(0);
      if (n > 1024)
        continue;
      const uptr nodes = ptr8(unit + 0x30);
      if (nodes && mapped_r(nodes, static_cast<usize>(n) * 0x18))
        for (u32 k = 0; k < n; ++k)
          if (const uptr node = ptr8(nodes + 0x18u * k); door_node_of(node, door))
            add_door_node(node, door);
      if (!mem()->read_bytes(unit, bytes_of(g_unit_span.data(), kUnitNodesSpan)))
        continue;
      for (usize w = 0; w < g_unit_span.size(); ++w)
        if (g_unit_span[w] == want && door_node_of(unit + w * 8, door))
          add_door_node(unit + w * 8, door);
    }
  }
}

void scan_restart() noexcept {
  const auto heap = platform::heap_region();
  if (!heap) {
    dr.heap_lo = dr.heap_hi = 0;
    return;
  }
  dr.heap_lo = heap->base, dr.heap_hi = heap->end();
  const uptr from = dr.hint > dr.heap_lo + kDoorScanNear ? dr.hint - kDoorScanNear : dr.heap_lo;
  dr.scan_at = dr.scan_start = from < dr.heap_hi ? from & ~static_cast<uptr>(7) : dr.heap_lo;
  dr.region_end = dr.scan_at;
  dr.wrapped = false;
}

// One slice of the heap search; a node found (the search goes on after it next time), or 0.
uptr scan_step(uptr door) noexcept {
  if (dr.heap_hi <= dr.heap_lo)
    scan_restart();
  if (dr.heap_hi <= dr.heap_lo)
    return 0;
  const u64 want = door_vt();
  usize budget = kDoorScanSlice;
  while (budget) {
    if (dr.wrapped && dr.scan_at >= dr.scan_start) {
      scan_restart();
      return 0;
    }
    if (dr.scan_at >= dr.heap_hi) {
      dr.scan_at = dr.region_end = dr.heap_lo;
      dr.wrapped = true;
      continue;
    }
    if (dr.scan_at >= dr.region_end) {
      const auto region = platform::region_at(dr.scan_at);
      if (!region) {
        dr.scan_at = dr.heap_hi;
        continue;
      }
      dr.region_end = region->end();
      if (!region->perm.has(platform::MemPerm::ReadWrite) || region->type == 0) {
        dr.scan_at = dr.region_end;
        continue;
      }
    }
    uptr stop = dr.region_end < dr.heap_hi ? dr.region_end : dr.heap_hi;
    if (dr.wrapped && stop > dr.scan_start && dr.scan_at < dr.scan_start)
      stop = dr.scan_start;
    if (stop - dr.scan_at > budget)
      stop = dr.scan_at + budget;
    budget -= stop - dr.scan_at;
    for (auto* w = reinterpret_cast<const volatile u64*>(dr.scan_at);
         reinterpret_cast<uptr>(w) < stop; ++w)
      if (*w == want && door_node_of(reinterpret_cast<uptr>(w), door)) {
        dr.scan_at = reinterpret_cast<uptr>(w + 1);
        return reinterpret_cast<uptr>(w);
      }
    dr.scan_at = stop;
  }
  return 0;
}

// The node to show: counting lately, else an event's, else the door's own; -1 with none.
int live_node() noexcept {
  int best = -1;
  for (usize i = 0; i < dr.nodes.size(); ++i) {
    const auto& n = dr.nodes[i];
    if (best < 0 || n.quiet < dr.nodes[best].quiet || (n.quiet == dr.nodes[best].quiet && !n.own && dr.nodes[best].own))
      best = static_cast<int>(i);
  }
  return best;
}

// The door's slot in the actor table: an entry whose +0x40 is the actor, its generation at +0x48.
bool door_handle(uptr door, uptr& entry, u32& generation) noexcept {
  std::array<uptr, 0x400 / 8> words{};
  if (!mem()->read_bytes(door, bytes_of(words)))
    return false;
  for (const uptr e : words) {
    if (!game::aligned_ptr(e) || (e >= door && e < door + 0x1000) || !mapped_r(e + 0x40, 0x10))
      continue;
    if (read_ptr(e + 0x40) == door) {
      entry = e;
      generation = mem()->read<u32>(e + 0x48).value_or(0);
      return true;
    }
  }
  return false;
}

// Its AI's blackboard bool IsOpenDoor, for a door with no Root bone: 1, 0, or -1 unknown.
int blackboard_open(uptr door) noexcept {
  const uptr comps = door ? ptr8(door + 0x270) : 0;
  const uptr first = comps ? ptr8(comps) : 0;
  const uptr bb = first ? ptr8(first + 0x10) : 0;
  const u32 n = bb ? mem()->read<u32>(bb + kBbBoolCount).value_or(0) : 0;
  if (!n || n > 256)
    return -1;
  const uptr names = ptr8(bb + kBbBoolNames), values = mem()->read<uptr>(bb + kBbBoolValues).value_or(0);
  if (!names || values < 0x1000u || !mapped_r(names, n * 8u) || !mapped_r(values, n))
    return -1;
  for (u32 i = 0; i < n; ++i) {
    const auto name = game::active_env().read_cstr<16>(stored_ptr(names + 8u * i));
    if (name && name->view() == "IsOpenDoor")
      return mem()->read<u8>(values + i).value_or(0) ? 1 : 0;
  }
  return -1;
}

void open_step() noexcept {
  if (!dr.open_sender || --dr.open_hold > 0)
    return;
  game::ActorInfo a{};
  if (game::actor_read(dr.open_door, a) && game::actor_alive(a))
    (void)mem()->write_bytes(dr.open_sender + kSenderSaved, dr.open_saved);
  platform::log_printf("open door: %#lx: its sender let go", static_cast<unsigned long>(dr.open_door));
  dr.open_sender = 0;
}

void close_release() noexcept {
  for (usize i = 0; i < dr.held.size(); ++i)
    if (door_node_of(dr.held[i].node, dr.held[i].door) &&
        stored_ptr(dr.held[i].node + kDoorNodeRadius) == reinterpret_cast<uptr>(&g_no_radius))
      (void)mem()->write<uptr>(dr.held[i].node + kDoorNodeRadius, dr.held[i].radius);
  dr.held.clear();
}

// Once a frame: opening and shutting, and the search for the nodes of the door watched or shut.
void door_frame() noexcept {
  if (!game::active_env())
    return;
  open_step();
  const bool loading = memfile_feature().loading();
  const bool in_load = loading || dr.was_loading;
  auto& iv = interactview_feature();
  if (!dr.watched && dr.watched_id && !loading) {
    const uptr rebound = game::actor_find_instance(dr.watched_id);
    if (rebound && iv.is_door(rebound)) {
      dr.watched = rebound;
      dr.rebind = 0;
      dr.nodes.clear(), dr.nodes_door = 0, dr.ctrls.clear();
      platform::log_printf("door close watch: rebound %#lx (id %#lx)", static_cast<unsigned long>(rebound),
                           static_cast<unsigned long>(dr.watched_id));
    } else if (--dr.rebind <= 0) {
      dr.watched_id = 0;
      dr.rebind = 0;
    }
  }
  const uptr door = dr.close_door ? dr.close_door : dr.watched;
  if (!door) {
    dr.nodes.clear(), dr.nodes_door = 0;
    dr.was_loading = loading;
    return;
  }
  game::ActorInfo a{};
  if (!game::actor_read(door, a) || !game::actor_alive(a)) {
    dr.held.clear(), dr.nodes.clear(), dr.nodes_door = 0;
    if (door == dr.close_door) {
      dr.close_door = 0;
    } else if (in_load && dr.watched_id) {
      dr.watched = 0;
      dr.rebind = kDoorRebindFrames;
    } else {
      iv.door_watch(0);
    }
    dr.was_loading = loading;
    return;
  }
  dr.was_loading = loading;
  if (dr.nodes_door != door) {
    dr.nodes.clear(), dr.nodes_door = door, dr.ctrls.clear();
    scan_restart();
  }
  usize kept = 0;
  for (usize i = 0; i < dr.nodes.size(); ++i) {
    DoorNode n = dr.nodes[i];
    if (!door_node_of(n.node, door)) {
      platform::log_printf("door close watch: %#lx's node %#lx gone", static_cast<unsigned long>(door),
                           static_cast<unsigned long>(n.node));
      continue;
    }
    const f32 v = node_count(n.node);
    n.quiet = v != n.last ? 0 : n.quiet + 1;
    n.last = v;
    dr.nodes[kept++] = n;
  }
  dr.nodes.truncate(kept);
  const bool shutting = door == dr.close_door;
  if (--dr.ctrl_wait <= 0 || dr.walk_now) {
    find_controllers(door);
    dr.ctrl_wait = kDoorCtrlFrames;
  }
  if (--dr.walk_wait <= 0 || dr.walk_now || shutting) {
    walk_controllers(door);
    dr.walk_wait = kDoorWalkFrames;
  }
  dr.walk_now = false;
  if (const uptr found = scan_step(door))
    add_door_node(found, door);
  if (!shutting)
    return;
  if (!dr.nodes.size()) {
    if (--dr.close_look <= 0) {
      render::post_notice("close door: its count wasn't found (open it first)");
      dr.close_door = 0;
    }
    return;
  }
  if (dr.close_hold == 0)
    render::post_notice("closing the door");
  for (usize i = 0; i < dr.nodes.size(); ++i) {
    const uptr node = dr.nodes[i].node;
    // DoorRadius points at a float (4-aligned will do): kept as it is, and a node whose pointer
    // can't be read isn't held, so its release never writes a 0 there
    const auto radius = to_optional(mem()->read_ptr(node + kDoorNodeRadius));
    if (radius && !std::ranges::contains(dr.held, node, &HeldNode::node) && !dr.held.full()) {
      (void)dr.held.push_back({node, *radius, door});
      (void)mem()->write<uptr>(node + kDoorNodeRadius, reinterpret_cast<uptr>(&g_no_radius));
    }
    (void)mem()->write<f32>(node + kDoorNodeTimer, 0.0f);
  }
  const f32 angle = iv.door_angle(door);
  if (++dr.close_hold >= kCloseHold || (dr.close_hold > 10 && angle >= 0 && angle < 1.0f)) {
    platform::log_printf("close door: %#lx: %d nodes held at 0 for %d frames, turned %.1f deg now",
                         static_cast<unsigned long>(door), static_cast<int>(dr.held.size()), dr.close_hold,
                         static_cast<double>(angle));
    close_release();
    dr.close_door = 0, dr.close_hold = 0;
  }
}

// --- drawing -------------------------------------------------------------------------------------

Vec3 ray_point(const Shown& s, int k, f32 d) noexcept {
  const f32 a = 2.0f * kPi * static_cast<f32>(k) / kRays, x = sinf(a) * d, z = cosf(a) * d;
  return {s.pos.x + s.side[0] * x + s.front[0] * z, s.pos.y + kLift,
          s.pos.z + s.side[1] * x + s.front[1] * z};
}

bool is_talk(const interact_client_t& c) noexcept { return std::string_view(c.action) == "Talk"; }

u32 colour_of(const Shown& s, int c) noexcept {
  namespace pal = render::palette;
  const auto& client = client_of(s, c);
  const bool talk = is_talk(client);
  if (client.lock_on)
    return talk ? pal::kTalkLock : pal::kActLock;
  if (s.target)
    return talk ? pal::kTalkIn : pal::kActIn;
  return talk ? pal::kTalk : pal::kAct;
}

// Where it breaks: the held region's outer edge, dashed.
void held_lines(render::BudgetedOverlay& e, const Shown& s, int c, u32 rgb) noexcept {
  const Region& h = s.held[c];
  const Region& r = s.regions[c];
  for (int k = 0; k < kRays; ++k) {
    const int j = (k + 1) % kRays;
    if (h.outer[k] < 0.0f || h.outer[j] < 0.0f ||
        (h.outer[k] - r.outer[k] < 0.02f && h.outer[j] - r.outer[j] < 0.02f))
      continue;
    const Vec3 a = ray_point(s, k, h.outer[k]), b = ray_point(s, j, h.outer[j]);
    const Vec3 m = (a + b) * 0.5f;
    e.line(a, a + (m - a) * 0.55f, rgb);
    e.line(m, m + (b - m) * 0.55f, rgb);
  }
}

Part part_of(const Shown& s, int c) noexcept {
  return client_of(s, c).lock_on ? InteractViewFeature::kZTarget : InteractViewFeature::kRadius;
}

// A door's half disc on its -X side, from behind it round to its front.
Vec3 door_point(const Shown& s, int k) noexcept { return ray_point(s, kRays / 2 + k, s.row->door_radius); }

// What its panel sweeps shutting: a half disc as wide as the door.
void push_lines(render::BudgetedOverlay& e, const Shown& s) noexcept {
  const f32 w = std::max(std::abs(s.model.hi.x), std::abs(s.model.lo.x));
  if (!(w > 0.2f && w < 4.0f))
    return;
  Vec3 a{};
  for (int k = 0; k <= kDoorSlices; ++k) {
    const Vec3 b = ray_point(s, kRays / 2 + k, w);
    if (k > 0)
      e.line(a, b, render::palette::kGuardCaught);
    a = b;
  }
}

void door_lines(render::BudgetedOverlay& e, const Shown& s) noexcept {
  push_lines(e, s);
  const u32 rgb = s.holds_door ? render::palette::kDoorIn : render::palette::kDoor;
  for (int k = 0; k < kDoorSlices; ++k)
    e.line(door_point(s, k), door_point(s, k + 1), rgb);
  e.line(door_point(s, 0), door_point(s, kDoorSlices), rgb);
}

// A diamond on a stem over what A acts on now (bright) or ZL would take (Z-target colour).
void target_lines(render::BudgetedOverlay& e, const Shown& s) noexcept {
  constexpr f32 kH = 2.2f, kR = 0.3f;
  const u32 rgb = s.target ? render::palette::kTalkIn : render::palette::kTalkLock;
  const Vec3 top{s.pos.x, s.pos.y + kH + 2 * kR, s.pos.z}, bottom{s.pos.x, s.pos.y + kH, s.pos.z};
  const f32 mid = s.pos.y + kH + kR;
  const std::array<Vec3, 4> side = {Vec3{s.pos.x + kR, mid, s.pos.z}, Vec3{s.pos.x, mid, s.pos.z + kR},
                                    Vec3{s.pos.x - kR, mid, s.pos.z}, Vec3{s.pos.x, mid, s.pos.z - kR}};
  for (int k = 0; k < 4; ++k) {
    e.line(top, side[k], rgb);
    e.line(bottom, side[k], rgb);
    e.line(side[k], side[(k + 1) % 4], rgb);
  }
  e.line({s.pos.x, s.pos.y + kLift, s.pos.z}, bottom, rgb);
}

}  // namespace

constinit InteractViewFeature g_interactview{};

void InteractViewFeature::door_watch(uptr door) noexcept {
  if (door == dr.watched && (!door || dr.rebind == 0))
    return;
  dr.watched = door;
  dr.watched_id = 0;
  dr.rebind = 0;
  if (door) {
    dr.watched_id = game::actor_instance_id(door).value_or(0);
    platform::log_printf("door close watch: %#lx (id %#lx)", static_cast<unsigned long>(door),
                         static_cast<unsigned long>(dr.watched_id));
  }
}

uptr InteractViewFeature::door_watched() const noexcept { return dr.watched; }

void InteractViewFeature::door_text(StringSink& out) const noexcept {
  if (!dr.watched) {
    out.cat("-");
    return;
  }
  const int i = dr.nodes_door == dr.watched ? live_node() : -1;
  if (i < 0) {  // none yet: a door that hasn't been opened has none
    out.cat(app::tr("closed"));
    return;
  }
  out.cat(Fixed{node_count(dr.nodes[i].node), 0});
}

std::optional<uptr> InteractViewFeature::door_close_address() const noexcept {
  const int i = dr.watched && dr.nodes_door == dr.watched ? live_node() : -1;
  return i >= 0 ? std::optional<uptr>(dr.nodes[i].node + kDoorNodeTimer) : std::nullopt;
}

bool InteractViewFeature::door_open(uptr door) noexcept {
  if (!is_door(door))
    return false;
  if (dr.open_sender || door_is_open(door) == 1)
    return true;
  const uptr comps = ptr8(door + 0x270);
  const uptr sender = comps ? ptr8(comps + 0x160) : 0;
  uptr entry = 0;
  u32 generation = 0;
  if (!sender || !mem()->is_mapped(sender + kSenderSaved, dr.open_saved.size(), platform::MemPerm::ReadWrite) ||
      !door_handle(door, entry, generation)) {
    render::post_notice("open door: this door can't be opened from here");
    return false;
  }
  if (mem()->read<u8>(sender + kSenderReserved).value_or(0))
    return true;
  if (!mem()->read_bytes(sender + kSenderSaved, dr.open_saved))
    return false;
  (void)mem()->write<uptr>(sender + kSenderHandle + 8, entry);
  (void)mem()->write<u32>(sender + kSenderHandle + 0x10, generation);
  (void)mem()->write<u32>(sender + kSenderAction, kReserveOpenDoor);
  (void)mem()->write<u8>(sender + kSenderReserved, 1);
  dr.open_door = door, dr.open_sender = sender, dr.open_hold = kOpenHold;
  platform::log_printf("open door: %#lx: its sender %#lx reserved by itself (entry %#lx, %u)",
                       static_cast<unsigned long>(door), static_cast<unsigned long>(sender),
                       static_cast<unsigned long>(entry), generation);
  return true;
}

f32 InteractViewFeature::door_angle(uptr door) const noexcept {
  const auto m = door ? game::actor_bone_matrix(door, "Root") : std::nullopt;
  std::array<f32, 9> rot{};
  if (!m || !mem()->read_bytes(door + game::off::kActorRot,
                               bytes_of(rot)))
    return -1.0f;
  const f32 bx = (*m)[0], bz = (*m)[8], ax = rot[0], az = rot[6];
  const f32 bl = fast_sqrtf(bx * bx + bz * bz), al = fast_sqrtf(ax * ax + az * az);
  if (bl < 1e-3f || al < 1e-3f)
    return -1.0f;
  const f32 c = (bx * ax + bz * az) / (bl * al), sn = (bx * az - bz * ax) / (bl * al);
  return std::abs(atan2f(sn, c) * kRadToDeg);
}

int InteractViewFeature::door_is_open(uptr door) const noexcept {
  const f32 angle = door_angle(door);
  if (angle >= 0)
    return angle > kDoorOpenDeg ? 1 : 0;
  return blackboard_open(door);
}

void InteractViewFeature::door_close_now(uptr door) noexcept {
  if (!is_door(door))
    return;
  close_release();
  dr.close_door = door, dr.close_look = kCloseLookMax, dr.close_hold = 0;
  dr.walk_now = true;
  platform::log_printf("close door: %#lx (turned %.1f deg)", static_cast<unsigned long>(door),
                       static_cast<double>(door_angle(door)));
}

void InteractViewFeature::on_frame(bool) noexcept {
  door_frame();
  const auto link = active() ? game::link_drawn_pos() : std::nullopt;
  if (!link || !game::active_env().valid()) {
    g.n_shown = 0;
    g.scan_wait = 0;
    return;
  }
  const uptr selected = placer_feature().selected();
  if (--g.scan_wait <= 0 || selected != g.selected_before) {
    scan();
    g.scan_wait = kScanFrames;
    g.selected_before = selected;
  }
  const auto facing = game::link_facing();
  const f64 fx = facing ? facing->fx : 0.0, fz = facing ? facing->fz : 1.0;
  const uptr target = attention_actor(kAttentionDoAction);
  const uptr candidate = attention_actor(kAttentionLockOn);
  const int n_was = g.n_shown;
  for (int i = 0; i < n_was; ++i)
    g.was[i] = g.shown[i];
  g.n_shown = 0;
  for (usize i = 0; i < g.found.size(); ++i) {
    game::ActorInfo a{};
    if (!game::actor_read(g.found[i], a) || !game::actor_alive(a) || !shows_any(g.found[i]))
      continue;
    const interact_actor_t* row = row_of_named(g.found[i], a.name.view());
    if (!row)
      continue;
    Shown& s = g.shown[g.n_shown];
    const Shown* before = nullptr;
    for (int k = 0; k < n_was; ++k) {
      if (g.was[k].actor == g.found[i] && g.was[k].row == row)
        before = &g.was[k];
    }
    const Model model = read_model(g.found[i]);
    if (before && same_model(before->model, model)) {
      s = *before;
    } else {
      s = before ? *before : Shown{};
      s.actor = g.found[i];
      s.row = row;
      s.model = model;
      s.n_clients = row->n < kMaxClients ? row->n : kMaxClients;
      for (int c = 0; c < s.n_clients; ++c) {
        make_region(client_of(s, c), s.model, s.regions[c], false);
        make_region(client_of(s, c), s.model, s.held[c], true);
      }
    }
    s.pos = a.pos;
    // Rotation rows: column 0 its side (+X), column 2 its front (+Z).
    std::array<f32, 9> rot{};
    (void)game::active_env().mem->read_bytes(
        g.found[i] + game::off::kActorRot, bytes_of(rot));
    f32 zx = rot[2], zz = rot[8], len = fast_sqrtf(zx * zx + zz * zz);
    if (len < 1e-3f)
      zx = 0.0f, zz = 1.0f, len = 1.0f;
    s.front[0] = zx / len, s.front[1] = zz / len;
    f32 xx = rot[0], xz = rot[6], xl = fast_sqrtf(xx * xx + xz * xz);
    if (xl < 1e-3f)
      xx = s.front[1], xz = -s.front[0], xl = 1.0f;
    s.side[0] = xx / xl, s.side[1] = xz / xl;
    if (row->door_radius > 0.0f) {
      const Vec3 d = *link - s.pos;
      s.holds_door = d.x * d.x + d.y * d.y + d.z * d.z < row->door_radius * row->door_radius &&
                     d.x * s.side[0] + d.z * s.side[1] < 0.0f;
    }
    for (int c = 0; c < s.n_clients; ++c) {
      s.off[c] = action_off(g.found[i], client_of(s, c).action);
      s.in_range[c] = link_in_client(s, client_of(s, c), *link, fx, fz, before && before->in_range[c]);
    }
    s.target = g.found[i] == target;
    s.candidate = g.found[i] == candidate;
    if (s.target != (before && before->target))
      platform::log_printf("interaction ranges: %s %#lx %s Link's A target", a.name.c_str(),
                           static_cast<unsigned long>(g.found[i]), s.target ? "is" : "isn't");
    ++g.n_shown;
  }
}

void InteractViewFeature::on_overlay(render::Overlay3D& ov) noexcept {
  ov.set_source(render::OverlaySource::Interact);
  if (g.n_shown == 0)
    return;
  render::BudgetedOverlay e(ov, xray, kDrawStyle);
  const auto on = [](const Shown& s, Part p) noexcept { return shows(s.actor, p); };

  // Fills first (under the lines).
  for (int i = 0; i < g.n_shown; ++i) {
    const Shown& s = g.shown[i];
    if (s.row->door_radius > 0.0f && on(s, kDoor)) {
      const Vec3 centre{s.pos.x, s.pos.y + kLift, s.pos.z};
      const u32 rgb = s.holds_door ? render::palette::kDoorIn : render::palette::kDoor;
      for (int k = 0; k < kDoorSlices; ++k)
        e.tri(centre, door_point(s, k), door_point(s, k + 1), rgb);
    }
    if (!on(s, kRadius))
      continue;
    for (int c = 0; c < s.n_clients; ++c) {
      if (s.off[c] || client_of(s, c).lock_on)
        continue;
      const Region& r = s.regions[c];
      const u32 rgb = colour_of(s, c);
      for (int k = 0; k < kRays; ++k) {
        const int j = (k + 1) % kRays;
        if (r.outer[k] < 0.0f || r.outer[j] < 0.0f)
          continue;
        const Vec3 ik = ray_point(s, k, r.inner[k]), ok = ray_point(s, k, r.outer[k]);
        const Vec3 ij = ray_point(s, j, r.inner[j]), oj = ray_point(s, j, r.outer[j]);
        e.tri(ik, ok, oj, rgb);
        if (r.inner[k] > 0.01f || r.inner[j] > 0.01f)
          e.tri(ik, oj, ij, rgb);
      }
    }
  }

  // The game's own answer first: no budget cuts it.
  for (int i = 0; i < g.n_shown; ++i) {
    if (g.shown[i].target || g.shown[i].candidate)
      target_lines(e, g.shown[i]);
  }
  for (int i = 0; i < g.n_shown; ++i) {
    const Shown& s = g.shown[i];
    if (s.row->door_radius > 0.0f && on(s, kDoor))
      door_lines(e, s);
    for (int c = 0; c < s.n_clients; ++c) {
      if (s.off[c])
        continue;
      const Region& r = s.regions[c];
      const u32 rgb = colour_of(s, c);
      const bool alone = !on(s, kRadius) && !on(s, kZTarget);
      if (on(s, kBreak) && (alone || on(s, part_of(s, c))))
        held_lines(e, s, c, rgb);
      if (!on(s, part_of(s, c)))
        continue;
      for (int k = 0; k < kRays; ++k) {
        const int j = (k + 1) % kRays;
        if (r.outer[k] < 0.0f)
          continue;
        if (r.outer[j] >= 0.0f) {
          e.line(ray_point(s, k, r.outer[k]), ray_point(s, j, r.outer[j]), rgb);
          if (r.inner[k] > 0.1f || r.inner[j] > 0.1f)
            e.line(ray_point(s, k, r.inner[k]), ray_point(s, j, r.inner[j]), rgb);
        }
        if (r.outer[j] < 0.0f || r.outer[(k + kRays - 1) % kRays] < 0.0f)
          e.line(ray_point(s, k, r.inner[k]), ray_point(s, k, r.outer[k]), rgb);
      }
    }
  }
}

bool InteractViewFeature::has(uptr actor) const noexcept { return row_of_actor(actor) != nullptr; }

bool InteractViewFeature::has_part(uptr actor, Part part) const noexcept {
  const interact_actor_t* row = row_of_actor(actor);
  if (!row)
    return false;
  if (part == kDoor)
    return row->door_radius > 0.0f;
  if (part == kBreak)
    return row->n > 0;
  return std::ranges::any_of(game::data::interact_clients_for(*row),
                             [part](const interact_client_t& c) { return c.lock_on == (part == kZTarget); });
}

bool InteractViewFeature::is_door(uptr actor) const noexcept { return has_part(actor, kDoor); }

bool InteractViewFeature::own(uptr actor, Part part) const noexcept { return own_of(actor, part); }

void InteractViewFeature::toggle(uptr actor, Part part) noexcept {
  const bool now = !own(actor, part);
  g.choices.find_or_add(Choice{actor, {}}).shown[part] = now;
  g.scan_wait = 0;
  static constexpr std::array<const char*, kParts> kPartNames = {"radius", "z-target", "target break line",
                                                                 "door"};
  platform::log_printf("interaction ranges: %#lx %s %s", static_cast<unsigned long>(actor), kPartNames[part],
                       now ? "on" : "off");
}

bool InteractViewFeature::active() const noexcept {
  return shown ||
         std::ranges::any_of(g.choices, [](const Choice& c) { return std::ranges::contains(c.shown, true); });
}

void InteractViewFeature::actions(uptr actor, StringSink& out) const noexcept {
  const interact_actor_t* row = row_of_actor(actor);
  const usize start = out.size();
  if (!row)
    return;
  for (const interact_client_t& client : game::data::interact_clients_for(*row)) {
    if (client.lock_on)
      continue;
    FixedString<40> word{};
    for (const char* p = client.action; *p; ++p) {
      if (*p >= 'A' && *p <= 'Z' && p != client.action)
        word.push_back(' ');
      word.push_back(*p >= 'A' && *p <= 'Z' ? static_cast<char>(*p - 'A' + 'a') : *p);
    }
    if (std::string_view(out.view().data() + start, out.size() - start).contains(word.view()))
      continue;
    if (out.size() > start)
      out.cat(", ");
    out.cat(word.view());
  }
}

void InteractViewFeature::part_label(uptr actor, Part part, StringSink& out) const noexcept {
  if (part == kBreak && has_part(actor, kZTarget)) {
    out.cat(app::tr("target break line"));
    return;
  }
  if (part == kDoor) {
    out.cat(app::tr("door open/close radius"));
    return;
  }
  FixedString<64> all{};
  auto sink = all.sink();
  actions(actor, sink);
  std::string_view what = all.view();
  if (const usize comma = what.find(','); comma != std::string_view::npos)
    what = std::string_view(what.data(), comma);
  if (what.empty())
    what = app::tr("interaction");
  const FixedString<40> first(what);
  if (part == kBreak) {
    // none to Z-target: only where its A prompt goes, walking away ("open prompt break line")
    const FixedString<40> word(what == "open treasure box" ? app::tr("open") : what);
    app::trf(out, "%s prompt break line", word.c_str());
  } else if (part == kRadius && what == "open door") {
    app::trf(out, "%s prompt radius", first.c_str());  // its A prompt's reach, not the door's own
  } else if (part == kRadius) {
    app::trf(out, "%s radius", first.c_str());
  } else {
    app::trf(out, "z-target %s", first.c_str());
  }
}

void InteractViewFeature::status_text(StringSink& out) const noexcept {
  if (!shown) {
    out.cat(app::tr("off"));
    return;
  }
  const char* target = nullptr;
  const char* candidate = nullptr;
  for (int i = 0; i < g.n_shown; ++i) {
    if (g.shown[i].target)
      target = g.shown[i].row->actor;
    if (g.shown[i].candidate)
      candidate = g.shown[i].row->actor;
  }
  if (g.n_shown == 0)
    out.cat(app::tr("nothing to talk to near"));
  else if (target)
    app::trf(out, "%d near   A: %s", static_cast<int>(g.n_shown), target);
  else if (candidate)
    app::trf(out, "%d near   ZL: %s", static_cast<int>(g.n_shown), candidate);
  else
    app::trf(out, "%d near", static_cast<int>(g.n_shown));
}

void InteractViewFeature::on_menu(app::MenuBuilder& root) noexcept {
  static constexpr std::array<std::string_view, kParts> kLabels = {
      "talk radius", "z-target talk", "target break line", "door open/close radius"};
  static constexpr std::array<std::string_view, kParts> kHints = {
      "where A works: talk, check, open... (cyan talk, lilac the rest)",
      "the further reach while z-targeting (an outline)",
      "dashed: where each breaks as link walks away",
      "orange: a door stays open while anyone's here; leave it and it closes 135 frames later",
  };
  app::environment_page(
      root, "actors", "where link can talk to or act on what's near",
      [&](app::MenuBuilder& m) {
        m.setting_toggle("interaction ranges", shown)
            .hint("where link can talk to or act on what's near   cyan talk, lilac check / "
                  "open...   bright: in range")
            .log_label("interaction ranges:");
        for (usize p = 0; p < kParts; ++p)
          m.setting_toggle(kLabels[p], parts[p]).hint(kHints[p]).indent(2);
      },
      [this](StringSink& out) noexcept { status_text(out); });
}

void InteractViewFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("interaction_ranges", shown);
  i32 bits = 0;  // a bit per part
  for (usize p = 0; p < kParts; ++p)
    bits |= static_cast<i32>(parts[p]) << p;
  s.visit("interaction_range_parts", bits);
  for (usize p = 0; p < kParts; ++p)
    parts[p] = (bits >> p & 1) != 0;
}

// "doortimer <name>": the door close watch put on the first door of that name (as its actor option
// does, without adding the watch), and what it reads now.
bool InteractViewFeature::remote_doortimer(std::string_view args, StringSink& out) noexcept {
  const std::string_view name = next_token(args);
  std::array<uptr, 8> found{};
  const usize n = name.empty() ? 0 : game::actors_named(name, found);
  if (!n)
    return app::reply_printf(out, false, "doortimer: none named %.*s", app::pf_len(name),
                             name.data());
  door_watch(found[0]);
  FixedString<32> text;
  auto ts = text.sink();
  door_text(ts);
  return app::reply_printf(out, true, "doortimer: %.*s %#lx: %s, open %d (turned %.1f deg)",
                           app::pf_len(name), name.data(), static_cast<unsigned long>(found[0]),
                           text.c_str(), door_is_open(found[0]),
                           static_cast<double>(door_angle(found[0])));
}

bool InteractViewFeature::remote_interactview(std::string_view args, StringSink& out) noexcept {
  (void)app::remote_toggle_flag("interactview", args, shown, out);
  return true;
}

std::span<const app::FeatureVerb> InteractViewFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb(
          "doortimer", &InteractViewFeature::remote_doortimer, "doortimer <name>",
          "Puts the door close watch on the first door of that name (as **close timer watch** "
          "does, without adding the watch to the list) and says what it reads now: the frames "
          "left, or **closed**."),
      app::feature_verb(
          "interactview", &InteractViewFeature::remote_interactview, "interactview [on|off]",
          "The interaction range view on or off; flips it when neither is given.")};
  return kVerbs;
}

}  // namespace gz::features
