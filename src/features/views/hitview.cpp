#include "features/views/hitview.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <span>
#include <string_view>

#include "app/lang.hpp"
#include "app/remote.hpp"
#include "app/remote_args.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/binary.hpp"
#include "features/link/age.hpp"
#include "game/actors.hpp"
#include "game/camera.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "game/phive.hpp"
#include "platform/log.hpp"
#include "render/overlay3d.hpp"
#include "render/overlay_palette.hpp"

// Hitboxes: the game's own physics shapes, read each frame from phive's two Havok worlds (0 the
// solid bodies, 1 the sensors). A body is 0xC0 bytes, 42 to a block, the block pointers at
// [world+0x48], capacity at +0x130. In a body: its transform (three columns of four floats, then
// the position) at +0x00, its bounding box's top corner at +0x60 (FLT_MAX while out of the world),
// its shape at +0x78 and phive's own object for it (the owner) at +0xB8. In the owner: [+0x108]+8
// its actor, +0x120 the layers it hits, [+0x150]+8 its layer (low five bits) and [+0x150]+0xC a
// number shared by all of its actor's bodies.
//
// A shape (hknpConvexShape) keeps its points at +0x38 + [+0x38], [+0x3C] of them, 12 bytes each,
// and its convex radius at +0x68: one point is a sphere, two a capsule, more a convex polytope whose
// faces (u16 first index, u8 count) are at +0x48 + [+0x48] and point indices (u8) at +0x50 + [+0x50].
//
// Only what can touch something now is drawn: a switched-on body and, for a sensor, one with a
// contact collection. Red: an attack whose hit mask has Link's layer. Blue: a target sensor.
// Purple: a target sensor of Link or a fightable actor while it is invincible. White: a solid body
// that collides with Link, and Link's own character controller. Gold: a collectable's sensor.
// Green: the directions a raised shield guards from. Attacks first, then nearest first.

