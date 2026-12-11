#pragma once

#include <array>
#include <bit>
#include <charconv>
#include <concepts>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

#include "core/types.hpp"

namespace gz {

// Formatting tags for StringSink::cat.
// Hex digits of `v`, zero-padded to `width`.
template <std::unsigned_integral T>
struct Hex {
  T v;
  usize width = 0;
  bool upper = true;
};
// `v` with exactly `decimals` digits after the point (0..9), as printf's "%.*f".
struct Fixed {
  f64 v;
  int decimals;
};
// Decimal `v` right-aligned in `width` columns; fill '0' zero-pads after any '-' sign.
template <std::integral T>
struct Pad {
  T v;
  usize width;
  char fill = ' ';
};

template <typename T>
inline constexpr bool kIsHex = false;
template <typename T>
inline constexpr bool kIsHex<Hex<T>> = true;
template <typename T>
inline constexpr bool kIsPad = false;
template <typename T>
inline constexpr bool kIsPad<Pad<T>> = true;

// Non-owning, fixed-capacity, null-terminated string builder view over any char buffer.
class StringSink {
 public:
  constexpr explicit StringSink(std::span<char> buf) noexcept
      : data_(buf.data()), cap_(buf.size()), len_(&local_len_) {
    if (cap_ > 0)
      data_[0] = '\0';
  }

  constexpr StringSink(char* buf, usize cap, usize* external_len) noexcept
      : data_(buf), cap_(cap), len_(external_len) {}

  constexpr void clear() noexcept {
    *len_ = 0;
    if (cap_ > 0)
      data_[0] = '\0';
  }

  constexpr bool push_back(char c) noexcept {
    if (cap_ == 0 || *len_ + 1 >= cap_)
      return false;
    data_[(*len_)++] = c;
    data_[*len_] = '\0';
    return true;
  }

  constexpr usize append(std::string_view sv) noexcept {
    if (cap_ == 0)
      return 0;
    const usize avail = (cap_ - 1) - *len_;
    const usize n = sv.size() < avail ? sv.size() : avail;
    for (usize i = 0; i < n; ++i)
      data_[*len_ + i] = sv[i];
    *len_ += n;
    data_[*len_] = '\0';
    return n;
  }

  template <std::integral T>
  usize append_int(T val, int base = 10) noexcept {
    return append_int_padded(val, 0, ' ', base);
  }

  // Right-aligns `val` in at least `width` columns: fill ' ' matches printf("%*d"), fill '0'
  // zero-pads the magnitude after any '-' sign (printf("%0*d")).
  template <std::integral T>
  usize append_int_padded(T val, usize width, char fill = ' ', int base = 10) noexcept {
    std::array<char, 68> tmp{};
    auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(), val, base);
    if (ec != std::errc{})
      return 0;
    std::string_view digits{tmp.data(), static_cast<usize>(ptr - tmp.data())};
    usize written = 0;
    if (fill == '0' && !digits.empty() && digits.front() == '-') {
      written += push_back('-') ? 1u : 0u;
      digits.remove_prefix(1);
      width = width > 0 ? width - 1 : 0;
    }
    return written + append_padded(digits, width, fill);
  }

  template <std::unsigned_integral T>
  usize append_hex(T val, usize min_width = 0, bool uppercase = true) noexcept {
    std::array<char, 32> tmp{};
    auto [ptr, ec] = std::to_chars(tmp.data(), tmp.data() + tmp.size(), val, 16);
    if (ec != std::errc{})
      return 0;
    const usize digits = static_cast<usize>(ptr - tmp.data());
    if (uppercase) {
      for (usize i = 0; i < digits; ++i) {
        if (tmp[i] >= 'a' && tmp[i] <= 'f')
          tmp[i] = static_cast<char>(tmp[i] - ('a' - 'A'));
      }
    }
    return append_padded({tmp.data(), digits}, min_width, '0');
  }

