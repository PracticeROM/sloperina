// Host tests for game_patch stored Zstd frames, the kept-copy memory search, and full 4x4 LDR ASTC
// block decoding.
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

#include "game/astc.hpp"
#include "fakes/fake_svc.hpp"
#include "game/game_patch.hpp"

using namespace gz;
using namespace gz::game;

namespace {

void test_stored_frame() {
  // Empty input -> 1 stored block with last=1, size=0.
  auto empty_frame = game_patch_stored_frame({});
  assert(empty_frame);
  assert(empty_frame.size() == 4 + 1 + 8 + 3);
  const u8* ef = empty_frame.data();
  assert(ef[0] == 0x28 && ef[1] == 0xB5 && ef[2] == 0x2F && ef[3] == 0xFD);
  assert(ef[4] == 0xE0);
  assert((ef[13] & 1u) == 1u);

  // Small payload -> single stored block.
  const std::array<u8, 6> hello = {'H', 'y', 'r', 'u', 'l', 'e'};
  auto small_frame = game_patch_stored_frame(hello);
  assert(small_frame);
  assert(small_frame.size() == 4 + 1 + 8 + 3 + 6);
  const u8* sf = small_frame.data();
  const u32 hdr = static_cast<u32>(sf[13]) | (static_cast<u32>(sf[14]) << 8) |
                  (static_cast<u32>(sf[15]) << 16);
  assert((hdr & 1u) == 1u);
  assert(((hdr >> 1) & 3u) == 0u);  // stored block
  assert((hdr >> 3) == 6u);
  assert(std::memcmp(sf + 16, hello.data(), 6) == 0);

  // Multi-block payload (> 128 KiB) -> 2 stored blocks.
  std::array<u8, 130 * 1024> big{};
  for (usize i = 0; i < big.size(); ++i)
    big[i] = static_cast<u8>(i & 0xFFu);
  auto big_frame = game_patch_stored_frame(big);
  assert(big_frame);
  assert(big_frame.size() == 4 + 1 + 8 + 2 * 3 + big.size());
  const u8* bf = big_frame.data();
  const u32 h0 = static_cast<u32>(bf[13]) | (static_cast<u32>(bf[14]) << 8) |
                 (static_cast<u32>(bf[15]) << 16);
  assert((h0 & 1u) == 0u);  // not last block
  assert((h0 >> 3) == 128 * 1024);
}

void test_astc_decode() {
  // 1. Void-extent solid color block (R=0x11, G=0x22, B=0x33, A=0xFF).
  std::array<u8, 16> void_blk{};
  void_blk[0] = 0xFC;
  void_blk[1] = 0xFD;  // bit 0 = 1 (LDR void extent), bit 1 = 0
  void_blk[9] = 0x11;
  void_blk[11] = 0x22;
  void_blk[13] = 0x33;
  void_blk[15] = 0xFF;

  std::array<u8, 64> rgba{};
  assert(astc_decode_block_4x4(void_blk, rgba));
  for (usize i = 0; i < 16; ++i) {
    assert(rgba[i * 4 + 0] == 0x11);
    assert(rgba[i * 4 + 1] == 0x22);
    assert(rgba[i * 4 + 2] == 0x33);
    assert(rgba[i * 4 + 3] == 0xFF);
  }

  // 2. Reserved / invalid block returns false and fills error magenta (255, 0, 255, 255).
  std::array<u8, 16> bad_blk{};
  assert(!astc_decode_block_4x4(bad_blk, rgba));
  assert(rgba[0] == 255 && rgba[1] == 0 && rgba[2] == 255 && rgba[3] == 255);
}

constexpr u32 kAnchor = 0x5A6B7C8Du;

// Sets the word after each anchor in the window to 1 (on) or 0 (off).
i32 fix_flag(const GamePatch&, std::span<u8> data, bool on) noexcept {
  i32 changes = 0;
  for (usize i = 0; i + 8 <= data.size(); i += 4) {
    u32 w = 0;
    std::memcpy(&w, data.data() + i, 4);
    if (w != kAnchor)
      continue;
    const u32 want = on ? 1u : 0u;
    u32 cur = 0;
    std::memcpy(&cur, data.data() + i + 4, 4);
    if (cur != want) {
      std::memcpy(data.data() + i + 4, &want, 4);
      ++changes;
    }
  }
  return changes;
}

u32 word_at(const u8* base, usize off) {
  u32 w = 0;
  std::memcpy(&w, base + off, 4);
  return w;
}

void put_anchor(u8* base, usize off) { std::memcpy(base + off, &kAnchor, 4); }

void run_search() {
  for (int i = 0; i < 100 && game_patch_searching(); ++i)
    game_patch_frame();
  assert(!game_patch_searching());
}

void test_kept_copy_search() {
  // Three regions: read-write, read-only, read-write.
  alignas(4096) static std::array<u8, 4096> mem{};
  u8* m = mem.data();
  auto& svc = test::fake_svc();
  svc.reset();
  svc.add_region(m, 1024, 3);
  svc.add_region(m + 1024, 1024, 1);
  svc.add_region(m + 2048, 2048, 3);
  svc.set_info(12, reinterpret_cast<u64>(m));
  svc.set_info(13, mem.size());

  put_anchor(m, 8);            // window clamps at the region start
  put_anchor(m, 1024 + 64);    // read-only: left alone
  put_anchor(m, 2048 + 516);   // in the upper half of a u64

  static GamePatch patch{};
  patch.file = "content:/test.bin";
  patch.fix = &fix_flag;
  patch.anchor = kAnchor;
  patch.before = 16;
  patch.after = 16;
  assert(game_patch_add(&patch));

  // Not read yet: no search.
  game_patch_set(&patch, true);
  assert(!game_patch_searching());
  assert(word_at(m, 12) == 0);

  patch.on = false;
  patch.read = true;
  game_patch_set(&patch, true);
  assert(game_patch_searching());
  run_search();
  assert(word_at(m, 12) == 1);
  assert(word_at(m, 1024 + 68) == 0);
  assert(word_at(m, 2048 + 520) == 1);
  usize known = 0;
  for (uptr k : patch.known)
    known += k != 0;
  assert(known == 2);

  // Turning it off fixes the known copies at once, then searches again.
  game_patch_set(&patch, false);
  assert(word_at(m, 12) == 0);
  assert(word_at(m, 2048 + 520) == 0);
  run_search();

  // A region over max_region is skipped.
  patch.max_region = 1024;
  patch.known = {};
  game_patch_set(&patch, true);
  run_search();
  assert(word_at(m, 12) == 1);
  assert(word_at(m, 2048 + 520) == 0);

  // A known copy that is no longer writable is dropped.
  svc.regions[0].perm = 1;
  game_patch_set(&patch, false);
  assert(word_at(m, 12) == 1);
  run_search();
  for (uptr k : patch.known)
    assert(k == 0);

  svc.reset();
}

}  // namespace

int main() {
  test_stored_frame();
  test_astc_decode();
  test_kept_copy_search();
  std::printf("test_gamepatch: all checks passed\n");
  return 0;
}