namespace gz::features {

namespace {

constexpr f32 kRange = 25.0f;

constexpr u32 kWorldBodyBlocks = 0x48;
constexpr u32 kWorldBodyCapacity = 0x130;
constexpr u32 kBodySize = 0xC0;
constexpr u32 kBodiesPerBlock = 42;
constexpr u32 kMaxBodies = 20000;

constexpr u32 kBodyPos = 0x30;
constexpr u32 kBodyFlags = 0x50;
constexpr u32 kBodyAabbMax = 0x60;
constexpr u32 kBodyShape = 0x78;
constexpr u32 kBodyOwner = 0xB8;

constexpr u32 kOwnerActor = 0x108;
constexpr u32 kOwnerHitMask = 0x120;
constexpr u32 kOwnerLayer = 0x150;
constexpr u32 kOwnerState = 0x70;
constexpr u64 kStateOff = 0x40;
constexpr u64 kStateNoHit = 0x800;
constexpr u64 kStateRemoved = 1ull << 41;
constexpr u32 kOwnerRequest = 0x60;
constexpr u32 kRequestOn = 0x84;
constexpr u32 kRequestNoHit = 0xF8;
constexpr u32 kRequestFlags = 0x100;
constexpr u64 kRequestPending = 0x4;
constexpr u64 kRequestNoHitPending = 1ull << 19;
constexpr u32 kOwnerContacts = 0x158;
constexpr u32 kLayerMask = 0x1F;
constexpr u32 kLayerNumber = 0xC;

constexpr u32 kShapeSize = 0x08;
constexpr u32 kShapePoints = 0x38;
constexpr u32 kShapeFaces = 0x48;
constexpr u32 kShapeIndices = 0x50;
constexpr u32 kShapeRadius = 0x68;
constexpr u32 kShapeMinSize = 0x80;
constexpr u32 kShapeMaxSize = 0x2000;
constexpr int kMaxPoints = 64;
constexpr u32 kMaxFaces = 255;

constexpr u32 kActorName = 0x20;
constexpr u32 kActorState = 0x2C;
constexpr u32 kActorRot = 0x328;

enum : int {
  kSensorObject = 0,
  kSensorSmallObject = 1,
  kSensorPlayer = 2,
  kSensorTgtHitAll = 6,
  kSensorPlayerAttack = 7,
  kSensorEnemyAttack = 8,
  kSensorNpcAttack = 9,
  kSensorAttackAll = 10,
  kSensorChemicalElement = 12,
};
enum : int { kEntityObject = 0, kEntitySmallObject = 1, kEntityPlayer = 3, kEntityCharacter = 4 };

// Drawing order.
enum Kind : u8 { kAttack, kInvincible, kBumpLink, kBump, kHurt, kPickup, kKinds };

constexpr std::array<u32, kKinds> kKindColour = {
    render::palette::kHitAttack, render::palette::kHitInvincible, render::palette::kHitBump,
    render::palette::kHitBump,   render::palette::kHitHurt,       render::palette::kHitPickup,
};
constexpr std::array<usize, kKinds> kKindPart = {kHitAttack, kHitInvincible, kHitBump,
                                                 kHitBump,   kHitHurt,       kHitPickup};

constexpr usize kMaxFound = 384;
constexpr render::BudgetedOverlay::Style kDrawStyle{
    .max_lines = 1100, .max_faces = 2400, .line_width = 2.4f, .face_alpha = render::palette::kHitFaceAlpha};
constexpr usize kMaxSeen = 64;
constexpr usize kMaxOwn = 16;
constexpr u32 kPartsEvery = 30;  // frames between scans of one actor's parts

constexpr f32 kBlastMinRadius = 2.0f;
constexpr std::array<std::string_view, 14> kExplosive = {
    "Enemy_Amos", "Enemy_Amos_AlwaysRespawn", "Enemy_BabyDodongo", "Enemy_Beamos",
    "Enemy_Beamos_For_High_Place", "Enemy_Dodongo", "Enemy_DungeonBoss_Dodongo_SpawnBabyDodongo",
    "Enemy_MiddleBoss_FlareDancer", "Item_Bomb", "Item_Bombchu", "Npc_Hylia_ImperialSoldier_Bomb",
    "Obj_BombFlower_A_01", "Obj_BombFlower_A_04",
    "Obj_BombFlower_Fruit_For_Break_Obj_DeathMtTrail_BrokenRock_A_01",
};
constexpr std::array<std::string_view, 15> kPickupPrefixes = {
    "Obj_Rupee_",      "Obj_RupeeToken", "Obj_Heart",       "Obj_MagicJar",
    "Obj_ArrowBundle", "Obj_DekuNut",    "Obj_DekuSeed",    "Obj_DekuStick",
    "Obj_ScrubBusinessSeed", "Obj_Fairy", "Animal_Insect", "Animal_Kokiri_Insect",
    "Animal_Fish",     "Animal_Butterfly", "Insect_",
};
constexpr std::array<std::string_view, 2> kPickupNames = {"Obj_Bomb", "Obj_Bombchu"};

constexpr int kSegments = 10;
constexpr int kMeshSegs = 12;
constexpr int kMeshLats = 4;

constexpr f32 kGuardLinkDeg = 110.0f;
constexpr f32 kGuardEnemyDeg = 50.0f;
constexpr f32 kGuardRadius = 1.3f;
constexpr f32 kGuardHeightAdult = 0.95f;
constexpr f32 kGuardHeightChild = 0.6f;
constexpr f32 kGuardHeightEnemy = 1.0f;
constexpr int kGuardRings = 5;
constexpr int kGuardAround = 16;
constexpr u32 kGuardHold = 0x10;
constexpr u32 kAsSlotSize = 0x48;
constexpr u32 kAsMaxSlots = 16;
constexpr usize kGuardMaxActors = 64;

struct Found {
  uptr body = 0;
  uptr shape = 0;
  std::array<f32, 16> m{};
  f32 distance = 0.0f;
  u8 kind = 0;
};

struct Seen {
  uptr actor = 0;
  bool invincible = false;
  bool fightable = false;
};

struct Cam {
  Vec3 pos{};
  Vec3 right{};
  Vec3 up{};
};

// Actors whose hitboxes are shown whatever the menu says (the actor browser's options), a bit a part.
struct Own {
  uptr actor = 0;
  u8 parts = 0;
};

struct State {
  game::PerActorSet<Own, kMaxOwn> own{};
  int forget_wait = 0;
  u32 frame_no = 0;
  uptr parts_actor = 0;
  u8 parts = 0;
  u32 parts_scanned = 0;
  FixedVec<Found, kMaxFound> found{};
  std::array<int, kKinds> counts{};
  FixedVec<Seen, kMaxSeen> seen{};
  u32 link_number = 0;
  bool ready = false;  // this frame's bodies are found (Link and the camera read)
  Vec3 link_pos{};
  int report_wait = 0;
  render::BudgetedOverlay out{};
  bool no_outline = false;
  bool camera_inside = false;
  Cam cam{};
  std::array<u8, kBodiesPerBlock * kBodySize> block{};
  std::array<u8, kShapeMaxSize> shape{};
};

constinit State g{};

// The pointer at p + off, when p is a heap pointer.
uptr rd_ptr(const game::GameEnv& env, uptr p, u32 off) noexcept {
  return game::plausible_heap_ptr(p) ? env.read_ptr(p + off) : 0;
}

bool unit(Vec3& v) noexcept {
  const f32 l = v.length();
  if (!(l > 1e-6f))
    return false;
  v *= 1.0f / l;
  return true;
}

// The actor's name, up to 64 characters; empty when unreadable.
std::string_view actor_name(const game::GameEnv& env, uptr actor, std::array<char, 72>& buf) noexcept {
  const uptr name = rd_ptr(env, actor, kActorName);
  if (!name)
    return {};
  usize len = 0;
  for (usize chunk = 0; chunk < 64; chunk += 8) {
    if (!env.mem->read_bytes(name + chunk, bytes_of(buf.data() + chunk, 8)).has_value())
      break;
    usize k = chunk;
    while (k < chunk + 8 && buf[k])
      ++k;
    len = k;
    if (k < chunk + 8)
      break;
  }
  return {buf.data(), len};
}

bool is_explosive(const game::GameEnv& env, uptr actor) noexcept {
  std::array<char, 72> buf{};
  const std::string_view n = actor ? actor_name(env, actor, buf) : std::string_view{};
  return std::ranges::contains(kExplosive, n);
}

bool is_pickup(const game::GameEnv& env, uptr actor) noexcept {
  std::array<char, 72> buf{};
  const std::string_view n = actor ? actor_name(env, actor, buf) : std::string_view{};
  if (n.empty())
    return false;
  for (const auto p : kPickupPrefixes)
    if (n.starts_with(p))
      return true;
  for (const auto p : kPickupNames)
    if (n == p)
      return true;
  return false;
}

// Out (state 4 or 5); no actor (scenery) counts as out.
bool running(const game::GameEnv& env, uptr actor) noexcept {
  if (!actor)
    return true;
  const u32 state = env.read_or<u32>(actor + kActorState);
  return state >= game::kActorStateRunning && state <= game::kActorStateRunningLast;
}

// Whether the body is on as the game reads it; a change queued for the physics' next step counts.
bool switched_on(const game::GameEnv& env, uptr owner) noexcept {
  const auto state = env.read_opt<u64>(owner + kOwnerState);
  if (!state || (*state & kStateRemoved))
    return false;
  const uptr request = rd_ptr(env, owner, kOwnerRequest);
  const u64 flags = request ? env.read_or<u64>(request + kRequestFlags) : 0;
  const bool no_hit = (flags & kRequestNoHitPending)
                          ? (env.read_or<u8>(request + kRequestNoHit) & 1) != 0
                          : (*state & kStateNoHit) != 0;
  if (no_hit)
    return false;
  if (flags & kRequestPending)
    return env.read_or<u32>(request + kRequestOn) != 0;
  return !(*state & kStateOff);
}

// This frame's answer for an actor: invincible now, and Link or an actor that can be fought.
void combat_of(uptr actor, uptr link, bool& invincible, bool& fightable) noexcept {
  if (const Seen* s = g.seen.find([actor](const Seen& e) { return e.actor == actor; })) {
    invincible = s->invincible;
    fightable = s->fightable;
    return;
  }
  bool killable = false;
  game::actor_combat(actor, invincible, killable);
  fightable = actor == link || killable;
  if (!g.seen.full())
    (void)g.seen.push_back(Seen{actor, invincible, fightable});
}

u8 own_parts(uptr actor) noexcept {
  const Own* o = g.own.find(actor);
  return o ? o->parts : 0;
}

int classify(const game::GameEnv& env, const HitViewFeature& f, int world, uptr owner, uptr link,
             uptr shape) noexcept {
  const uptr layer_obj = rd_ptr(env, owner, kOwnerLayer);
  const auto layer_bits = layer_obj ? env.read_opt<u64>(layer_obj + 8) : std::nullopt;
  const auto mask_r = env.read_opt<u64>(owner + kOwnerHitMask);
  if (!layer_bits || !mask_r)
    return -1;
  const int layer = static_cast<int>(*layer_bits & kLayerMask);
  const u32 number = env.read_or<u32>(layer_obj + kLayerNumber);
  const u64 mask = *mask_r;
  const uptr actor_link = rd_ptr(env, owner, kOwnerActor);
  const uptr actor = actor_link ? rd_ptr(env, actor_link, 8) : 0;
  if (actor && actor == link)
    g.link_number = number;
  const bool links = (actor && actor == link) || (g.link_number && number == g.link_number) ||
                     (world == 1 && layer == kSensorPlayerAttack);

  const bool shown = f.shown && (!f.link_only || links);
  const u8 ticked = static_cast<u8>(own_parts(actor) | (links ? own_parts(link) : 0));
  std::array<bool, kHitParts> on{};
  bool any = false;
  for (usize p = 0; p < kHitParts; ++p) {
    on[p] = (shown && f.style[p] != kHitOff) || ((ticked >> p) & 1u);
    any = any || on[p];
  }
  if (!any || !switched_on(env, owner))
    return -1;
  if (world == 1 && !rd_ptr(env, owner, kOwnerContacts) && layer != kSensorPlayerAttack)
    return -1;

  const bool target = layer >= kSensorPlayer && layer <= kSensorTgtHitAll;
  if (world == 1 && !links && (layer <= kSensorSmallObject || target) && is_pickup(env, actor))
    return on[kHitPickup] && running(env, actor) ? kPickup : -1;

  if (world == 1) {
    if (layer == kSensorPlayerAttack)
      return on[kHitAttack] && mask && running(env, actor) ? kAttack : -1;
    if (layer == kSensorChemicalElement) {
      const f32 r = game::plausible_heap_ptr(shape) ? env.read_or<f32>(shape + kShapeRadius) : 0.0f;
      return on[kHitAttack] && r >= kBlastMinRadius && is_explosive(env, actor) ? kAttack : -1;
    }
    if (layer == kSensorEnemyAttack || layer == kSensorNpcAttack || layer == kSensorAttackAll)
      return on[kHitAttack] && (mask & (1ull << kSensorPlayer)) && !links && running(env, actor)
                 ? kAttack
                 : -1;
    if (!target || (!actor && !links) || !running(env, actor))
      return -1;
    if (!on[kHitInvincible] && !on[kHitHurt])
      return -1;
    bool invincible = false, fightable = false;
    combat_of(links ? link : actor, link, invincible, fightable);
    if (fightable && invincible)
      return on[kHitInvincible] ? kInvincible : -1;
    return on[kHitHurt] ? kHurt : -1;
  }

  if (!on[kHitBump] || !running(env, actor))
    return -1;
  const bool controller = rd_ptr(env, owner, 0) == env.main_base + env.build->vt_cct_body;
  if (links)
    return controller && layer == kEntityPlayer ? kBumpLink : -1;
  if (layer == kEntityCharacter && (mask & (1ull << kEntityPlayer)))
    return kBump;
  if ((layer == kEntityObject || layer == kEntitySmallObject) && actor &&
      (mask & (1ull << kEntityPlayer)))
    return kBump;
  return -1;
}

// What a body of the actor's would be drawn as were it on: as classify, but whether it's switched
// on (or the actor running) left aside; bodies taken out of the world for good don't count.
u8 part_of_body(const game::GameEnv& env, int world, uptr owner, uptr actor, bool links, uptr shape) noexcept {
  const uptr layer_obj = rd_ptr(env, owner, kOwnerLayer);
  const auto layer_bits = layer_obj ? env.read_opt<u64>(layer_obj + 8) : std::nullopt;
  const auto state = env.read_opt<u64>(owner + kOwnerState);
  if (!layer_bits || !state || (*state & kStateRemoved))
    return 0;
  const int layer = static_cast<int>(*layer_bits & kLayerMask);
  const u64 mask = env.read_or<u64>(owner + kOwnerHitMask);
  if (world == 1) {
    if (layer != kSensorPlayerAttack && !rd_ptr(env, owner, kOwnerContacts))
      return 0;
    const bool target = layer >= kSensorPlayer && layer <= kSensorTgtHitAll;
    if (!links && (layer <= kSensorSmallObject || target) && is_pickup(env, actor))
      return 1u << kHitPickup;
    if (layer == kSensorPlayerAttack)
      return links ? 1u << kHitAttack : 0;
    if (layer == kSensorChemicalElement) {
      const f32 r = game::plausible_heap_ptr(shape) ? env.read_or<f32>(shape + kShapeRadius) : 0.0f;
      return r >= kBlastMinRadius && is_explosive(env, actor) ? 1u << kHitAttack : 0;
    }
    if (layer == kSensorEnemyAttack || layer == kSensorNpcAttack || layer == kSensorAttackAll)
      return !links && (mask & (1ull << kSensorPlayer)) ? 1u << kHitAttack : 0;
    return target ? 1u << kHitHurt : 0;
  }
  const bool controller = rd_ptr(env, owner, 0) == env.main_base + env.build->vt_cct_body;
  if (links)
    return controller && layer == kEntityPlayer ? 1u << kHitBump : 0;
  if ((layer == kEntityCharacter || layer == kEntityObject || layer == kEntitySmallObject) &&
      (mask & (1ull << kEntityPlayer)))
    return 1u << kHitBump;
  return 0;
}

void consider(const game::GameEnv& env, const HitViewFeature& f, int world, uptr body,
              const u8* b, Vec3 link_pos, uptr link) noexcept {
  if (!load_le<Vec3>(b + kBodyAabbMax).bounded(game::kPlausibleCoord))
    return;
  const uptr owner = load_le<uptr>(b + kBodyOwner);
  const uptr shape = load_le<uptr>(b + kBodyShape);
  if (!game::plausible_heap_ptr(owner) || !game::plausible_heap_ptr(shape))
    return;
  const Vec3 p = load_le<Vec3>(b + kBodyPos);
  if (!p.bounded(game::kPlausibleCoord))
    return;
  const f32 to_link = dist(p, link_pos), to_cam = dist(p, g.cam.pos);
  const f32 distance = std::min(to_cam, to_link);
  if (distance > kRange)
    return;
  const int kind = classify(env, f, world, owner, link, shape);
  if (kind < 0)
    return;
  g.counts[static_cast<usize>(kind)]++;

  usize slot = g.found.size();
  if (!g.found.full()) {
    (void)g.found.push_back(Found{});
  } else {
    // Full: in place of the furthest of a later kind, or of its own.
    bool have = false;
    for (usize i = 0; i < g.found.size(); ++i) {
      const Found& o = g.found[i];
      if (o.kind < kind || (o.kind == kind && o.distance <= distance))
        continue;
      if (!have || o.kind > g.found[slot].kind ||
          (o.kind == g.found[slot].kind && o.distance > g.found[slot].distance)) {
        slot = i;
        have = true;
      }
    }
    if (!have)
      return;
  }
  Found& out = g.found[slot];
  out.body = body;
  out.shape = shape;
  std::memcpy(out.m.data(), b, sizeof(out.m));
  out.distance = distance;
  out.kind = static_cast<u8>(kind);
}

void walk(const game::GameEnv& env, const HitViewFeature& f, Vec3 link_pos, uptr link) noexcept {
  for (int w = 0; w < 2; ++w) {
    const uptr world = game::phive_world_ptr(static_cast<u32>(w));
    if (!world)
      continue;
    const u32 capacity = env.read_or<u32>(world + kWorldBodyCapacity);
    if (!capacity || capacity > kMaxBodies)
      continue;
    const uptr blocks = rd_ptr(env, world, kWorldBodyBlocks);
    if (!blocks)
      continue;
    const u32 n_blocks = (capacity + kBodiesPerBlock - 1) / kBodiesPerBlock;
    for (u32 bi = 0; bi < n_blocks; ++bi) {
      const uptr block = env.read_ptr(blocks + bi * 8u);
      if (!game::plausible_heap_ptr(block) || !env.mem->read_bytes(block, g.block).has_value())
        continue;
      for (u32 i = 0; i < kBodiesPerBlock && bi * kBodiesPerBlock + i < capacity; ++i)
        consider(env, f, w, block + i * kBodySize, g.block.data() + i * kBodySize, link_pos, link);
    }
  }
}

// --- drawing ---

void line(Vec3 a, Vec3 b, u32 colour) noexcept {
  if (!g.no_outline)
    g.out.line(a, b, colour);
}

void triangle(Vec3 a, Vec3 b, Vec3 c, u32 colour) noexcept { g.out.tri(a, b, c, colour); }

Vec3 circle_at(Vec3 c, Vec3 u, Vec3 v, f32 r, f32 angle) noexcept {
  return c + u * (std::cos(angle) * r) + v * (std::sin(angle) * r);
}

// An arc round c in the plane of unit u, v, from a0 to a1 (radians); filled as a fan from c.
void arc(Vec3 c, Vec3 u, Vec3 v, f32 r, f32 a0, f32 a1, int segments, u32 colour, bool fill) noexcept {
  Vec3 prev = circle_at(c, u, v, r, a0);
  for (int s = 1; s <= segments; ++s) {
    const Vec3 next =
        circle_at(c, u, v, r, a0 + (a1 - a0) * static_cast<f32>(s) / static_cast<f32>(segments));
    line(prev, next, colour);
    if (fill)
      triangle(c, prev, next, colour);
    prev = next;
  }
}

// Two unit vectors square to unit d.
void square_to(Vec3 d, Vec3& p, Vec3& q) noexcept {
  Vec3 any{0.0f, 1.0f, 0.0f};
  if (d.y > 0.9f || d.y < -0.9f)
    any = {1.0f, 0.0f, 0.0f};
  p = d.cross(any);
  unit(p);
  q = d.cross(p);
}

// A triangle of a filled shape, drawn when its outer side faces the camera (its inner side when the
// camera is inside the shape); `inside` is a point inside the shape.
void face_out(Vec3 a, Vec3 b, Vec3 c, Vec3 inside, u32 colour) noexcept {
  Vec3 n = (b - a).cross(c - a);
  if (!(n.len_sq() > 1e-12f))
    return;
  const Vec3 mid = (a + b + c) * (1.0f / 3.0f);
  if (n.dot(mid - inside) < 0)
    n = -n;
  if ((n.dot(mid - g.cam.pos) < 0) != g.camera_inside)
    triangle(a, b, c, colour);
}

// A capsule (a sphere when a is b) as a filled mesh: two half spheres and the tube between.
void capsule_mesh(Vec3 a, Vec3 b, f32 r, u32 colour) noexcept {
  Vec3 d = b - a;
  if (!unit(d))
    d = {0.0f, 1.0f, 0.0f};
  Vec3 p{}, q{};
  square_to(d, p, q);
  std::array<std::array<Vec3, kMeshSegs>, 2 * kMeshLats + 2> ring{};
  int n_rings = 0;
  for (int half = 0; half < 2; ++half)
    for (int l = 0; l <= kMeshLats; ++l) {
      const f32 phi = half ? (kPi / 2) * static_cast<f32>(l) / kMeshLats
                           : -(kPi / 2) * static_cast<f32>(kMeshLats - l) / kMeshLats;
      const Vec3 c = half ? b : a;
      const f32 cr = std::cos(phi) * r, sr = std::sin(phi) * r;
      for (int k = 0; k < kMeshSegs; ++k) {
        const f32 t = 2 * kPi * static_cast<f32>(k) / kMeshSegs;
        ring[static_cast<usize>(n_rings)][static_cast<usize>(k)] =
            c + (p * std::cos(t) + q * std::sin(t)) * cr + d * sr;
      }
      ++n_rings;
    }
  const Vec3 inside = (a + b) * 0.5f;
  {
    const Vec3 ab = b - a, ac = g.cam.pos - a;
    const f32 len2 = ab.len_sq();
    f32 t = len2 > 0 ? ac.dot(ab) / len2 : 0;
    t = std::clamp(t, 0.0f, 1.0f);
    const Vec3 off = ac - ab * t;
    g.camera_inside = off.len_sq() < r * r;
  }
  for (int i = 0; i + 1 < n_rings; ++i)
    for (int k = 0; k < kMeshSegs; ++k) {
      const int k1 = (k + 1) % kMeshSegs;
      const Vec3 in = i < kMeshLats ? a : i > kMeshLats ? b : inside;
      const auto& r0 = ring[static_cast<usize>(i)];
      const auto& r1 = ring[static_cast<usize>(i + 1)];
      face_out(r0[static_cast<usize>(k)], r0[static_cast<usize>(k1)], r1[static_cast<usize>(k1)], in, colour);
      face_out(r0[static_cast<usize>(k)], r1[static_cast<usize>(k1)], r1[static_cast<usize>(k)], in, colour);
    }
  g.camera_inside = false;
}

void sphere(Vec3 c, f32 r, u32 colour) noexcept {
  arc(c, g.cam.right, g.cam.up, r, 0, 2 * kPi, kSegments, colour, false);
  arc(c, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, r, 0, 2 * kPi, kSegments, colour, false);
}

void capsule(Vec3 a, Vec3 b, f32 r, u32 colour) noexcept {
  Vec3 d = b - a;
  if (!unit(d)) {
    sphere(a, r, colour);
    return;
  }
  Vec3 p{}, q{};
  square_to(d, p, q);
  arc(a, p, q, r, 0, 2 * kPi, kSegments, colour, false);
  arc(b, p, q, r, 0, 2 * kPi, kSegments, colour, false);
  const Vec3 mid = (a + b) * 0.5f;
  Vec3 s = d.cross(mid - g.cam.pos);
  if (!unit(s))
    s = p;
  for (int side = -1; side <= 1; side += 2)
    line(a + s * (r * static_cast<f32>(side)), b + s * (r * static_cast<f32>(side)), colour);
  arc(b, s, d, r, 0, kPi, kSegments / 2, colour, false);
  arc(a, s, -d, r, 0, kPi, kSegments / 2, colour, false);
}

Vec3 to_world(const std::array<f32, 16>& m, Vec3 l) noexcept {
  return {m[0] * l.x + m[4] * l.y + m[8] * l.z + m[12],
          m[1] * l.x + m[5] * l.y + m[9] * l.z + m[13],
          m[2] * l.x + m[6] * l.y + m[10] * l.z + m[14]};
}

// A shape's (offset, count) pair at `field`: where its array starts in the shape and how many, if
// it lies inside the shape.
bool rel_array(std::span<const u8> shape, u32 field, u32 item, u32& start, u32& count) noexcept {
  const u32 offset = load_le<u32>(&shape[field]), n = load_le<u32>(&shape[field + 4]);
  if (!n || static_cast<u64>(field) + offset + static_cast<u64>(n) * item > shape.size())
    return false;
  start = field + offset;
  count = n;
  return true;
}

void polytope(const Found& f, std::span<const u8> shape, std::span<const Vec3> local, f32 r,
              u32 colour, bool fill) noexcept {
  const int n = static_cast<int>(local.size());
  std::array<Vec3, kMaxPoints> world{};
  Vec3 centre{};
  for (const Vec3& l : local)
    centre += l * (1.0f / static_cast<f32>(n));
  for (int i = 0; i < n; ++i) {
    Vec3 grown = local[static_cast<usize>(i)];
    Vec3 out = grown - centre;
    if (r > 0 && unit(out))
      grown += out * r;
    world[static_cast<usize>(i)] = to_world(f.m, grown);
  }
  const Vec3 middle = to_world(f.m, centre);

  u32 face_at = 0, index_at = 0, n_faces = 0, n_indices = 0;
  bool ok = rel_array(shape, kShapeFaces, 4, face_at, n_faces) &&
            rel_array(shape, kShapeIndices, 1, index_at, n_indices) && n_faces <= kMaxFaces;
  for (u32 fi = 0; ok && fi < n_faces; ++fi) {
    const u32 first = load_le<u16>(&shape[face_at + fi * 4]), count = shape[face_at + fi * 4 + 2];
    if (count < 3 || first + count > n_indices)
      ok = false;
    for (u32 j = 0; ok && j < count; ++j)
      if (shape[index_at + first + j] >= n)
        ok = false;
  }

  if (!ok) {
    // The points' box in the shape's own axes.
    Vec3 lo = local[0], hi = local[0];
    for (const Vec3& l : local) {
      lo = {std::min(lo.x, l.x), std::min(lo.y, l.y), std::min(lo.z, l.z)};
      hi = {std::max(hi.x, l.x), std::max(hi.y, l.y), std::max(hi.z, l.z)};
    }
    std::array<Vec3, 8> c{};
    for (int i = 0; i < 8; ++i)
      c[static_cast<usize>(i)] = to_world(f.m, {(i & 1) ? hi.x + r : lo.x - r,
                                                (i & 2) ? hi.y + r : lo.y - r,
                                                (i & 4) ? hi.z + r : lo.z - r});
    for (int i = 0; i < 8; ++i)
      for (int bit = 1; bit < 8; bit <<= 1)
        if (!(i & bit))
          line(c[static_cast<usize>(i)], c[static_cast<usize>(i | bit)], colour);
    if (fill)
      for (int axis = 1; axis < 8; axis <<= 1) {
        const int u = axis == 1 ? 2 : 1, v = axis == 4 ? 2 : 4;
        for (int side = 0; side < 2; ++side) {
          const int o = side ? axis : 0;
          face_out(c[static_cast<usize>(o)], c[static_cast<usize>(o | u)],
                   c[static_cast<usize>(o | u | v)], middle, colour);
          face_out(c[static_cast<usize>(o)], c[static_cast<usize>(o | u | v)],
                   c[static_cast<usize>(o | v)], middle, colour);
        }
      }
    return;
  }

  for (u32 fi = 0; fi < n_faces; ++fi) {
    const u32 first = load_le<u16>(&shape[face_at + fi * 4]), count = shape[face_at + fi * 4 + 2];
    const auto idx = shape.subspan(index_at + first, count);
    for (u32 j = 0; j < count; ++j) {
      const u8 i0 = idx[j], i1 = idx[(j + 1) % count];
      if (i0 < i1)
        line(world[i0], world[i1], colour);
      if (fill && j >= 1 && j + 1 < count)
        face_out(world[idx[0]], world[i0], world[i1], middle, colour);
    }
  }
}

void draw(const game::GameEnv& env, const HitViewFeature& hv, const Found& f) noexcept {
  const u32 size = env.read_or<u32>(f.shape + kShapeSize);
  if (size < kShapeMinSize || size > kShapeMaxSize ||
      !env.mem->read_bytes(f.shape, {g.shape.data(), size}).has_value())
    return;
  const std::span<const u8> shape{g.shape.data(), size};
  u32 points = 0, n = 0;
  if (!rel_array(shape, kShapePoints, 12, points, n) || n > kMaxPoints)
    return;
  const f32 r = load_le<f32>(&shape[kShapeRadius]);
  if (!(r >= 0 && r <= 20))
    return;
  std::array<Vec3, kMaxPoints> local{};
  for (u32 i = 0; i < n; ++i) {
    const Vec3 l = load_le<Vec3>(&shape[points + i * 12]);
    for (const f32 v : {l.x, l.y, l.z})
      if (!(v >= -50 && v <= 50))
        return;
    local[i] = l;
  }
  const u32 colour = kKindColour[f.kind];
  const i32 style = hv.style[kKindPart[f.kind]];
  const bool fill = style == kHitFill || style == kHitOff;
  g.no_outline = fill;
  if (n == 1) {
    const Vec3 c = to_world(f.m, local[0]);
    if (fill)
      capsule_mesh(c, c, r, colour);
    else
      sphere(c, r, colour);
  } else if (n == 2) {
    const Vec3 a = to_world(f.m, local[0]), b = to_world(f.m, local[1]);
    if (fill)
      capsule_mesh(a, b, r, colour);
    else
      capsule(a, b, r, colour);
  } else {
    polytope(f, shape, {local.data(), n}, r, colour, fill);
  }
}

// --- shield guard angle ---

// Whether the actor's animation holds its Guard event (a shield raised).
bool guard_held(const game::GameEnv& env, uptr actor) noexcept {
  const uptr comps = rd_ptr(env, actor, game::off::kActorComponents);
  const uptr as = rd_ptr(env, comps, 0x40);
  const uptr a1 = rd_ptr(env, as, 0x18);
  const uptr ctl = rd_ptr(env, a1, 0x18);
  if (!ctl)
    return false;
  const u32 n = env.read_or<u32>(ctl + 0x18);
  const uptr slots = rd_ptr(env, ctl, 0x20);
  if (!slots || n > kAsMaxSlots)
    return false;
  for (u32 k = 0; k < n; ++k) {
    const uptr e = env.read_ptr(slots + k * kAsSlotSize);
    const uptr h = game::plausible_heap_ptr(e) ? rd_ptr(env, e, 0x58) : 0;
    if (h && (env.read_or<u32>(h + 0x40) & kGuardHold))
      return true;
  }
  return false;
}

// The guarded directions round c: within `deg` of the level direction (fx, fz).
void guard_shape(Vec3 c, f32 fx, f32 fz, f32 deg) noexcept {
  const u32 colour = render::palette::kHitGuard;
  const Vec3 f{fx, 0.0f, fz}, u{fz, 0.0f, -fx}, v{0.0f, 1.0f, 0.0f};
  const Vec3 inside = c + f * (kGuardRadius * 0.4f);
  const Vec3 dc = g.cam.pos - inside;
  g.camera_inside = dc.len_sq() < kGuardRadius * kGuardRadius * 0.5f;
  std::array<std::array<Vec3, kGuardAround>, kGuardRings + 1> pts{};
  for (int r = 0; r <= kGuardRings; ++r) {
    const f32 t = deg * kPi / 180.0f * static_cast<f32>(r) / kGuardRings;
    for (int k = 0; k < kGuardAround; ++k) {
      const f32 p = 2 * kPi * static_cast<f32>(k) / kGuardAround;
      pts[static_cast<usize>(r)][static_cast<usize>(k)] =
          c + (f * std::cos(t) + (u * std::cos(p) + v * std::sin(p)) * std::sin(t)) * kGuardRadius;
    }
  }
  g.no_outline = false;
  for (usize k = 0; k < kGuardAround; ++k) {
    const usize k1 = (k + 1) % kGuardAround;
    for (usize r = 0; r < kGuardRings; ++r) {
      face_out(pts[r][k], pts[r + 1][k], pts[r + 1][k1], inside, colour);
      if (r > 0)
        face_out(pts[r][k], pts[r + 1][k1], pts[r][k1], inside, colour);
    }
    face_out(c, pts[kGuardRings][k], pts[kGuardRings][k1], inside, colour);
    line(pts[kGuardRings][k], pts[kGuardRings][k1], colour);
  }
  g.camera_inside = false;
}

void guards(const game::GameEnv& env, const HitViewFeature& f, Vec3 link_pos, uptr link) noexcept {
  if (link && guard_held(env, link))
    if (const auto facing = game::link_facing()) {
      const bool child = age_feature().current() == kAgeChild;
      guard_shape({link_pos.x, link_pos.y + (child ? kGuardHeightChild : kGuardHeightAdult), link_pos.z},
                  static_cast<f32>(facing->fx), static_cast<f32>(facing->fz), kGuardLinkDeg);
    }
  if (f.link_only)
    return;
  static std::array<game::ActorNear, kGuardMaxActors> near{};
  const usize n = game::actors_near(kRange, near);
  for (const game::ActorNear& one : std::span(near).first(n)) {
    const uptr a = one.ptr;
    if (a == link || !running(env, a) || !guard_held(env, a))
      continue;
    const auto fx = env.read_opt<f32>(a + kActorRot + 2 * 4);
    const auto fz = env.read_opt<f32>(a + kActorRot + 8 * 4);
    if (!fx || !fz)
      continue;
    const f32 len = fast_sqrtf(*fx * *fx + *fz * *fz);
    if (!(len > 1e-3f))
      continue;
    guard_shape({one.pos.x, one.pos.y + kGuardHeightEnemy, one.pos.z}, *fx / len,
                *fz / len, kGuardEnemyDeg);
  }
}

bool read_cam(Cam& cam) noexcept {
  const auto pose = game::CameraSteer::read_pose();
  if (!pose)
    return false;
  cam.pos = {static_cast<f32>(pose->eye[0]), static_cast<f32>(pose->eye[1]),
             static_cast<f32>(pose->eye[2])};
  Vec3 fwd{static_cast<f32>(pose->at[0] - pose->eye[0]), static_cast<f32>(pose->at[1] - pose->eye[1]),
           static_cast<f32>(pose->at[2] - pose->eye[2])};
  if (!unit(fwd))
    return false;
  cam.right = fwd.cross(pose->up);
  if (!unit(cam.right))
    return false;
  cam.up = cam.right.cross(fwd);
  return true;
}

constexpr std::array<std::string_view, 3> kStyles = {{"off", "outline", "fill"}};
constexpr std::array<std::string_view, kKinds> kKindNames = {"attack", "invincible", "link",
                                                             "bump",   "hurt",       "pickup"};

// Every kReportFrames while it's on: how many of each, and the first few attacks and invincible
// shapes, to the log.
void report(const game::GameEnv& env, usize n_lines, usize n_faces) noexcept {
  constexpr int kReportFrames = 300;
  if (g.report_wait-- > 0)
    return;
  g.report_wait = kReportFrames;
  platform::log_printf("hitboxes: %d attacks, %d bodies, %d Link, %d invincible, %d hurt; %d lines %d faces",
                       g.counts[kAttack], g.counts[kBump], g.counts[kBumpLink], g.counts[kInvincible],
                       g.counts[kHurt], static_cast<int>(n_lines), static_cast<int>(n_faces));
  for (usize i = 0, logged = 0; i < g.found.size() && logged < 3; ++i) {
    const Found& f = g.found[i];
    if (f.kind != kAttack && f.kind != kInvincible)
      continue;
    ++logged;
    const uptr owner = rd_ptr(env, f.body, kBodyOwner), layer_obj = rd_ptr(env, owner, kOwnerLayer);
    const uptr al = rd_ptr(env, owner, kOwnerActor), actor = al ? rd_ptr(env, al, 8) : 0;
    std::array<char, 72> buf{};
    const std::string_view name = actor ? actor_name(env, actor, buf) : std::string_view{};
    FixedString<72> nm(name.empty() ? std::string_view{"(no actor)"} : name);
    const u64 layer = layer_obj ? env.read_or<u64>(layer_obj + 8) : 0;
    const u64 mask = owner ? env.read_or<u64>(owner + kOwnerHitMask) : 0;
    const Vec3 pos = env.read_or<Vec3>(f.body + kBodyPos);
    const u32 points = env.read_or<u32>(f.shape + kShapePoints + 4);
    const f32 r = env.read_or<f32>(f.shape + kShapeRadius, -1.0f);
    platform::log_printf("hitboxes: %s %s layer %#llx mask %#llx at %.2f %.2f %.2f, %u points r %.2f, body %#lx owner %#lx",
                         f.kind == kAttack ? "attack" : "invincible", nm.c_str(),
                         static_cast<unsigned long long>(layer), static_cast<unsigned long long>(mask),
                         static_cast<double>(pos.x), static_cast<double>(pos.y), static_cast<double>(pos.z),
                         static_cast<unsigned>(points), static_cast<double>(r),
                         static_cast<unsigned long>(f.body), static_cast<unsigned long>(owner));
  }
}

}  // namespace

constinit HitViewFeature g_hitview{};

bool HitViewFeature::active() const noexcept {
  if (!g.own.empty())
    return true;
  if (!shown)
    return false;
  for (const i32 s : style)
    if (s != kHitOff)
      return true;
  return false;
}

bool HitViewFeature::own(uptr actor, usize part) const noexcept {
  return part < kHitParts && ((own_parts(actor) >> part) & 1u);
}

void HitViewFeature::toggle(uptr actor, usize part) noexcept {
  if (!actor || part >= kHitParts)
    return;
  if (!g.own.find(actor) && g.own.size() >= kMaxOwn)
    return;
  Own& o = g.own.find_or_add(Own{actor, 0});
  o.parts ^= static_cast<u8>(1u << part);
  platform::log_printf("hitboxes: %#lx's part %u %s", static_cast<unsigned long>(actor), static_cast<unsigned>(part),
                       (o.parts >> part) & 1u ? "on" : "off");
  if (!o.parts)
    g.own.remove(actor);
}

u8 HitViewFeature::parts_of(uptr actor) noexcept {
  const auto& env = game::active_env();
  if (!actor || !env)
    return 0;
  if (actor != g.parts_actor) {
    g.parts_actor = actor;
    g.parts = 0;
    g.parts_scanned = g.frame_no - kPartsEvery;
  }
  if (g.frame_no - g.parts_scanned < kPartsEvery)
    return g.parts;
  g.parts_scanned = g.frame_no;
  const uptr link = game::link_actor();
  const bool is_link = actor == link;
  // Its bodies: those that lead to it, and those with its number (its weapon's, as Link's sword is his).
  u32 number = is_link ? g.link_number : 0;
  for (int pass = 0; pass < 2; ++pass) {
    for (int w = 0; w < 2; ++w) {
      const uptr world = game::phive_world_ptr(static_cast<u32>(w));
      const u32 capacity = world ? env.read_or<u32>(world + kWorldBodyCapacity) : 0;
      if (!capacity || capacity > kMaxBodies)
        continue;
      const uptr blocks = rd_ptr(env, world, kWorldBodyBlocks);
      if (!blocks)
        continue;
      const u32 n_blocks = (capacity + kBodiesPerBlock - 1) / kBodiesPerBlock;
      for (u32 bi = 0; bi < n_blocks; ++bi) {
        const uptr block = env.read_ptr(blocks + bi * 8u);
        if (!game::plausible_heap_ptr(block) || !env.mem->read_bytes(block, g.block).has_value())
          continue;
        for (u32 i = 0; i < kBodiesPerBlock && bi * kBodiesPerBlock + i < capacity; ++i) {
          const u8* b = g.block.data() + i * kBodySize;
          const uptr owner = load_le<uptr>(b + kBodyOwner);
          if (!game::plausible_heap_ptr(owner))
            continue;
          const uptr al = rd_ptr(env, owner, kOwnerActor), lo = rd_ptr(env, owner, kOwnerLayer);
          const uptr whose = al ? rd_ptr(env, al, 8) : 0;
          const u32 n = lo ? env.read_or<u32>(lo + kLayerNumber) : 0;
          if (pass == 0) {
            if (whose == actor && n && !number)
              number = n;
            continue;
          }
          const bool sword = is_link && w == 1 && lo &&
                             (env.read_or<u8>(lo + 8) & kLayerMask) == kSensorPlayerAttack;
          if (whose != actor && !(number && n == number) && !sword)
            continue;
          g.parts |= part_of_body(env, w, owner, actor, is_link, load_le<uptr>(b + kBodyShape));
        }
      }
    }
  }
  // Invincibility: where it's hit while invincible, for one with hurtboxes that can be fought.
  if (g.parts & (1u << kHitHurt)) {
    bool invincible = false, killable = false;
    game::actor_combat(actor, invincible, killable);
    if (is_link || killable)
      g.parts |= 1u << kHitInvincible;
  }
  return g.parts;
}

void HitViewFeature::status_text(StringSink& out) const noexcept {
  if (!active()) {
    out.cat(app::tr("off"));
    return;
  }
  app::trf(out, "%d attacks, %d bodies, %d invincible near", static_cast<int>(g.counts[kAttack]),
           static_cast<int>(g.counts[kBump] + g.counts[kBumpLink]), static_cast<int>(g.counts[kInvincible]));
}

namespace {

// The bodies found this frame onto `out`, then the summary to the log.
void draw_found(const game::GameEnv& env, HitViewFeature& hv, const render::BudgetedOverlay& out) noexcept {
  g.out = out;
  for (const Found& f : g.found) {
    if (g.out.lines_full())
      break;
    draw(env, hv, f);
  }
  if (hv.shown && hv.guard)
    guards(env, hv, g.link_pos, game::link_actor());
  report(env, g.out.lines(), g.out.faces());
  g.out = {};
}

}  // namespace

// Every module frame, the game paused or not: the bodies near, attacks first, then nearest first
// (what the budget keeps).
void HitViewFeature::on_frame(bool) noexcept {
  ++g.frame_no;
  g.found.clear();
  g.seen.clear();
  g.counts = {};
  g.ready = false;
  if (!active())
    return;
  const auto& env = game::active_env();
  const auto link_pos = game::link_drawn_pos();
  if (!env || !link_pos || !read_cam(g.cam))
    return;
  if (!g.own.empty() && --g.forget_wait <= 0) {
    g.own.drop_gone();
    g.forget_wait = 30;
  }
  g.ready = true;
  g.link_pos = *link_pos;
  walk(env, *this, *link_pos, game::link_actor());
  for (usize i = 1; i < g.found.size(); ++i) {
    const Found f = g.found[i];
    usize j = i;
    for (; j > 0 && (g.found[j - 1].kind > f.kind ||
                     (g.found[j - 1].kind == f.kind && g.found[j - 1].distance > f.distance));
         --j)
      g.found[j] = g.found[j - 1];
    g.found[j] = f;
  }
  // The overlay isn't drawn while the game is paused: the lines and faces are still counted for
  // the summary.
  const auto gd = game::active_gamedata();
  if (gd.has_value() && gd->game_paused())
    draw_found(env, *this, render::BudgetedOverlay::counting(kDrawStyle));
}

void HitViewFeature::on_overlay(render::Overlay3D& ov) noexcept {
  ov.set_hit(true);
  ov.set_source(render::OverlaySource::Hitboxes);
  const auto& env = game::active_env();
  if (!g.ready || !active() || !env)
    return;
  draw_found(env, *this, render::BudgetedOverlay(ov, xray, kDrawStyle));
}

void HitViewFeature::on_menu(app::MenuBuilder& root) noexcept {
  static constexpr std::array<std::string_view, kHitParts> kParts = {
      "attack hitboxes", "bump boxes", "invincibility", "hurtboxes", "collectables"};
  static constexpr std::array<std::string_view, kHitParts> kLogLabels = {
      "hitboxes, attack hitboxes:", "hitboxes, bump boxes:", "hitboxes, invincibility:",
      "hitboxes, hurtboxes:", "hitboxes, collectables:"};
  static constexpr std::array<std::string_view, kHitParts> kHints = {
      "red (gz's AT): an attack, only while it can hit",
      "white (gz's OC): the bodies link bumps into, and his own",
      "purple: where link or a foe is hit, while they're invincible",
      "blue (gz's AC): where link or an actor can be hit now",
      "gold: where link picks up a rupee, heart or other drop, or catches a bug or fish",
  };
  app::environment_page(
      root, "hitboxes", "attacks, bodies and invincibility, as the game's physics has them",
      [&](app::MenuBuilder& m) {
        m.setting_toggle("show", shown)
            .hint("the kinds under it, near link and the camera (an actor's own: debug > actors, its options)")
            .log_label("hitboxes:");
        for (usize p = 0; p < kHitParts; ++p)
          m.setting_choice(kParts[p], style[p], kStyles)
              .hint(kHints[p])
              .indent(2)
              .log_label(kLogLabels[p]);
        m.setting_toggle("shield guard angle", guard)
            .hint("green, while link guards: where his shield blocks attacks from (110 degrees "
                  "each way)")
            .log_label("hitboxes, shield guard angle:")
            .indent(2)
            .setting_toggle("only link's", link_only)
            .hint("show: link's own alone (his body, his sword...)")
            .log_label("hitboxes, only link's:")
            .indent(2)
            .setting_toggle("through walls", xray)
            .hint("also behind walls and scenery (else hidden by whatever is nearer, as in gz)")
            .log_label("hitboxes through walls:")
            .indent(2);
      },
      [this](StringSink& out) noexcept { status_text(out); });
}

void HitViewFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("hitboxes", shown);
  // two bits a part (attack, bump, invincible, hurt); collectables on their own; a style out of
  // range is fill
  i32 styles = 0;
  for (usize p = 0; p < kHitPickup; ++p)
    styles |= (style[p] & 3) << (2 * p);
  s.visit("hitbox_styles", styles);
  i32 pickup = style[kHitPickup];
  s.visit("hitbox_collectables", pickup);
  if (s.is_loading()) {
    for (usize p = 0; p < kHitPickup; ++p) {
      const i32 st = styles >> (2 * p) & 3;
      style[p] = st <= kHitFill ? st : kHitFill;
    }
    style[kHitPickup] = pickup >= kHitOff && pickup <= kHitFill ? pickup : kHitFill;
  }
  s.visit("hitboxes_link_only", link_only);
  s.visit("hitboxes_through_walls", xray);
  s.visit("hitboxes_shield_guard", guard);
}