  // printf's "%.<decimals>f": the exact binary value rounded half to even, "-" for any negative
  // value (one that rounds to 0 and -0 included), every digit of a large one, "inf" and "nan".
  usize append_fixed(f64 val, int decimals) noexcept {
    if (decimals < 0)
      decimals = 0;
    if (decimals > 9)
      decimals = 9;
    const u64 bits = std::bit_cast<u64>(val);
    usize written = 0;
    if (bits >> 63)
      written += push_back('-') ? 1u : 0u;
    const u32 biased = static_cast<u32>(bits >> 52) & 0x7FFu;
    u64 mant = bits & ((u64{1} << 52) - 1);
    if (biased == 0x7FFu)
      return written + append(mant ? "nan" : "inf");
    i32 e2 = -1074;
    if (biased) {
      mant |= u64{1} << 52;
      e2 = static_cast<i32>(biased) - 1075;
    }
    // val = mant * 2^e2: the integer part's bits, and the fraction's as frac / 2^k.
    constexpr usize kLimbs = 36;  // 1024 + 53 bits, or 1074 + 4
    std::array<u32, kLimbs> whole{}, frac{};
    const usize k = e2 < 0 ? static_cast<usize>(-e2) : 0;
    for (u32 b = 0; b < 53; ++b) {
      if (!(mant >> b & 1u))
        continue;
      const i64 pos = static_cast<i64>(b) + e2;
      if (pos >= 0)
        whole[static_cast<usize>(pos) / 32] |= u32{1} << (pos % 32);
      else
        frac[b / 32] |= u32{1} << (b % 32);
    }
    // The fraction's digits, one past those kept: frac * 10, the bits from k on the digit.
    const auto next_digit = [&]() noexcept {
      u64 carry = 0;
      for (u32& l : frac) {
        const u64 v = u64{l} * 10u + carry;
        l = static_cast<u32>(v);
        carry = v >> 32;
      }
      u32 digit = 0;
      for (usize i = k; i < k + 4; ++i) {
        if (frac[i / 32] >> (i % 32) & 1u) {
          digit |= 1u << (i - k);
          frac[i / 32] &= ~(u32{1} << (i % 32));
        }
      }
      return digit;
    };
    std::array<char, 10> fd{};
    for (int i = 0; i < decimals; ++i)
      fd[static_cast<usize>(i)] = static_cast<char>('0' + (k ? next_digit() : 0));
    const u32 next = k ? next_digit() : 0;
    bool rest = false;
    for (const u32 l : frac)
      rest = rest || l != 0;
    const bool odd = decimals ? (fd[static_cast<usize>(decimals - 1)] - '0') & 1 : whole[0] & 1u;
    if (next > 5 || (next == 5 && (rest || odd))) {
      int i = decimals - 1;
      for (; i >= 0 && fd[static_cast<usize>(i)] == '9'; --i)
        fd[static_cast<usize>(i)] = '0';
      if (i >= 0) {
        ++fd[static_cast<usize>(i)];
      } else {
        for (u32& l : whole)
          if (++l != 0)
            break;
      }
    }
    // The integer part in chunks of 9 digits, the lowest first.
    std::array<u32, 40> chunks{};
    usize n_chunks = 0;
    usize top = kLimbs;
    while (top > 0 && whole[top - 1] == 0)
      --top;
    do {
      u64 rem = 0;
      for (usize i = top; i-- > 0;) {
        const u64 v = rem << 32 | whole[i];
        whole[i] = static_cast<u32>(v / 1000000000u);
        rem = v % 1000000000u;
      }
      chunks[n_chunks++] = static_cast<u32>(rem);
      while (top > 0 && whole[top - 1] == 0)
        --top;
    } while (top > 0 && n_chunks < chunks.size());
    written += append_int(chunks[n_chunks - 1]);
    for (usize i = n_chunks - 1; i-- > 0;)
      written += append_int_padded(chunks[i], 9, '0');
    if (decimals > 0) {
      written += push_back('.') ? 1u : 0u;
      written += append({fd.data(), static_cast<usize>(decimals)});
    }
    return written;
  }

  // Appends each argument in order; returns the total chars written. Accepts strings (anything
  // convertible to std::string_view), char, integers (decimal; bool is rejected), Hex, Fixed and
  // Pad. Floating-point values must be wrapped in Fixed so the decimals are chosen at the call site.
  template <typename... Args>
  usize cat(const Args&... args) noexcept {
    usize n = 0;
    ((n += put(args)), ...);
    return n;
  }

  constexpr const char* c_str() const noexcept { return cap_ > 0 ? data_ : ""; }
  constexpr usize size() const noexcept { return *len_; }
  constexpr bool empty() const noexcept { return *len_ == 0; }
  constexpr usize capacity() const noexcept { return cap_ > 0 ? cap_ - 1 : 0; }
  constexpr std::string_view view() const noexcept { return {data_, *len_}; }
  constexpr operator std::string_view() const noexcept { return view(); }

