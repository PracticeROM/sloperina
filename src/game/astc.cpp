// Full ASTC 4x4 LDR block decoder (MIT License, adapted from K0lb3 texture2ddecoder).
#include "game/astc.hpp"

#include <algorithm>
#include <array>

namespace gz::game {

namespace {

constexpr std::array<u8, 16> kWeightTq = {0, 0, 0, 3, 0, 5, 3, 0, 0, 0, 5, 3, 0, 5, 3, 0};
constexpr std::array<u8, 16> kWeightBits = {0, 0, 1, 0, 2, 0, 1, 3, 0, 0, 1, 2, 4, 2, 3, 5};
constexpr std::array<u8, 19> kCemTq = {0, 3, 5, 0, 3, 5, 0, 3, 5, 0, 3, 5, 0, 3, 5, 0, 3, 0, 0};
constexpr std::array<u8, 19> kCemBits = {8, 6, 5, 7, 5, 4, 6, 4, 3, 5, 3, 2, 4, 2, 1, 3, 1, 2, 1};

struct BlockData {
  int width = 0;
  int height = 0;
  int parts = 0;
  int dual = 0;
  int plane = 0;
  int weight_range = 0;
  int weight_num = 0;
  std::array<int, 4> cem{};
  int cem_range = -1;
  int values = 0;
  std::array<std::array<int, 8>, 4> endpoints{};
  std::array<std::array<int, 2>, 16> weights{};
  std::array<int, 16> partition{};
};

struct SeqVal {
  int bits = 0;
  int nonbits = 0;
};

u64 bits_at(const u64 v[2], int bit, int len) noexcept {
  if (len <= 0)
    return 0;
  u64 r = 0;
  if (bit >= 64)
    r = v[1] >> (bit - 64);
  else if (bit <= 0)
    r = v[0] << -bit;
  else if (bit + len <= 64)
    r = v[0] >> bit;
  else
    r = (v[0] >> bit) | (v[1] << (64 - bit));
  return len >= 64 ? r : (r & ((1ull << len) - 1ull));
}

u64 reverse_bits(u64 d, int len) noexcept {
  u64 r = 0;
  for (int i = 0; i < len; ++i)
    r = (r << 1) | ((d >> i) & 1ull);
  return r;
}

constexpr int clamp255(int n) noexcept { return std::clamp(n, 0, 255); }

void trits_of(unsigned T, int t[5]) noexcept {
  unsigned C = 0;
  if (((T >> 2) & 7u) == 7u) {
    C = (((T >> 5) & 7u) << 2) | (T & 3u);
    t[4] = 2;
    t[3] = 2;
  } else {
    C = T & 0x1Fu;
    if (((T >> 5) & 3u) == 3u) {
      t[4] = 2;
      t[3] = static_cast<int>((T >> 7) & 1u);
    } else {
      t[4] = static_cast<int>((T >> 7) & 1u);
      t[3] = static_cast<int>((T >> 5) & 3u);
    }
  }
  if ((C & 3u) == 3u) {
    t[2] = 2;
    t[1] = static_cast<int>((C >> 4) & 1u);
    t[0] = static_cast<int>((((C >> 3) & 1u) << 1) | (((C >> 2) & 1u) & ~(C >> 3) & 1u));
  } else if (((C >> 2) & 3u) == 3u) {
    t[2] = 2;
    t[1] = 2;
    t[0] = static_cast<int>(C & 3u);
  } else {
    t[2] = static_cast<int>((C >> 4) & 1u);
    t[1] = static_cast<int>((C >> 2) & 3u);
    t[0] = static_cast<int>((((C >> 1) & 1u) << 1) | ((C & 1u) & ~(C >> 1) & 1u));
  }
}

void quints_of(unsigned Q, int q[3]) noexcept {
  if (((Q >> 1) & 3u) == 3u && ((Q >> 5) & 3u) == 0u) {
    const unsigned q0 = Q & 1u;
    q[2] = static_cast<int>((q0 << 2) | ((((Q >> 4) & 1u) & ~q0 & 1u) << 1) |
                            (((Q >> 3) & 1u) & ~q0 & 1u));
    q[1] = 4;
    q[0] = 4;
    return;
  }
  unsigned C = 0;
  if (((Q >> 1) & 3u) == 3u) {
    q[2] = 4;
    C = (((Q >> 3) & 3u) << 3) | ((~(Q >> 5) & 3u) << 1) | (Q & 1u);
  } else {
    q[2] = static_cast<int>((Q >> 5) & 3u);
    C = Q & 0x1Fu;
  }
  if ((C & 7u) == 5u) {
    q[1] = 4;
    q[0] = static_cast<int>((C >> 3) & 3u);
  } else {
    q[1] = static_cast<int>((C >> 3) & 3u);
    q[0] = static_cast<int>(C & 7u);
  }
}

void read_seq(const u64 v[2], int at, int tq, int b, int count, bool reversed,
              SeqVal* out) noexcept {
  int n = 0;
  const int mask = (1 << b) - 1;
  if (tq == 3 || tq == 5) {
    const int per = (tq == 3) ? 5 : 3;
    const int size = (tq == 3) ? (8 + 5 * b) : (7 + 3 * b);
    const int blocks = (count + per - 1) / per;
    const int last = (count + per - 1) % per + 1;
    const int last_size = (size * last + per - 1) / per;
    constexpr int kShiftsT[5] = {0, 2, 4, 5, 7};
    constexpr int kShiftsQ[3] = {0, 3, 5};
    for (int i = 0, p = at; i < blocks; ++i) {
      const int now = (i < blocks - 1) ? size : last_size;
      const u64 d = reversed ? reverse_bits(bits_at(v, p - now, now), now) : bits_at(v, p, now);
      p += reversed ? -size : size;
      int tq_v[5]{};
      if (tq == 3) {
        trits_of(static_cast<unsigned>(((d >> b) & 3u) | ((d >> (b * 2)) & 0xCu) |
                                       ((d >> (b * 3)) & 0x10u) | ((d >> (b * 4)) & 0x60u) |
                                       ((d >> (b * 5)) & 0x80u)),
                 tq_v);
      } else {
        quints_of(static_cast<unsigned>(((d >> b) & 7u) | ((d >> (b * 2)) & 0x18u) |
                                        ((d >> (b * 3)) & 0x60u)),
                  tq_v);
      }
      for (int j = 0; j < per && n < count; ++j, ++n) {
        const int sh = (tq == 3 ? kShiftsT[j] : kShiftsQ[j]) + b * j;
        out[n] = SeqVal{static_cast<int>((d >> sh) & static_cast<u64>(mask)), tq_v[j]};
      }
    }
  } else if (reversed) {
    for (int p = at - b; n < count; ++n, p -= b)
      out[n] = SeqVal{static_cast<int>(reverse_bits(bits_at(v, p, b), b)), 0};
  } else {
    for (int p = at; n < count; ++n, p += b)
      out[n] = SeqVal{static_cast<int>(bits_at(v, p, b)), 0};
  }
}

int seq_bits(int tq, int b, int n) noexcept {
  return n * b + (tq == 3 ? (n * 8 + 4) / 5 : (tq == 5 ? (n * 7 + 2) / 3 : 0));
}

bool block_params(std::span<const u8, 16> buf, const u64 v[2], BlockData& bd) noexcept {
  const unsigned mode = static_cast<unsigned>(buf[0]) | (static_cast<unsigned>(buf[1]) << 8);
  bd.dual = (buf[1] & 4u) != 0 ? 1 : 0;
  bd.weight_range = ((buf[0] >> 4) & 1) | ((buf[1] << 2) & 8);
  if (buf[0] & 3u) {
    bd.weight_range |= (buf[0] << 1) & 6;
    switch (buf[0] & 0xCu) {
      case 0:
        bd.width = static_cast<int>((mode >> 7) & 3u) + 4;
        bd.height = ((buf[0] >> 5) & 3) + 2;
        break;
      case 4:
        bd.width = static_cast<int>((mode >> 7) & 3u) + 8;
        bd.height = ((buf[0] >> 5) & 3) + 2;
        break;
      case 8:
        bd.width = ((buf[0] >> 5) & 3) + 2;
        bd.height = static_cast<int>((mode >> 7) & 3u) + 8;
        break;
      default:
        if (buf[1] & 1u) {
          bd.width = ((buf[0] >> 7) & 1) + 2;
          bd.height = ((buf[0] >> 5) & 3) + 2;
        } else {
          bd.width = ((buf[0] >> 5) & 3) + 2;
          bd.height = ((buf[0] >> 7) & 1) + 6;
        }
        break;
    }
  } else {
    bd.weight_range |= (buf[0] >> 1) & 6;
    switch (mode & 0x180u) {
      case 0:
        bd.width = 12;
        bd.height = ((buf[0] >> 5) & 3) + 2;
        break;
      case 0x80:
        bd.width = ((buf[0] >> 5) & 3) + 2;
        bd.height = 12;
        break;
      case 0x100:
        bd.width = ((buf[0] >> 5) & 3) + 6;
        bd.height = ((buf[1] >> 1) & 3) + 6;
        bd.dual = 0;
        bd.weight_range &= 7;
        break;
      default:
        bd.width = (buf[0] & 0x20u) ? 10 : 6;
        bd.height = (buf[0] & 0x20u) ? 6 : 10;
        break;
    }
  }
  if (bd.width > 4 || bd.height > 4)
    return false;
  bd.parts = ((buf[1] >> 3) & 3) + 1;
  bd.weight_num = bd.width * bd.height * (bd.dual ? 2 : 1);
  const int wbits =
      seq_bits(kWeightTq[bd.weight_range], kWeightBits[bd.weight_range], bd.weight_num);
  int config = 0;
  int cem_base = 0;
  if (bd.parts == 1) {
    bd.cem[0] = static_cast<int>(((buf[1] | (static_cast<unsigned>(buf[2]) << 8)) >> 5) & 0xFu);
    config = 17;
  } else {
    cem_base = static_cast<int>(((buf[2] | (static_cast<unsigned>(buf[3]) << 8)) >> 7) & 3u);
    if (cem_base == 0) {
      for (int i = 0; i < bd.parts; ++i)
        bd.cem[i] = (buf[3] >> 1) & 0xF;
      config = 29;
    } else {
      for (int i = 0; i < bd.parts; ++i)
        bd.cem[i] = (((buf[3] >> (i + 1)) & 1) + cem_base - 1) << 2;
      switch (bd.parts) {
        case 2:
          bd.cem[0] |= (buf[3] >> 3) & 3;
          bd.cem[1] |= static_cast<int>(bits_at(v, 126 - wbits, 2));
          break;
        case 3:
          bd.cem[0] |= (buf[3] >> 4) & 1;
          bd.cem[0] |= static_cast<int>(bits_at(v, 122 - wbits, 2)) & 2;
          bd.cem[1] |= static_cast<int>(bits_at(v, 124 - wbits, 2));
          bd.cem[2] |= static_cast<int>(bits_at(v, 126 - wbits, 2));
          break;
        default:
          for (int i = 0; i < 4; ++i)
            bd.cem[i] |= static_cast<int>(bits_at(v, 120 + i * 2 - wbits, 2));
          break;
      }
      config = 25 + bd.parts * 3;
    }
  }
  if (bd.dual) {
    config += 2;
    bd.plane = static_cast<int>(bits_at(v, cem_base ? (130 - wbits - bd.parts * 3) : (126 - wbits), 2));
  }
  const int remain = 128 - config - wbits;
  bd.values = 0;
  for (int i = 0; i < bd.parts; ++i)
    bd.values += ((bd.cem[i] >> 1) & 6) + 2;
  if (remain < 0 || bd.values > 32)
    return false;
  bd.cem_range = -1;
  for (int i = 0; i < 19; ++i) {
    if (seq_bits(kCemTq[i], kCemBits[i], bd.values) <= remain) {
      bd.cem_range = i;
      break;
    }
  }
  return bd.cem_range >= 0;
}

void transfer_signed(int& a, int& b) noexcept {
  b = (b >> 1) | (a & 0x80);
  a = (a >> 1) & 0x3F;
  if (a & 0x20)
    a -= 0x40;
}

void set_ends(std::array<int, 8>& e, int r1, int g1, int b1, int a1, int r2, int g2, int b2, int a2,
              bool blue, bool clamp) noexcept {
  std::array<int, 8> v = {r1, g1, b1, a1, r2, g2, b2, a2};
  if (blue) {
    v[0] = (r1 + b1) >> 1;
    v[1] = (g1 + b1) >> 1;
    v[4] = (r2 + b2) >> 1;
    v[5] = (g2 + b2) >> 1;
  }
  for (usize i = 0; i < 8; ++i)
    e[i] = clamp ? clamp255(v[i]) : v[i];
}

void decode_endpoints(const u64 v64[2], BlockData& bd) noexcept {
  constexpr int kTritC[7] = {0, 204, 93, 44, 22, 11, 5};
  constexpr int kQuintC[6] = {0, 113, 54, 26, 13, 6};
  std::array<SeqVal, 32> seq{};
  std::array<int, 32> ev{};
  const int tq = kCemTq[bd.cem_range];
  const int b = kCemBits[bd.cem_range];
  read_seq(v64, bd.parts == 1 ? 17 : 29, tq, b, bd.values, false, seq.data());
  for (int i = 0; i < bd.values; ++i) {
    const int bits = seq[i].bits;
    if (tq == 3 || tq == 5) {
      const int a = (bits & 1) * 0x1FF;
      const int x = bits >> 1;
      int bb = 0;
      if (tq == 3) {
        switch (b) {
          case 2: bb = 0x116 * x; break;
          case 3: bb = (x << 7) | (x << 2) | x; break;
          case 4: bb = (x << 6) | x; break;
          case 5: bb = (x << 5) | (x >> 2); break;
          case 6: bb = (x << 4) | (x >> 4); break;
        }
      } else {
        switch (b) {
          case 2: bb = 0x10C * x; break;
          case 3: bb = (x << 7) | (x << 1) | (x >> 1); break;
          case 4: bb = (x << 6) | (x >> 1); break;
          case 5: bb = (x << 5) | (x >> 3); break;
        }
      }
      const int c = (tq == 3) ? kTritC[b] : kQuintC[b];
      ev[i] = (a & 0x80) | (((seq[i].nonbits * c + bb) ^ a) >> 2);
    } else {
      int r = 0;
      for (int s = 8 - b; s > -b; s -= b)
        r |= (s >= 0) ? (bits << s) : (bits >> -s);
      ev[i] = (b == 1) ? (bits * 0xFF) : (r & 0xFF);
    }
  }
  int* v = ev.data();
  for (int p = 0; p < bd.parts; v += (bd.cem[p] / 4 + 1) * 2, ++p) {
    auto& e = bd.endpoints[p];
    switch (bd.cem[p]) {
      case 0:
        set_ends(e, v[0], v[0], v[0], 255, v[1], v[1], v[1], 255, false, false);
        break;
      case 1: {
        const int l0 = (v[0] >> 2) | (v[1] & 0xC0);
        const int l1 = clamp255(l0 + (v[1] & 0x3F));
        set_ends(e, l0, l0, l0, 255, l1, l1, l1, 255, false, false);
        break;
      }
      case 4:
        set_ends(e, v[0], v[0], v[0], v[2], v[1], v[1], v[1], v[3], false, false);
        break;
      case 5:
        transfer_signed(v[1], v[0]);
        transfer_signed(v[3], v[2]);
        v[1] += v[0];
        set_ends(e, v[0], v[0], v[0], v[2], v[1], v[1], v[1], v[2] + v[3], false, true);
        break;
      case 6:
        set_ends(e, (v[0] * v[3]) >> 8, (v[1] * v[3]) >> 8, (v[2] * v[3]) >> 8, 255, v[0], v[1],
                 v[2], 255, false, false);
        break;
      case 8:
        if (v[0] + v[2] + v[4] <= v[1] + v[3] + v[5])
          set_ends(e, v[0], v[2], v[4], 255, v[1], v[3], v[5], 255, false, false);
        else
          set_ends(e, v[1], v[3], v[5], 255, v[0], v[2], v[4], 255, true, false);
        break;
      case 9:
        transfer_signed(v[1], v[0]);
        transfer_signed(v[3], v[2]);
        transfer_signed(v[5], v[4]);
        if (v[1] + v[3] + v[5] >= 0)
          set_ends(e, v[0], v[2], v[4], 255, v[0] + v[1], v[2] + v[3], v[4] + v[5], 255, false,
                   true);
        else
          set_ends(e, v[0] + v[1], v[2] + v[3], v[4] + v[5], 255, v[0], v[2], v[4], 255, true,
                   true);
        break;
      case 10:
        set_ends(e, (v[0] * v[3]) >> 8, (v[1] * v[3]) >> 8, (v[2] * v[3]) >> 8, v[4], v[0], v[1],
                 v[2], v[5], false, false);
        break;
      case 12:
        if (v[0] + v[2] + v[4] <= v[1] + v[3] + v[5])
          set_ends(e, v[0], v[2], v[4], v[6], v[1], v[3], v[5], v[7], false, false);
        else
          set_ends(e, v[1], v[3], v[5], v[7], v[0], v[2], v[4], v[6], true, false);
        break;
      case 13:
        transfer_signed(v[1], v[0]);
        transfer_signed(v[3], v[2]);
        transfer_signed(v[5], v[4]);
        transfer_signed(v[7], v[6]);
        if (v[1] + v[3] + v[5] >= 0)
          set_ends(e, v[0], v[2], v[4], v[6], v[0] + v[1], v[2] + v[3], v[4] + v[5], v[6] + v[7],
                   false, true);
        else
          set_ends(e, v[0] + v[1], v[2] + v[3], v[4] + v[5], v[6] + v[7], v[0], v[2], v[4], v[6],
                   true, true);
        break;
      default:
        set_ends(e, 255, 0, 255, 255, 255, 0, 255, 255, false, false);
        break;
    }
  }
}

void decode_weights(const u64 v[2], BlockData& bd) noexcept {
  std::array<SeqVal, 64> seq{};
  std::array<int, 72> wv{};
  const int tq = kWeightTq[bd.weight_range];
  const int b = kWeightBits[bd.weight_range];
  const int n = bd.weight_num;
  read_seq(v, 128, tq, b, n, true, seq.data());
  for (int i = 0; i < n; ++i) {
    const int bits = seq[i].bits;
    int w = 0;
    if (tq == 0) {
      switch (b) {
        case 1: w = bits ? 63 : 0; break;
        case 2: w = (bits << 4) | (bits << 2) | bits; break;
        case 3: w = (bits << 3) | bits; break;
        case 4: w = (bits << 2) | (bits >> 2); break;
        default: w = (bits << 1) | (bits >> 4); break;
      }
    } else if (b == 0) {
      w = seq[i].nonbits * (tq == 3 ? 32 : 16);
    } else {
      if (tq == 3) {
        w = (b == 1) ? (seq[i].nonbits * 50)
          : (b == 2) ? (seq[i].nonbits * 23 + ((bits & 2) ? 0x45 : 0))
                     : (seq[i].nonbits * 11 + (((bits << 4) | (bits >> 1)) & 0x63));
      } else {
        w = (b == 1) ? (seq[i].nonbits * 28)
                     : (seq[i].nonbits * 13 + ((bits & 2) ? 0x42 : 0));
      }
      const int a = (bits & 1) * 0x7F;
      w = (a & 0x20) | ((w ^ a) >> 2);
    }
    wv[i] = (w > 32 && (tq == 0 || b > 0)) ? (w + 1) : w;
  }

  constexpr int kDs = (1024 + 2) / 3;
  const int pn = bd.dual ? 2 : 1;
  for (int t = 0, i = 0; t < 4; ++t) {
    for (int s = 0; s < 4; ++s, ++i) {
      const int gs = (kDs * s * (bd.width - 1) + 32) >> 6;
      const int gt = (kDs * t * (bd.height - 1) + 32) >> 6;
      const int fs = gs & 0xF;
      const int ft = gt & 0xF;
      const int at = (gs >> 4) + (gt >> 4) * bd.width;
      const int w11 = (fs * ft + 8) >> 4;
      const int w10 = ft - w11;
      const int w01 = fs - w11;
      const int w00 = 16 - fs - ft + w11;
      for (int p = 0; p < pn; ++p) {
        const int p00 = wv[at * pn + p];
        const int p01 = wv[(at + 1) * pn + p];
        const int p10 = wv[(at + bd.width) * pn + p];
        const int p11 = wv[(at + bd.width + 1) * pn + p];
        bd.weights[i][p] = (p00 * w00 + p01 * w01 + p10 * w10 + p11 * w11 + 8) >> 4;
      }
    }
  }
}

void decode_partitions(std::span<const u8, 16> buf, BlockData& bd) noexcept {
  const u32 seed = (static_cast<u32>((buf[1] | (static_cast<unsigned>(buf[2]) << 8)) >> 5) & 0x3FFu) |
                   (static_cast<u32>(bd.parts - 1) << 10);
  u32 r = seed;
  r ^= r >> 15;
  r -= r << 17;
  r += r << 7;
  r += r << 4;
  r ^= r >> 5;
  r += r << 16;
  r ^= r >> 7;
  r ^= r >> 3;
  r ^= r << 6;
  r ^= r >> 17;

  std::array<int, 8> seeds{};
  for (int i = 0; i < 8; ++i) {
    seeds[i] = static_cast<int>((r >> (i * 4)) & 0xFu);
    seeds[i] *= seeds[i];
  }
  const int sh[2] = {(seed & 2u) ? 4 : 5, (bd.parts == 3) ? 6 : 5};
  for (int i = 0; i < 8; ++i)
    seeds[i] >>= (seed & 1u) ? sh[i % 2] : sh[1 - (i % 2)];

  for (int t = 0, i = 0; t < 4; ++t) {
    for (int s = 0; s < 4; ++s, ++i) {
      const int x = s << 1;
      const int y = t << 1;
      const int a = static_cast<int>(static_cast<u32>(seeds[0] * x + seeds[1] * y) + (r >> 14)) & 0x3F;
      const int b = static_cast<int>(static_cast<u32>(seeds[2] * x + seeds[3] * y) + (r >> 10)) & 0x3F;
      const int c = (bd.parts < 3)
                        ? 0
                        : (static_cast<int>(static_cast<u32>(seeds[4] * x + seeds[5] * y) + (r >> 6)) &
                           0x3F);
      const int d = (bd.parts < 4)
                        ? 0
                        : (static_cast<int>(static_cast<u32>(seeds[6] * x + seeds[7] * y) + (r >> 2)) &
                           0x3F);
      bd.partition[i] = (a >= b && a >= c && a >= d) ? 0
                      : (b >= c && b >= d)           ? 1
                      : (c >= d)                     ? 2
                                                     : 3;
    }
  }
}

u8 lerp_channel(int v0, int v1, int w) noexcept {
  return static_cast<u8>(
      ((((((v0 << 8) | v0) * (64 - w) + ((v1 << 8) | v1) * w + 32) >> 6) * 255 + 32768) / 65536));
}

}  // namespace

bool astc_decode_block_4x4(std::span<const u8, 16> buf, std::span<u8, 64> out) noexcept {
  u64 v[2] = {0, 0};
  for (int i = 0; i < 8; ++i) {
    v[0] |= static_cast<u64>(buf[i]) << (8 * i);
    v[1] |= static_cast<u64>(buf[8 + i]) << (8 * i);
  }

  if (buf[0] == 0xFCu && (buf[1] & 1u) != 0) {
    const bool hdr = (buf[1] & 2u) != 0;
    const u8 r = hdr ? 255u : buf[9];
    const u8 g = hdr ? 0u : buf[11];
    const u8 b = hdr ? 255u : buf[13];
    const u8 a = hdr ? 255u : buf[15];
    for (usize i = 0; i < 16; ++i) {
      out[i * 4 + 0] = r;
      out[i * 4 + 1] = g;
      out[i * 4 + 2] = b;
      out[i * 4 + 3] = a;
    }
    return !hdr;
  }

  BlockData bd{};
  if ((((buf[0] & 0xC3u) == 0xC0u) && (buf[1] & 1u) != 0) || (buf[0] & 0xFu) == 0 ||
      !block_params(buf, v, bd)) {
    for (usize i = 0; i < 16; ++i) {
      out[i * 4 + 0] = 255u;
      out[i * 4 + 1] = 0u;
      out[i * 4 + 2] = 255u;
      out[i * 4 + 3] = 255u;
    }
    return false;
  }

  decode_endpoints(v, bd);
  decode_weights(v, bd);
  if (bd.parts > 1)
    decode_partitions(buf, bd);

  std::array<int, 4> ps = {0, 0, 0, 0};
  if (bd.dual)
    ps[bd.plane] = 1;
  for (usize i = 0; i < 16; ++i) {
    const auto& e = bd.endpoints[bd.parts > 1 ? bd.partition[i] : 0];
    for (usize c = 0; c < 4; ++c)
      out[i * 4 + c] = lerp_channel(e[c], e[c + 4], bd.weights[i][ps[c]]);
  }
  return true;
}

}  // namespace gz::game