namespace {

// What a remote reply line may take, at most: no line is started with less room than this left.
// A line is started while this much of the reply is left: a body's line, a drawn one's.
constexpr usize kBodyLineRoom = 300;
constexpr usize kFoundLineRoom = 200;

bool list_room(const StringSink& out, usize room) noexcept { return out.size() + room <= out.capacity(); }

// printf's %#x: 0, or 0x and lowercase hex digits.
void alt_hex(StringSink& out, u64 v) noexcept {
  if (v)
    out.cat("0x", Hex{v, 0, false});
  else
    out.cat('0');
}

}  // namespace

// Every body, drawn or not, of the actors whose name has `name` in it, or with "#<hex>" those whose
// layer object has that number; a line each, as many as fit. Returns the lines.
static usize list_bodies(std::string_view name, StringSink& out) noexcept {
  const auto& env = game::active_env();
  if (!env)
    return 0;
  const bool by_number = name.front() == '#';
  const auto number = by_number ? parse_u64(sv_slice(name, 1), 16) : std::optional<u64>{0};
  if (!number || *number > 0xFFFFFFFFu)  // not a number: no layer object has it
    return 0;
  const u32 want = static_cast<u32>(*number);
  usize n = 0;
  for (u32 w = 0; w < 2; ++w) {
    const uptr world = game::phive_world_ptr(w);
    const auto capacity = world ? env.read_opt<u32>(world + kWorldBodyCapacity) : std::nullopt;
    if (!capacity || *capacity > kMaxBodies)
      continue;
    const uptr blocks = rd_ptr(env, world, kWorldBodyBlocks);
    if (!blocks)
      continue;
    const u32 n_blocks = (*capacity + kBodiesPerBlock - 1) / kBodiesPerBlock;
    for (u32 bi = 0; bi < n_blocks; ++bi) {
      const uptr block = env.read_ptr(blocks + bi * 8u);
      if (!game::plausible_heap_ptr(block) || !env.mem->read_bytes(block, g.block).has_value())
        continue;
      for (u32 i = 0; i < kBodiesPerBlock && bi * kBodiesPerBlock + i < *capacity && list_room(out, kBodyLineRoom); ++i) {
        const u8* b = g.block.data() + i * kBodySize;
        const uptr owner = load_le<uptr>(b + kBodyOwner);
        if (!game::plausible_heap_ptr(owner))
          continue;
        const uptr al = rd_ptr(env, owner, kOwnerActor);
        const uptr actor = al ? rd_ptr(env, al, 8) : 0;
        const uptr lo = rd_ptr(env, owner, kOwnerLayer);
        std::array<char, 72> buf{};
        const std::string_view actor_nm = actor ? actor_name(env, actor, buf) : std::string_view{};
        if (by_number) {
          const auto number = lo ? env.read_opt<u32>(lo + kLayerNumber) : std::nullopt;
          if (!number || *number != want)
            continue;
        } else if (actor_nm.empty() || !actor_nm.contains(name)) {
          continue;
        }
        const uptr shape = load_le<uptr>(b + kBodyShape);
        const u32 pts = game::plausible_heap_ptr(shape) ? env.read_or<u32>(shape + kShapePoints + 4) : 0;
        const f32 r = game::plausible_heap_ptr(shape) ? env.read_or<f32>(shape + kShapeRadius, -1.0f) : -1.0f;
        out.cat("hitlist: w", w, ' ', actor_nm.empty() ? std::string_view{"(no actor)"} : actor_nm, " owner ");
        alt_hex(out, owner);
        out.cat(" state ");
        alt_hex(out, rd_ptr(env, owner, kOwnerState));
        out.cat(" layer ");
        alt_hex(out, lo ? rd_ptr(env, lo, 8) : 0);
        out.cat(" mask ");
        alt_hex(out, rd_ptr(env, owner, kOwnerHitMask));
        out.cat(" contacts ", rd_ptr(env, owner, kOwnerContacts) != 0 ? 1 : 0, " on ");
        out.cat(switched_on(env, owner) ? 1 : 0, " world ");
        out.cat(is_bounded(load_le<f32>(b + kBodyAabbMax), 1e7f) ? 1 : 0, ", ");
        out.cat(pts, " points r ", Fixed{r, 2}, " at ", Fixed{load_le<f32>(b + kBodyPos), 2}, ' ');
        out.cat(Fixed{load_le<f32>(b + kBodyPos + 4), 2}, ' ');
        out.cat(Fixed{load_le<f32>(b + kBodyPos + 8), 2}, '\n');
        ++n;
      }
    }
  }
  return n;
}