 private:
  template <typename T>
  usize put(const T& v) noexcept {
    if constexpr (std::is_same_v<T, char>) {
      return push_back(v) ? 1u : 0u;
    } else if constexpr (std::is_same_v<T, bool>) {
      static_assert(!std::is_same_v<T, bool>, "spell bools out explicitly");
      return 0;
    } else if constexpr (std::is_floating_point_v<T>) {
      static_assert(!std::is_floating_point_v<T>, "wrap floating-point values in Fixed");
      return 0;
    } else if constexpr (std::integral<T>) {
      return append_int(v);
    } else if constexpr (std::is_same_v<T, Fixed>) {
      return append_fixed(v.v, v.decimals);
    } else if constexpr (kIsHex<T>) {
      return append_hex(v.v, v.width, v.upper);
    } else if constexpr (kIsPad<T>) {
      return append_int_padded(v.v, v.width, v.fill);
    } else {
      return append(std::string_view(v));
    }
  }

  constexpr usize append_padded(std::string_view digits, usize width, char fill) noexcept {
    usize written = 0;
    for (usize i = digits.size(); i < width && push_back(fill); ++i)
      ++written;
    return written + append(digits);
  }

  char* data_ = nullptr;
  usize cap_ = 0;
  usize* len_ = &local_len_;
  usize local_len_ = 0;
};

// Fixed-capacity, null-terminated, freestanding string (zero heap allocations).
template <usize Capacity>
class FixedString {
  static_assert(Capacity >= 1);

 public:
  constexpr FixedString() noexcept { buf_[0] = '\0'; }

  constexpr explicit FixedString(std::string_view sv) noexcept { assign(sv); }

  constexpr void clear() noexcept {
    len_ = 0;
    buf_[0] = '\0';
  }

  constexpr void assign(std::string_view sv) noexcept {
    const usize n = sv.size() < (Capacity - 1) ? sv.size() : (Capacity - 1);
    if (n > 0) {
      if consteval {
        std::array<char, Capacity> tmp{};
        for (usize i = 0; i < n; ++i)
          tmp[i] = sv[i];
        for (usize i = 0; i < n; ++i)
          buf_[i] = tmp[i];
      } else {
        std::memmove(buf_.data(), sv.data(), n);
      }
    }
    len_ = n;
    buf_[len_] = '\0';
  }

  constexpr bool push_back(char c) noexcept {
    if (len_ + 1 >= Capacity)
      return false;
    buf_[len_++] = c;
    buf_[len_] = '\0';
    return true;
  }

  constexpr void pop_back() noexcept {
    if (len_ > 0)
      buf_[--len_] = '\0';
  }

  constexpr usize append(std::string_view sv) noexcept { return sink().append(sv); }

  // Formatting appender forwarding to the sink view (see StringSink::cat).
  template <typename... Args>
  usize cat(const Args&... args) noexcept { return sink().cat(args...); }

  constexpr StringSink sink() noexcept { return StringSink(buf_.data(), Capacity, &len_); }

  constexpr const char* c_str() const noexcept { return buf_.data(); }
  constexpr char* data() noexcept { return buf_.data(); }
  constexpr usize size() const noexcept { return len_; }
  constexpr bool empty() const noexcept { return len_ == 0; }
  constexpr usize capacity() const noexcept { return Capacity - 1; }
  constexpr std::string_view view() const noexcept { return {buf_.data(), len_}; }
  constexpr operator std::string_view() const noexcept { return view(); }

  constexpr bool operator==(std::string_view other) const noexcept { return view() == other; }

 private:
  std::array<char, Capacity> buf_{};
  usize len_ = 0;
};

// Non-throwing replacement for std::string_view::substr() (avoids std::__throw_out_of_range_fmt).
constexpr std::string_view sv_slice(std::string_view s, usize pos,
                                    usize len = std::string_view::npos) noexcept {
  if (pos >= s.size())
    return {};
  const usize avail = s.size() - pos;
  return {s.data() + pos, len < avail ? len : avail};
}

// Copies `src` into fixed null-terminated char array `dst`, truncating cleanly.
template <usize N>
constexpr void copy_to_array(std::array<char, N>& dst, std::string_view src) noexcept {
  static_assert(N >= 1);
  const usize n = src.size() < (N - 1) ? src.size() : (N - 1);
  for (usize i = 0; i < n; ++i)
    dst[i] = src[i];
  dst[n] = '\0';
}

// View of a fixed-capacity, possibly non-null-terminated C string buffer.
constexpr std::string_view cstr_view(const char* s, usize cap) noexcept {
  if (!s)
    return {};
  usize n = 0;
  while (n < cap && s[n] != '\0')
    ++n;
  return {s, n};
}

constexpr char ascii_lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

