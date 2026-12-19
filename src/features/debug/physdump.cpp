#include "features/debug/physdump.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <optional>

#include "app/remote_args.hpp"
#include "core/string.hpp"
#include "game/actors.hpp"
#include "game/env.hpp"
#include "game/link.hpp"
#include "game/offsets.hpp"
#include "platform/fs.hpp"

// Remote "physdump [name]": the Havok worlds' bodies and what they point to, raw, to
// sloperinaGZ/dump/<name>.phd ("phys" unless named), for working out their layout offline.
// Records: u64 address, u32 size, u32 tag, then the bytes; last a record {0, 8, 999} holding
// main's address, for reading vtables. Debugging only.
namespace gz::features {

namespace {

constexpr u32 kBodySize = 0xC0u;
constexpr u32 kBodiesPerBlock = 42u;
constexpr u32 kMaxBodies = 16384u;
constexpr usize kSeenSlots = 16384u;
constexpr u32 kRecordMax = 0x2000u;  // the largest record: a motion block, a shape

// The physics manager -> the holder of its two worlds -> each world, its bodies and its motions.
constexpr u32 kMgrWorlds = 0xC0, kWorldsWrap = 0xC8, kWrapWorld = 0xE0;
constexpr u32 kWorldBodyBlocks = 0x48, kWorldBodyCapacity = 0x130;
constexpr u32 kWorldMotionBlocks = 0x708, kWorldMotionCapacity = 0x798;
constexpr u32 kBodyShape = 0x78, kBodyOwner = 0xB8;
constexpr u32 kShapeSize = 0x8;

enum Tag : u32 {
  kTagMgr = 1,
  kTagWorld,
  kTagBlocks,
  kTagBlock,
  kTagL1,
  kTagL2,
  kTagActor,
  kTagComponents,
  kTagLink,
  kTagMotions,
  kTagMotionBlock,
  kTagL3,
};

struct RecordHead {
  u64 addr;
  u32 size;
  u32 tag;
};

struct Dump {
  platform::ScopedFile* file = nullptr;
  i64 at = 0;
  bool failed = false;
  int records = 0;
};

constinit std::array<uptr, kSeenSlots> g_seen{};
constinit Dump g_dump{};
constinit std::array<u8, kRecordMax> g_record{};  // a record's bytes, copied out of the game

bool mapped(uptr p, usize size) noexcept {
  const auto& env = game::active_env();
  return env && env.mem->is_mapped(p, size, platform::MemPerm::Read);
}

uptr rd(uptr p, usize o) noexcept { return p ? game::read_or<uptr>(game::active_env().mem, p + o) : 0; }

std::optional<u32> rd32(uptr p) noexcept { return game::read_opt<u32>(game::active_env().mem, p); }

// False if seen before.
bool mark(uptr p) noexcept {
  const u64 h = (static_cast<u64>(p) >> 3) * 0x9E3779B97F4A7C15ull;
  for (usize i = 0; i < kSeenSlots; ++i) {
    const usize s = static_cast<usize>((h >> 40) + i) % kSeenSlots;
    if (g_seen[s] == p)
      return false;
    if (!g_seen[s]) {
      g_seen[s] = p;
      return true;
    }
  }
  return true;  // full: write it again
}

void put(uptr addr, u32 size, u32 tag) noexcept {
  if (g_dump.failed || !addr)
    return;
  size = std::min(size, kRecordMax);
  while (size && !mapped(addr, size))
    size = size > 0x40 ? size / 2 : 0;
  const std::span<u8> bytes(g_record.data(), size);
  if (!size || !game::active_env().mem->read_bytes(addr, bytes).has_value())
    return;
  const RecordHead head{addr, size, tag};
  if (!g_dump.file->write_at(g_dump.at, bytes_of(head), false).has_value() ||
      !g_dump.file->write_at(g_dump.at + static_cast<i64>(sizeof(head)), bytes, false).has_value()) {
    g_dump.failed = true;
    return;
  }
  g_dump.at += static_cast<i64>(sizeof(head)) + size;
  ++g_dump.records;
}

// The object at p and, one level down, what its words point to.
void put_tree(uptr p, u32 size, u32 tag, int depth, u32 child_size) noexcept {
  if (!game::plausible_heap_ptr(p) || !mark(p))
    return;
  put(p, size, tag);
  if (depth <= 0 || !mapped(p, size))
    return;
  for (u32 o = 0; o < size; o += 8) {
    const uptr q = rd(p, o);
    if (game::plausible_heap_ptr(q))
      put_tree(q, child_size, tag + 1, depth - 1, child_size);
  }
}

void dump_world(uptr world) noexcept {
  if (!game::plausible_heap_ptr(world))
    return;
  put(world, 0x1000, kTagWorld);
  const auto cap = rd32(world + kWorldBodyCapacity);
  if (!cap || *cap > kMaxBodies)
    return;
  const uptr blocks = rd(world, kWorldBodyBlocks);
  const u32 n_blocks = (*cap + kBodiesPerBlock - 1) / kBodiesPerBlock;
  put(blocks, n_blocks * 8, kTagBlocks);
  for (u32 b = 0; b < n_blocks; ++b) {
    const uptr block = rd(blocks, b * 8u);
    if (!game::plausible_heap_ptr(block))
      continue;
    put(block, kBodiesPerBlock * kBodySize, kTagBlock);
    for (u32 i = 0; i < kBodiesPerBlock; ++i) {
      const uptr body = block + i * kBodySize;
      const uptr shape = rd(body, kBodyShape);
      const auto shape_size = game::plausible_heap_ptr(shape) ? rd32(shape + kShapeSize) : std::nullopt;
      if (shape_size && *shape_size >= 0x80 && *shape_size <= 0x2000)
        put(shape, *shape_size, kTagL3);
      for (u32 o = 0; o < kBodySize; o += 8) {
        const uptr q = rd(body, o);
        if (game::plausible_heap_ptr(q))
          put_tree(q, 0x180, kTagL1, o == kBodyOwner ? 2 : 1, 0x100);
      }
    }
  }
  if (const auto motion_cap = rd32(world + kWorldMotionCapacity); motion_cap && *motion_cap < 65536) {
    const uptr mblocks = rd(world, kWorldMotionBlocks);
    const u32 n = (*motion_cap + 63) / 64;
    put(mblocks, n * 8, kTagMotions);
    for (u32 b = 0; b < n; ++b)
      put(rd(mblocks, b * 8u), 64 * 0x80, kTagMotionBlock);
  }
}

}  // namespace

constinit PhysDumpFeature g_physdump{};

bool PhysDumpFeature::dump(std::string_view name, int& records, i64& bytes) noexcept {
  records = 0;
  bytes = 0;
  const auto& env = game::active_env();
  if (!env || !env.build->phive_mgr_ptr)
    return false;
  auto& fs = platform::sd_fs();
  (void)platform::ensure_dir_path(fs, platform::sd_path<"dump">());
  FixedString<128> path{};
  path.cat(platform::sd_path<"dump">(), "/", name, ".phd");
  (void)fs.delete_file(path.view());
  if (!fs.create_file(path.view(), 0).has_value())
    return false;
  auto file = fs.open_scoped_file(path.view(),
                                  platform::OpenMode::Write | platform::OpenMode::AllowAppend);
  if (!file.has_value())
    return false;
  g_seen.fill(0);
  g_dump = Dump{.file = &*file};

  const uptr holder = rd(env.main_base + env.build->phive_mgr_ptr, 0);
  const uptr mgr = holder ? rd(holder, 0) : 0;
  put(mgr, 0x200, kTagMgr);
  const uptr pworld = rd(mgr, kMgrWorlds);
  put(pworld, 0x200, kTagMgr);
  for (usize w = 0; w < 2; ++w) {
    const uptr wrap = rd(pworld, kWorldsWrap + w * 8);
    put(wrap, 0x200, kTagMgr);
    dump_world(rd(wrap, kWrapWorld));
  }
  // The actors: each one's head and components, Link's marked.
  const uptr link = game::link_actor();
  if (link) {
    put(link, 0x800, kTagLink);
    put_tree(rd(link, game::off::kActorComponents), 0x800, kTagComponents, 1, 0x200);
  }
  usize n = 0;
  game::for_each_actor(FnRef<bool(const game::ActorInfo&)>([&](const game::ActorInfo& a) noexcept {
    if (a.ptr == link)
      return true;
    const uptr name_at = rd(a.ptr, game::off::kActorName);
    if (!name_at || !mapped(name_at, 8))
      return true;
    put(a.ptr, 0x800, kTagActor);
    put(rd(a.ptr, game::off::kActorComponents), 0x800, kTagComponents);
    put(name_at, 64, kTagActor + 100);
    return ++n < 1024;
  }));
  struct {
    u64 addr;
    u32 size, tag;
    u64 main;
  } m{0, 8, 999, env.main_base};
  (void)g_dump.file->write_at(g_dump.at, bytes_of(m), true);
  g_dump.at += static_cast<i64>(sizeof(m));
  records = g_dump.records;
  bytes = g_dump.at;
  const bool ok = !g_dump.failed;
  g_dump = Dump{};
  return ok;
}

// "physdump [name]": dump/<name>.phd ("phys" unless said).
bool PhysDumpFeature::remote_physdump(std::string_view args, StringSink& out) noexcept {
  const std::string_view name = next_token(args);
  int records = 0;
  i64 bytes = 0;
  const bool ok = dump(name.empty() ? std::string_view("phys") : name, records, bytes);
  if (!ok)
    return app::reply_err(out, "physdump: ", records, " records, ", bytes, " bytes");
  out.cat("physdump: ", records, " records, ", bytes, " bytes\n");
  return true;
}

std::span<const app::FeatureVerb> PhysDumpFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "physdump", &PhysDumpFeature::remote_physdump, "physdump [name]",
          "Writes the records of both physics worlds to `sloperinaGZ/dump/<name>.phd` (`phys` "
          "unless said) and says how many records and bytes.")};
  return kVerbs;
}

}  // namespace gz::features
