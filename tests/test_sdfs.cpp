#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "fakes/fake_fs.hpp"
#include "fakes/fake_input.hpp"
#include "platform/fs.hpp"
#include "platform/input.hpp"

using namespace gz;
using namespace gz::platform;

int main() {
  // 1. Private SD path validation & mount routing ("ootgz:" and legacy "sd:" alias)
  char out[0x301];
  assert(validate_private_sd_path("ootgz:/sloperinaGZ/settings.ini", out));
  assert(std::strcmp(out, "/sloperinaGZ/settings.ini") == 0);
  assert(validate_private_sd_path("sd:/sloperinaGZ/settings.ini", out));
  assert(std::strcmp(out, "/sloperinaGZ/settings.ini") == 0);
  assert(validate_private_sd_path("ootgz:/ootgz/settings.ini", out));
  assert(std::strcmp(out, "/ootgz/settings.ini") == 0);
  assert(validate_private_sd_path("ootgz:/sloperinaGZ", out));
  assert(!validate_private_sd_path("ootgz:/atmosphere/config.ini", out));
  assert(!validate_private_sd_path("sd:/atmosphere/config.ini", out));
  assert(!validate_private_sd_path("ootgz:/sloperinaGZ/../secret", out));
  assert(!validate_private_sd_path("ootgz:/sloperinaGZ/.", out));
  assert(!validate_private_sd_path("ootgz:/sloperinaGZ//settings.ini", out));
  assert(!validate_private_sd_path("ootgz:/sloperinaGZ\\settings.ini", out));
  assert(!validate_private_sd_path("content:/Pack/Actor.pack", out));
  assert(!validate_private_sd_path("save:/slot0.sav", out));

  // Game mounts always route to SDK even when kaiHEN session is active.
  assert(route_sd_path("save:/caption.sav", true, out) == PathRoute::Sdk);
  assert(route_sd_path("content:/Pack/Bootup.pack", true, out) == PathRoute::Sdk);
  assert(route_sd_path("ootgz:/sloperinaGZ/log.txt", true, out) == PathRoute::PrivateSd);
  assert(route_sd_path("ootgz:/atmosphere/foo", true, out) == PathRoute::Rejected);
  assert(route_sd_path("ootgz:/sloperinaGZ/log.txt", false, out) == PathRoute::Sdk);

  // 2. One-shot & streaming ScopedFile operations via FakeFileSystem
  test::FakeFileSystem fs;
  assert(fs.mount() && fs.is_mounted());
  assert(fs.create_dir("ootgz:/sloperinaGZ").has_value());
  assert(fs.create_dir("ootgz:/sloperinaGZ/save-backups").has_value());

  const u8 payload[4] = {1, 2, 3, 4};
  assert(fs.write_file("ootgz:/sloperinaGZ/test.bin", payload).has_value());
  u8 got[8]{};
  auto n = fs.read_file("ootgz:/sloperinaGZ/test.bin", got);
  assert(n.has_value() && *n == 4 && got[3] == 4);

  {
    assert(fs.create_file("ootgz:/sloperinaGZ/stream.bin", 0).has_value());
    auto sf = fs.open_scoped_file("ootgz:/sloperinaGZ/stream.bin",
                                  OpenMode::Read | OpenMode::Write | OpenMode::AllowAppend);
    assert(sf.has_value() && static_cast<bool>(*sf));
    assert(fs.open_file_count() == 1);

    const std::array<u8, 4> chunk1 = {'A', 'B', 'C', 'D'};
    const std::array<u8, 4> chunk2 = {'E', 'F', 'G', 'H'};
    assert(sf->write_at(0, chunk1, false).has_value());
    assert(sf->write_at(4, chunk2, true).has_value());
    auto sz = sf->size();
    assert(sz.has_value() && *sz == 8);

    std::array<u8, 4> mid{};
    auto rd = sf->read_at(2, mid);
    assert(rd.has_value() && *rd == 4);
    assert(std::memcmp(mid.data(), "CDEF", 4) == 0);
  }
  assert(fs.open_file_count() == 0);

  // 3. Directory enumeration via ScopedDir + delete_tree
  assert(fs.write_file("ootgz:/sloperinaGZ/save-backups/a.sav", payload).has_value());
  assert(fs.write_file("ootgz:/sloperinaGZ/save-backups/b.sav", payload).has_value());
  assert(fs.create_dir("ootgz:/sloperinaGZ/save-backups/sub").has_value());
  {
    auto sd = fs.open_scoped_dir("ootgz:/sloperinaGZ/save-backups", OpenDirMode::All);
    assert(sd.has_value() && static_cast<bool>(*sd));
    assert(fs.open_dir_count() == 1);
    std::array<DirEntry, 2> batch{};
    usize total = 0;
    bool saw_a = false, saw_b = false, saw_sub = false;
    while (true) {
      auto c = sd->read(batch);
      assert(c.has_value());
      if (*c == 0)
        break;
      for (usize i = 0; i < *c; ++i) {
        ++total;
        if (batch[i].name_view() == "a.sav" && batch[i].type == DirEntryType::File &&
            batch[i].size == 4)
          saw_a = true;
        if (batch[i].name_view() == "b.sav" && batch[i].type == DirEntryType::File)
          saw_b = true;
        if (batch[i].name_view() == "sub" && batch[i].type == DirEntryType::Directory)
          saw_sub = true;
      }
    }
    assert(total == 3 && saw_a && saw_b && saw_sub);
  }
  assert(fs.open_dir_count() == 0);

  assert(fs.can_delete_tree());
  assert(fs.delete_tree("ootgz:/sloperinaGZ/save-backups").has_value());
  assert(!fs.exists("ootgz:/sloperinaGZ/save-backups/a.sav"));
  assert(!fs.exists("ootgz:/sloperinaGZ/save-backups/sub"));

  assert(fs.delete_file("ootgz:/sloperinaGZ/test.bin").has_value());
  assert(!fs.read_file("ootgz:/sloperinaGZ/test.bin", got).has_value());

  // 4. Layered InputArbitrator precedence checks
  {
    nn::hid::NpadFullKeyState st{};
    st.buttons = 0x105u;  // A + X + ZL
    st.lx = 1000;
    st.ly = -2000;
    st.rx = 3000;
    st.ry = -4000;

    InputArbitrator arb{};
    arb.force_active = true;
    arb.force_buttons = 0x40u;  // L
    arb.force_sticks = {.left = true, .right = false, .values = {555, 666, 0, 0}};
    arb.hide_from_game = 0x40u;  // hide L (e.g. levitate)
    arb.remote_active = true;
    arb.remote_buttons = 0x40u | 0x02u;  // script presses L + B (applied after hide_from_game)
    arb.remote_sticks = {.left = false, .right = true, .values = {0, 0, 777, 888}};
    arb.title_buttons = 0x08u;  // Y

    filter_npad_states(arb, &st, 1);
    assert(st.buttons == (0x105u | 0x40u | 0x02u | 0x08u));
    assert(st.lx == 555 && st.ly == 666);
    assert(st.rx == 777 && st.ry == 888);

    // Blocking zeroes sticks and exposes ONLY title_buttons.
    arb.block_game = true;
    filter_npad_states(arb, &st, 1);
    assert(st.buttons == 0x08u);
    assert(st.lx == 0 && st.ly == 0 && st.rx == 0 && st.ry == 0);
  }

  std::printf("test_sdfs: all checks passed\n");
  return 0;
}
