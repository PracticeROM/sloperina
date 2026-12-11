#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "fakes/fake_fs.hpp"
#include "features/saves/memfile.hpp"

using namespace gz;
using namespace gz::features;

namespace {

MemfileSlot make_full_slot(MemfilePool& pool) {
  MemfileSlot s{};
  s.occupied = true;
  s.map.assign("Market_Child");
  s.start.assign("StartPos_Gate");
  s.x = 12.5;
  s.y = 34.0;
  s.z = -56.25;
  s.fx = 0.6;
  s.fz = 0.8;
  s.have_pos = true;
  s.have_life = true;
  s.life = 60;
  s.have_magic = true;
  s.magic = 48;
  s.have_time = true;
  s.time_sec = 43200;
  s.have_nayru = true;
  s.nayru_left = 120.5f;
  s.nayru_total = 300.0f;
  s.is_child = true;

  // GDAT with valid 0x01020304 magic
  s.save_buf = MemfileBuf::alloc(pool, 64);
  assert(s.save_buf);
  const u32 magic = kGdSaveMagic;
  std::memcpy(s.save_buf.data(), &magic, 4);
  for (usize i = 4; i < 64; ++i)
    s.save_buf.data()[i] = static_cast<u8>(i * 3 + 1);

  // SSCL
  s.s_scalars = MemfileBuf::alloc_array<SessionScalar>(pool, 2);
  assert(s.s_scalars);
  s.s_scalar_count = 2;
  auto* sc = s.s_scalars.as<SessionScalar>();
  sc[0] = SessionScalar{0x11223344u, static_cast<u8>(SessionKind::Bool), 1, {1}};
  sc[1] = SessionScalar{0x55667788u, static_cast<u8>(SessionKind::Int), 4, {0x2Au, 0, 0, 0}};

  // SSTR
  s.s_strs = MemfileBuf::alloc_array<SessionStr>(pool, 1);
  assert(s.s_strs);
  s.s_str_count = 1;
  auto* ss = s.s_strs.as<SessionStr>();
  ss[0] = SessionStr{0xAABBCCDDu, {}};
  std::memcpy(ss[0].val.data(), "HyruleField", 12);

  // CAMR
  s.have_camera = true;
  s.have_component = true;
  for (usize i = 0; i < kCameraBytes; ++i)
    s.camera[i] = static_cast<u8>(i & 0xFFu);
  s.comp_head[0] = 0x5Au;
  s.comp_turn[0] = 0xA5u;
  s.view = {1.0f, 2.0f, 3.0f, 4.0f, 5.0f, 6.0f};
  s.camera_actions = 1;
  s.action_vtable[0] = 0x123456u;
  s.action_node_idx[0] = 7u;
  s.action[0][0] = 0x77u;

  // ACTR + ABBD
  s.have_actors = true;
  s.actors_truncated = false;
  s.actors = MemfileBuf::alloc_array<MemfileActor>(pool, 1);
  assert(s.actors);
  s.actor_count = 1;
  auto* ac = s.actors.as<MemfileActor>();
  ac[0] = MemfileActor{};
  ac[0].instance_id = 0x123456789ABCDEF0ull;
  ac[0].name_hash = 0xDEADBEEFu;
  ac[0].pos = {10.0f, 20.0f, 30.0f};
  ac[0].rot = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  ac[0].life = 15;
  ac[0].max_life = 20;
  ac[0].state = 2;
  ac[0].flags = kActorFLife | kActorFEnemy | kActorFBb;
  ac[0].bb_off = 0;
  ac[0].bb_len = 16;

  s.actor_bb = MemfileBuf::alloc(pool, 16);
  assert(s.actor_bb);
  for (usize i = 0; i < 16; ++i)
    s.actor_bb.data()[i] = static_cast<u8>(0xA0 + i);

  // CUCO
  s.cuccos = MemfileBuf::alloc_array<MemfileCucco>(pool, 1);
  assert(s.cuccos);
  s.cucco_count = 1;
  auto* cu = s.cuccos.as<MemfileCucco>();
  cu[0] = MemfileCucco{};
  cu[0].instance_id = 0x9988776655443322ull;
  cu[0].name_hash = 0xCAFEBABEu;
  cu[0].flags = kCuccoFHome | kCuccoFDrown | kCuccoFFade | kCuccoFWater;
  cu[0].home_pos = {1.5f, 2.5f, 3.5f};
  cu[0].active_node = 35u;
  cu[0].counter_val = 42.0f;
  cu[0].air_val = 5.0f;
  cu[0].landing_water_count = 2;
  cu[0].model_alpha = 0.5f;
  cu[0].water_1d0 = 1u;
  cu[0].water_190 = 1u;
  cu[0].water_depth = 0.45f;

  // HELD
  s.held.valid = true;
  s.held.instance_id = 0x9988776655443322ull;
  s.held.name_hash = 0xCAFEBABEu;
  std::memcpy(s.held.pack_name.data(), "Animal_Cucco", 13);
  s.held.pos = {12.5f, 35.5f, -56.25f};
  s.held.rot = {1, 0, 0, 0, 1, 0, 0, 0, 1};
  s.held.flags = kHeldFLife | kHeldFCucco;
  s.held.life = 10;
  s.held.max_life = 10;
  s.held.actor_bb = MemfileBuf::alloc(pool, 12);
  s.held.ai_bb = MemfileBuf::alloc(pool, 14);
  s.held.actor_bb.data()[0] = 0x11;
  s.held.ai_bb.data()[0] = 0x22;
  s.held.cucco = cu[0];

  // XTRA
  s.have_vel = true;
  s.vel = {1.0f, -2.5f, 3.25f};
  s.have_fall = true;
  s.fall = {10.0f, 12.0f, 2.0f, 4.0f, 9.0f, 3.0f};
  s.have_savepos = true;
  s.savepos_a[0] = 0x33;
  s.savepos_b[0] = 0x44;
  s.have_restart = true;
  s.player_restart[0] = 0x55;
  s.have_rng = true;
  s.rng = {1, 2, 3, 4};
  s.have_void_ring = true;
  s.void_ring_hit = 1;
  s.void_ring_point = {100.0f, 5.0f, -200.0f};
  s.void_ring_origin = {96.0f, 0.0f, -204.0f};
  s.void_ring_cell = {2, 0, -4};
  s.void_ring_face = 3;
  s.void_ring_phase = 7;

  return s;
}

// The fake file system, except that a folder that isn't there can't be opened (as on the card).
class StrictFs final : public platform::IFileSystem {
 public:
  test::FakeFileSystem fake;
  bool mount() noexcept override { return fake.mount(); }
  bool is_mounted() const noexcept override { return fake.is_mounted(); }
  Result<void, platform::FsError> create_dir(std::string_view p) noexcept override { return fake.create_dir(p); }
  Result<usize, platform::FsError> read_file(std::string_view p, std::span<u8> o) noexcept override {
    return fake.read_file(p, o);
  }
  Result<void, platform::FsError> write_file(std::string_view p, std::span<const u8> d) noexcept override {
    return fake.write_file(p, d);
  }
  Result<void, platform::FsError> delete_file(std::string_view p) noexcept override { return fake.delete_file(p); }
  Result<void, platform::FsError> create_file(std::string_view p, i64 n) noexcept override {
    return fake.create_file(p, n);
  }
  Result<platform::FsFileHandle, platform::FsError> open_file(std::string_view p,
                                                              platform::OpenModes m) noexcept override {
    return fake.open_file(p, m);
  }
  Result<i64, platform::FsError> file_size(platform::FsFileHandle h) noexcept override { return fake.file_size(h); }
  Result<usize, platform::FsError> read_at(platform::FsFileHandle h, i64 off, std::span<u8> o) noexcept override {
    return fake.read_at(h, off, o);
  }
  Result<void, platform::FsError> write_at(platform::FsFileHandle h, i64 off, std::span<const u8> d,
                                           bool flush) noexcept override {
    return fake.write_at(h, off, d, flush);
  }
  void close_file(platform::FsFileHandle h) noexcept override { fake.close_file(h); }
  Result<platform::FsDirHandle, platform::FsError> open_dir(std::string_view p,
                                                            platform::OpenDirMode m) noexcept override {
    if (!fake.exists(p) && p != kSzmDir)
      return Err(platform::FsError::NotFound);
    return fake.open_dir(p, m);
  }
  Result<usize, platform::FsError> read_dir(platform::FsDirHandle h, std::span<platform::DirEntry> o) noexcept override {
    return fake.read_dir(h, o);
  }
  void close_dir(platform::FsDirHandle h) noexcept override { fake.close_dir(h); }
  Result<void, platform::FsError> delete_tree(std::string_view p) noexcept override { return fake.delete_tree(p); }
  bool can_delete_tree() const noexcept override { return fake.can_delete_tree(); }
};

}  // namespace