// This frame's bodies, as drawn: a line each, as many as fit. Returns the lines.
static usize list_found(StringSink& out) noexcept {
  const auto& env = game::active_env();
  if (!env)
    return 0;
  usize n = 0;
  for (const Found& f : g.found) {
    if (!list_room(out, kFoundLineRoom))
      break;
    const uptr owner = rd_ptr(env, f.body, kBodyOwner);
    const uptr lo = rd_ptr(env, owner, kOwnerLayer), al = rd_ptr(env, owner, kOwnerActor);
    const uptr actor = al ? rd_ptr(env, al, 8) : 0;
    std::array<char, 72> buf{};
    const std::string_view name = actor ? actor_name(env, actor, buf) : std::string_view{};
    const u32 state = actor ? env.read_or<u32>(actor + kActorState) : 0;
    const Vec3 p = env.read_or<Vec3>(f.body + kBodyPos);
    out.cat("hitlist: ", kKindNames[f.kind], ' ', name.empty() ? std::string_view{"-"} : name, " state ");
    out.cat(state, " layer ");
    alt_hex(out, lo ? rd_ptr(env, lo, 8) : 0);
    out.cat(" flags ");
    alt_hex(out, env.read_or<u32>(f.body + kBodyFlags));
    out.cat(" owner ");
    alt_hex(out, owner);
    out.cat(' ', Fixed{f.distance, 1}, " m at ", Fixed{p.x, 2}, ' ', Fixed{p.y, 2}, ' ', Fixed{p.z, 2}, '\n');
    ++n;
  }
  return n;
}