constexpr bool ascii_space(char c) noexcept {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

constexpr std::string_view trim_ascii(std::string_view s) noexcept {
  while (!s.empty() && ascii_space(s.front()))
    s.remove_prefix(1);
  while (!s.empty() && ascii_space(s.back()))
    s.remove_suffix(1);
  return s;
}

constexpr bool iequals(std::string_view a, std::string_view b) noexcept {
  if (a.size() != b.size())
    return false;
  for (usize i = 0; i < a.size(); ++i) {
    if (ascii_lower(a[i]) != ascii_lower(b[i]))
      return false;
  }
  return true;
}

constexpr bool istarts_with(std::string_view s, std::string_view prefix) noexcept {
  return s.size() >= prefix.size() && iequals(sv_slice(s, 0, prefix.size()), prefix);
}

// True when `needle` occurs anywhere in `hay`, ignoring ASCII case; "" occurs in every string.
constexpr bool icontains(std::string_view hay, std::string_view needle) noexcept {
  for (usize i = 0; i + needle.size() <= hay.size(); ++i) {
    if (iequals(sv_slice(hay, i, needle.size()), needle))
      return true;
  }
  return needle.empty();
}

constexpr std::optional<u64> parse_u64_core(std::string_view s, u32 base = 10) noexcept {
  if (s.empty())
    return std::nullopt;
  if (base == 0) {
    if (s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
      base = 16;
      s.remove_prefix(2);
    } else {
      base = 10;
    }
  } else if (base == 16 && s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
    s.remove_prefix(2);
  }
  if (s.empty() || base < 2 || base > 16)
    return std::nullopt;

  u64 acc = 0;
  for (char c : s) {
    u32 d = 0;
    if (c >= '0' && c <= '9')
      d = static_cast<u32>(c - '0');
    else if (c >= 'a' && c <= 'f')
      d = static_cast<u32>(c - 'a' + 10);
    else if (c >= 'A' && c <= 'F')
      d = static_cast<u32>(c - 'A' + 10);
    else
      return std::nullopt;
    if (d >= base)
      return std::nullopt;
    if (acc > (UINT64_MAX - d) / base)
      return std::nullopt;
    acc = acc * base + d;
  }
  return acc;
}

constexpr std::optional<u64> parse_u64(std::string_view s, u32 base = 10) noexcept {
  return parse_u64_core(trim_ascii(s), base);
}

constexpr std::optional<i64> parse_i64(std::string_view s, u32 base = 10) noexcept {
  s = trim_ascii(s);
  if (s.empty())
    return std::nullopt;
  bool neg = false;
  if (s.front() == '-') {
    neg = true;
    s.remove_prefix(1);
  } else if (s.front() == '+') {
    s.remove_prefix(1);
  }
  auto mag = parse_u64_core(s, base);
  if (!mag.has_value())
    return std::nullopt;
  if (!neg) {
    if (*mag > static_cast<u64>(INT64_MAX))
      return std::nullopt;
    return static_cast<i64>(*mag);
  }
  if (*mag > static_cast<u64>(INT64_MAX) + 1ull)
    return std::nullopt;
  if (*mag == static_cast<u64>(INT64_MAX) + 1ull)
    return INT64_MIN;
  return -static_cast<i64>(*mag);
}

// Parses a plain decimal real ("-12", "3.5", "+.25"); no exponents, inf or nan. Whitespace around
// the number is ignored; anything else fails.
constexpr std::optional<f64> parse_f64(std::string_view s) noexcept {
  s = trim_ascii(s);
  bool neg = false;
  if (!s.empty() && (s.front() == '-' || s.front() == '+')) {
    neg = s.front() == '-';
    s.remove_prefix(1);
  }
  f64 val = 0.0;
  f64 place = 0.0;  // 0 until the '.' has been seen
  bool any_digit = false;
  for (char c : s) {
    if (c == '.' && place == 0.0) {
      place = 0.1;
    } else if (c >= '0' && c <= '9') {
      any_digit = true;
      if (place == 0.0) {
        val = val * 10.0 + static_cast<f64>(c - '0');
      } else {
        val += static_cast<f64>(c - '0') * place;
        place *= 0.1;
      }
    } else {
      return std::nullopt;
    }
  }
  if (!any_digit)
    return std::nullopt;
  return neg ? -val : val;
}

constexpr std::optional<f32> parse_f32(std::string_view s) noexcept {
  return parse_f64(s).transform([](f64 v) { return static_cast<f32>(v); });
}

// Pops the next whitespace-separated token off the front of `rest` (empty when none remain).
constexpr std::string_view next_token(std::string_view& rest) noexcept {
  rest = trim_ascii(rest);
  usize n = 0;
  while (n < rest.size() && !ascii_space(rest[n]))
    ++n;
  const std::string_view tok = sv_slice(rest, 0, n);
  rest = trim_ascii(sv_slice(rest, n));
  return tok;
}

}  // namespace gz