int main() {
  static MemfileFeature mf;
  mf.pool().reset();
  const usize initial_free = mf.pool().free_bytes();

  // 1. Test PoolBuf RAII & shrink.
  {
    auto b = MemfileBuf::alloc(mf.pool(), 4096);
    assert(b && b.size() == 4096);
    b.shrink(256);
    assert(b.size() == 256);
    assert(mf.pool().free_bytes() > initial_free - 1024);
  }
  assert(mf.pool().free_bytes() == initial_free);

  // 2. Full 10-section SZMF v2 encode/decode round-trip.
  {
    MemfileSlot src = make_full_slot(mf.pool());
    auto encoded = encode_szm_alloc(src, "test_export", "1.0.0", "0.9.0", mf.pool());
    assert(encoded.has_value());
    assert(encoded->size() >= kSzmHeaderMin + 64);
    assert(std::memcmp(encoded->data(), "SZMF", 4) == 0);

    MemfileSlot dst{};
    auto dec = decode_szm(encoded->span(), dst, "1.0.0", mf.pool());
    assert(dec.has_value());
    assert(dst.occupied);
    assert(dst.map == "Market_Child");
    assert(dst.start == "StartPos_Gate");
    assert(dst.have_pos && dst.x == 12.5 && dst.y == 34.0 && dst.z == -56.25);
    assert(dst.fx == 0.6 && dst.fz == 0.8);
    assert(dst.have_life && dst.life == 60);
    assert(dst.have_magic && dst.magic == 48);
    assert(dst.have_time && dst.time_sec == 43200);
    assert(dst.have_nayru && dst.nayru_left == 120.5f && dst.nayru_total == 300.0f);
    assert(dst.is_child == true);
    assert(dst.save_buf && dst.save_buf.size() == 64);
    assert(std::memcmp(dst.save_buf.data(), src.save_buf.data(), 64) == 0);

    assert(dst.s_scalar_count == 2);
    assert(dst.s_scalars.as<SessionScalar>()[0].hash == 0x11223344u);
    assert(dst.s_scalars.as<SessionScalar>()[1].val[0] == 0x2Au);
    assert(dst.s_str_count == 1);
    assert(std::string_view(dst.s_strs.as<SessionStr>()[0].val.data()) == "HyruleField");

    assert(dst.have_camera && dst.have_component && dst.camera_actions == 1);
    assert(dst.action_vtable[0] == 0x123456u && dst.action_node_idx[0] == 7u);
    assert(dst.action[0][0] == 0x77u);

    assert(dst.have_actors && dst.actor_count == 1);
    assert(dst.actors.as<MemfileActor>()[0].instance_id == 0x123456789ABCDEF0ull);
    assert(dst.actor_bb && dst.actor_bb.size() == 16 && dst.actor_bb.data()[0] == 0xA0);

    assert(dst.cucco_count == 1);
    assert(dst.cuccos.as<MemfileCucco>()[0].water_depth == 0.45f);
    assert(dst.cuccos.as<MemfileCucco>()[0].active_node == 35u);

    assert(dst.held.valid && std::string_view(dst.held.pack_name.data()) == "Animal_Cucco");
    assert(dst.held.actor_bb && dst.held.actor_bb.size() == 12 && dst.held.actor_bb.data()[0] == 0x11);
    assert(dst.held.ai_bb && dst.held.ai_bb.size() == 14 && dst.held.ai_bb.data()[0] == 0x22);
    assert((dst.held.flags & kHeldFCucco) != 0 && dst.held.cucco.water_depth == 0.45f);

    assert(dst.have_vel && dst.vel.y == -2.5f);
    assert(dst.have_fall && dst.fall[2] == 2.0f);
    assert(dst.have_savepos && dst.savepos_a[0] == 0x33 && dst.savepos_b[0] == 0x44);
    assert(dst.have_restart && dst.player_restart[0] == 0x55);
    assert(dst.have_rng && dst.rng[3] == 4);
    assert(dst.have_void_ring && dst.void_ring_hit == 1 && dst.void_ring_phase == 7);

    // 3. Version & integrity guards.
    std::vector<u8> copy(encoded->data(), encoded->data() + encoded->size());

    // Truncated header
    assert(decode_szm({copy.data(), 10}, dst, "1.0.0", mf.pool()).error() == SzmError::NotAMemfile);

    // Bad magic
    copy[0] ^= 0xFF;
    assert(decode_szm(copy, dst, "1.0.0", mf.pool()).error() == SzmError::NotAMemfile);
    copy[0] ^= 0xFF;

    // Newer format (format = 99)
    copy[4] = 99;
    copy[5] = 0;
    assert(decode_szm(copy, dst, "1.0.0", mf.pool()).error() == SzmError::NeedsNewerSloperina);

    // Older test build (format = 1)
    copy[4] = 1;
    assert(decode_szm(copy, dst, "1.0.0", mf.pool()).error() == SzmError::OldTestBuild);
    copy[4] = 2;

    // Wrong game version
    assert(decode_szm(copy, dst, "1.1.1", mf.pool()).error() == SzmError::WrongGameVersion);

    // Damaged CRC
    copy.back() ^= 0x01;
    assert(decode_szm(copy, dst, "1.0.0", mf.pool()).error() == SzmError::Damaged);
    copy.back() ^= 0x01;

    // CRC-valid but badly built: the body changed and its size and CRC put right after.
    const auto reseal = [](std::vector<u8>& f) {
      u16 head = 0;
      std::memcpy(&head, f.data() + 6, 2);
      const u32 body = static_cast<u32>(f.size() - head);
      std::memcpy(f.data() + 8, &body, 4);
      const u32 crc = szm_crc32({f.data() + head, body});
      std::memcpy(f.data() + 12, &crc, 4);
    };
    const auto section = [](std::vector<u8>& f, u32 tag, u32 size, std::span<const u8> bytes) {
      const u8* t = reinterpret_cast<const u8*>(&tag);
      const u8* n = reinterpret_cast<const u8*>(&size);
      f.insert(f.end(), t, t + 4);
      f.insert(f.end(), n, n + 4);
      f.insert(f.end(), bytes.begin(), bytes.end());
    };
    {  // a last section shorter than its size says
      std::vector<u8> bad = copy;
      const std::array<u8, 4> four{1, 2, 3, 4};
      section(bad, szm::kExtra, 1000, four);
      reseal(bad);
      assert(decode_szm(bad, dst, "1.0.0", mf.pool()).error() == SzmError::Damaged);
    }
    {  // a second game data section
      std::vector<u8> bad = copy;
      std::array<u8, 16> gd{};
      std::memcpy(gd.data(), &kGdSaveMagic, 4);
      section(bad, szm::kGameData, static_cast<u32>(gd.size()), gd);
      reseal(bad);
      assert(decode_szm(bad, dst, "1.0.0", mf.pool()).error() == SzmError::UnreadableGameData);
    }
    {  // the sections cut short (no room for a section's head) and no state
      u16 head = 0;
      std::memcpy(&head, copy.data() + 6, 2);
      std::vector<u8> bad(copy.begin(), copy.begin() + head);
      bad.push_back(0x47);
      reseal(bad);
      assert(decode_szm(bad, dst, "1.0.0", mf.pool()).error() == SzmError::Damaged);
    }
    // The file as encoded still decodes after all that.
    assert(decode_szm(copy, dst, "1.0.0", mf.pool()).has_value());

    // 4. SD folder browser & 5-slot export/import via FakeFileSystem.
    StrictFs fs;
    mf.slot_mut(0) = std::move(src);
    // No SD card: nothing is made, exported or listed.
    assert(!mf.make_folder("bosses", fs) && mf.list_files(fs) == 0);
    assert(!mf.export_named(0, "market_run", fs));
    assert(fs.mount());
    assert(mf.make_folder("bosses", fs));
    assert(!mf.make_folder("bosses", fs));  // already a folder here
    assert(mf.list_files(fs) == 1 && mf.folder_count() == 1);
    assert(mf.file_name(0) == "bosses");
    assert(mf.browse_into(0, fs));
    assert(mf.browsing() == "bosses");
    // The name is cleaned: leading spaces, bad characters, trailing dots and spaces.
    assert(mf.export_named(0, "  market:run. ", fs));
    assert(mf.list_files(fs) == 1 && mf.folder_count() == 0);
    assert(mf.file_name(0) == "market_run");
    // An existing file is never replaced.
    assert(!mf.export_named(0, "market_run", fs));
    assert(!mf.make_folder("..", fs));
    // .szm in any case is listed, sorted without regard to case.
    const std::array<u8, 4> junk{};
    assert(fs.fake.write_file(std::string(kSzmDir) + "/bosses/Ozone.SZM", junk).has_value());
    assert(mf.list_files(fs) == 2 && mf.file_name(1) == "Ozone");
    assert(mf.import_listed(0, 4, fs));
    assert(mf.slot(4).occupied && mf.slot(4).map == "Market_Child");
    assert(mf.delete_listed(0, fs));
    assert(mf.file_count() == 1);
    assert(mf.delete_folder(fs));
    assert(mf.browsing().empty());

    // Remote command checks.
    std::array<char, 128> out_buf{};
    StringSink out(out_buf);
    assert(mf.remote_memfile("slot 5", out));
    assert(out.view() == "5");
    out.clear();
    assert(mf.remote_memfile("fast off", out));
    assert(out.view() == "off" && !mf.fast_reload());
    out.clear();
    assert(mf.remote_memfile("clear 5", out));
    assert(!mf.slot(4).occupied);
    // a slot that isn't 1 to 5 is refused, not taken as the active one
    mf.set_active_slot(4);
    for (const char* bad : {"clear 0", "clear 6", "clear x", "clear 12", "load 7", "save 0", "slot 9"}) {
      out.clear();
      assert(!mf.remote_memfile(bad, out) && out.view().starts_with("err: "));
    }
    assert(mf.active_slot() == 4);
    out.clear();
    assert(!mf.remote_memfile("nonsense", out) && out.view().starts_with("err: usage"));

    mf.clear_slot(0);
    dst.clear();
  }

  // Every PoolBuf freed back to full capacity.
  assert(mf.pool().free_bytes() == initial_free);

  std::printf("test_memfile: all checks passed\n");
  return 0;
}
