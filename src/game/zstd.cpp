#include "game/zstd.hpp"

#include <array>
#include <utility>

#include "core/jump.hpp"
#include "platform/libc_imports.hpp"

extern "C" {
#include "third_party/zstd_decompress.h"
}

namespace {

constexpr gz::usize kMaxTracked = 256;
constexpr gz::usize kAlign = 16;

constinit std::array<void*, kMaxTracked> g_allocs{};
constinit gz::usize g_alloc_count = 0;
constinit gz_jump_buf_t g_jmp{};
constinit bool g_jmp_active = false;

void free_all_tracked() noexcept {
  for (gz::usize i = 0; i < g_alloc_count; ++i) {
    if (g_allocs[i]) {
      free(g_allocs[i]);
      g_allocs[i] = nullptr;
    }
  }
  g_alloc_count = 0;
}

}  // namespace

extern "C" {

[[noreturn]] void zstd_shim_fail(const char* /*why*/) {
  if (g_jmp_active)
    GZ_JUMP_BACK(g_jmp);
  __builtin_trap();
}

void* zstd_shim_alloc(std::size_t size) {
  if (size == 0)
    size = 1;
  const std::size_t rounded = (size + kAlign - 1u) & ~(kAlign - 1u);
  void* p = aligned_alloc(kAlign, rounded);
  if (!p)
    zstd_shim_fail("oom");
  if (g_alloc_count < kMaxTracked)
    g_allocs[g_alloc_count++] = p;
  return p;
}

void* zstd_shim_calloc(std::size_t count, std::size_t size) {
  const std::size_t total = count * size;
  void* p = zstd_shim_alloc(total);
  memset(p, 0, total);
  return p;
}

void zstd_shim_free(void* p) {
  if (!p)
    return;
  for (gz::usize i = 0; i < g_alloc_count; ++i) {
    if (g_allocs[i] == p) {
      g_allocs[i] = g_allocs[--g_alloc_count];
      g_allocs[g_alloc_count] = nullptr;
      break;
    }
  }
  free(p);
}

}  // extern "C"

namespace gz::game {

namespace {

// Runs a zstd library call: the shim's zstd_shim_fail() jumps back here (giving `on_fail`), and
// every allocation the call made and didn't hand over is freed afterwards, either way.
template <typename R, typename Fn>
R zstd_guarded(R on_fail, Fn&& fn) noexcept {
  g_alloc_count = 0;
  g_jmp_active = true;
  const ScopeExit cleanup([]() noexcept {
    g_jmp_active = false;
    free_all_tracked();
  });
  if (GZ_JUMP_SET(g_jmp) != 0)
    return on_fail;
  return fn();
}

}  // namespace

ZstdDict ZstdDict::load(std::span<const u8> data) noexcept {
  if (data.empty())
    return {};
  return zstd_guarded(ZstdDict{}, [&]() noexcept {
    dictionary_t* d = create_dictionary();
    parse_dictionary(d, data.data(), data.size());
    g_alloc_count = 0;  // the dictionary owns its allocations now
    return ZstdDict(d);
  });
}

void ZstdDict::reset() noexcept {
  if (dict_) {
    free_dictionary(dict_);
    dict_ = nullptr;
  }
}

GameBuf zstd_decompress(std::span<const u8> src, const ZstdDict* dict) noexcept {
  if (src.empty())
    return {};

  return zstd_guarded(GameBuf{}, [&]() noexcept -> GameBuf {
    const usize cap = ZSTD_get_decompressed_size(src.data(), src.size());
    if (cap == 0 || cap == static_cast<usize>(-1) || cap > (64u << 20))
      return {};
    GameBuf dst = GameBuf::alloc(cap, kAlign);
    if (!dst)
      return {};
    const usize written =
        (dict && *dict)
            ? ZSTD_decompress_with_dict(dst.data(), cap, src.data(), src.size(), dict->raw())
            : ZSTD_decompress(dst.data(), cap, src.data(), src.size());
    return written != 0 ? std::move(dst) : GameBuf{};
  });
}

GameBuf zstd_decompress(std::span<const u8> src, std::span<const u8> dict) noexcept {
  if (dict.empty())
    return zstd_decompress(src, static_cast<const ZstdDict*>(nullptr));
  ZstdDict parsed = ZstdDict::load(dict);
  if (!parsed)
    return {};
  return zstd_decompress(src, &parsed);
}

}  // namespace gz::game
