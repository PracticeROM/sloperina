#pragma once

#include <array>
#include <bit>
#include <optional>
#include <span>
#include <string_view>

#include "core/types.hpp"

namespace gz {

// MurmurHash3_x86_32 (seed 0), matching OoT Switch 2 GameData field hashes.
constexpr u32 murmur3(std::string_view key, u32 seed = 0) noexcept {
  constexpr u32 c1 = 0xCC9E2D51u;
  constexpr u32 c2 = 0x1B873593u;

  u32 h1 = seed;
  const usize len = key.size();
  const usize nblocks = len / 4;

  for (usize i = 0; i < nblocks; ++i) {
    const usize base = i * 4;
    u32 k1 = static_cast<u32>(static_cast<u8>(key[base])) |
             (static_cast<u32>(static_cast<u8>(key[base + 1])) << 8) |
             (static_cast<u32>(static_cast<u8>(key[base + 2])) << 16) |
             (static_cast<u32>(static_cast<u8>(key[base + 3])) << 24);
    k1 *= c1;
    k1 = std::rotl(k1, 15);
    k1 *= c2;

    h1 ^= k1;
    h1 = std::rotl(h1, 13);
    h1 = h1 * 5u + 0xE6546B64u;
  }

  u32 k1 = 0;
  const usize tail = nblocks * 4;
  switch (len & 3u) {
    case 3:
      k1 ^= static_cast<u32>(static_cast<u8>(key[tail + 2])) << 16;
      [[fallthrough]];
    case 2:
      k1 ^= static_cast<u32>(static_cast<u8>(key[tail + 1])) << 8;
      [[fallthrough]];
    case 1:
      k1 ^= static_cast<u32>(static_cast<u8>(key[tail]));
      k1 *= c1;
      k1 = std::rotl(k1, 15);
      k1 *= c2;
      h1 ^= k1;
      break;
    default:
      break;
  }

  h1 ^= static_cast<u32>(len);
  h1 ^= h1 >> 16;
  h1 *= 0x85EBCA6Bu;
  h1 ^= h1 >> 13;
  h1 *= 0xC2B2AE35u;
  h1 ^= h1 >> 16;
  return h1;
}

// Compile-time hash of a GameData / engine name: "Sequence_CurrentBanc"_mmh3.
consteval u32 operator""_mmh3(const char* s, usize n) noexcept { return murmur3({s, n}); }

// A name with its compile-time hash, for tables that must map game hashes back to names.
struct NamedHash {
  u32 hash = 0;
  std::string_view name{};
};

template <usize N>
consteval std::array<NamedHash, N> make_named_hashes(std::array<std::string_view, N> names) {
  std::array<NamedHash, N> out{};
  for (usize i = 0; i < N; ++i)
    out[i] = {murmur3(names[i]), names[i]};
  return out;
}

constexpr std::optional<std::string_view> find_named_hash(std::span<const NamedHash> table,
                                                          u32 hash) noexcept {
  for (const NamedHash& e : table) {
    if (e.hash == hash)
      return e.name;
  }
  return std::nullopt;
}

static_assert(murmur3("SimpleIntForMessage3") == 0xE670579Au);
static_assert("Sequence_CurrentBanc"_mmh3 == 0x1D6189DAu);
static_assert(murmur3("Sequence_CurrentBanc") == 0x1D6189DAu);

}  // namespace gz