bool HitViewFeature::remote_hitview(std::string_view args, StringSink& out) noexcept {
  (void)app::remote_toggle_flag("hitview", args, shown, out);
  return true;
}

// "hitparts <actor name>": the hitbox kinds the actor browser lists for each actor of that name.
bool HitViewFeature::remote_hitparts(std::string_view args, StringSink& out) noexcept {
  static constexpr std::array<std::string_view, kHitParts> kPartNames{"attack", "bump", "invincible",
                                                                     "hurt", "pickup"};
  std::array<uptr, 8> found{};
  const usize n = game::actors_named(args, found);
  for (const uptr actor : std::span(found).first(n)) {
    const u8 parts = parts_of(actor);
    FixedString<96> text;
    for (usize p = 0; p < kHitParts; ++p) {
      if ((parts >> p) & 1u)
        text.cat(' ', kPartNames[p]);
    }
    app::reply_printf(out, true, "hitparts: %.*s %#lx:%s", app::pf_len(args), args.data(),
                      static_cast<unsigned long>(actor), parts ? text.c_str() : " none");
  }
  return app::reply_printf(out, n > 0, "hitparts: %d named %.*s", static_cast<int>(n),
                           app::pf_len(args), args.data());
}

// "hitlist [name]": the bodies drawn now, a line each; with a name, every body of those actors.
// Then how many lines.
bool HitViewFeature::remote_hitlist(std::string_view args, StringSink& out) noexcept {
  app::ArgReader r(args);
  const std::string_view name = r.word();
  const usize n = name.empty() ? list_found(out) : list_bodies(name, out);
  out.cat("hitlist: ", n, '\n');
  return true;
}

std::span<const app::FeatureVerb> HitViewFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb(
          "hitview", &HitViewFeature::remote_hitview, "hitview [on|off]",
          "The hitbox view on or off; flips it when neither is given."),
      app::feature_verb(
          "hitparts", &HitViewFeature::remote_hitparts, "hitparts <actor name>",
          "For each actor of that name: its address and the kinds of hitbox it has (attack, "
          "bump, invincible, hurt, pickup)."),
      app::feature_verb(
          "hitlist", &HitViewFeature::remote_hitlist, "hitlist [name]",
          "The bodies the hitbox view draws now, a line each; with a name, every body of those "
          "actors. Then how many.")};
  return kVerbs;
}

}  // namespace gz::features
