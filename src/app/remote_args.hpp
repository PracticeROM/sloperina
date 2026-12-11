#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::app {

// Reads a remote command's space-separated arguments in turn.
class ArgReader {
 public:
  constexpr explicit ArgReader(std::string_view args) noexcept : rest_(args) {}

  // The next word; empty when there are no more.
  constexpr std::string_view word() noexcept { return next_token(rest_); }

  // The next word as a decimal, hex or real number; nullopt when it is missing or not a number.
  constexpr std::optional<i64> dec() noexcept { return parse_i64(word()); }
  constexpr std::optional<u64> hex() noexcept { return parse_u64(word(), 16); }
  constexpr std::optional<f64> real() noexcept { return parse_f64(word()); }

  // As dec() and hex(), but `fallback` when the word is missing.
  constexpr std::optional<i64> dec_or(i64 fallback) noexcept {
    const std::string_view w = word();
    return w.empty() ? std::optional<i64>(fallback) : parse_i64(w);
  }
  constexpr std::optional<u64> hex_or(u64 fallback) noexcept {
    const std::string_view w = word();
    return w.empty() ? std::optional<u64>(fallback) : parse_u64(w, 16);
  }

  // What is left after the words read so far.
  constexpr std::string_view rest() const noexcept { return rest_; }

 private:
  std::string_view rest_;
};

// "12", "-3", "+4", "0x1f": a whole number up to 2^32 - 1 in size (wrapping to i32 as the scripts'
// numbers always have); nullopt for anything else.
constexpr std::optional<i32> parse_int(std::string_view s) noexcept {
  usize i = 0;
  const bool negative = !s.empty() && s[0] == '-';
  if (!s.empty() && (s[0] == '-' || s[0] == '+'))
    ++i;
  u64 value = 0;
  usize digits = 0;
  constexpr u64 kMax = 0xFFFFFFFFull;
  if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
    for (i += 2; i < s.size(); ++i, ++digits) {
      const char c = ascii_lower(s[i]);
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
      if (d < 0 || value > kMax)
        return std::nullopt;
      value = value * 16 + static_cast<u64>(d);
    }
  } else {
    for (; i < s.size(); ++i, ++digits) {
      if (s[i] < '0' || s[i] > '9' || value > kMax)
        return std::nullopt;
      value = value * 10 + static_cast<u64>(s[i] - '0');
    }
  }
  if (digits == 0 || value > kMax)
    return std::nullopt;
  const u32 bits = static_cast<u32>(negative ? 0u - static_cast<u32>(value) : static_cast<u32>(value));
  return static_cast<i32>(bits);
}

// "12.5", "-0.25", "110", ".5": digits with an optional point, no exponent.
constexpr std::optional<f64> parse_decimal(std::string_view s) noexcept {
  usize i = 0;
  const bool negative = !s.empty() && s[0] == '-';
  if (!s.empty() && (s[0] == '-' || s[0] == '+'))
    ++i;
  f64 value = 0, scale = 1;
  usize digits = 0;
  for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i, ++digits)
    value = value * 10 + (s[i] - '0');
  if (i < s.size() && s[i] == '.') {
    for (++i; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i, ++digits) {
      scale /= 10;
      value += (s[i] - '0') * scale;
    }
  }
  if (i != s.size() || digits == 0)
    return std::nullopt;
  return negative ? -value : value;
}

// The hex digits at the start of `s` (after an optional "0x"), up to the first that isn't one.
constexpr u64 parse_hex_prefix(std::string_view s) noexcept {
  usize i = s.size() >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X') ? 2 : 0;
  u64 v = 0;
  for (; i < s.size(); ++i) {
    const char c = s[i];
    const int d = c >= '0' && c <= '9'   ? c - '0'
                  : c >= 'a' && c <= 'f' ? c - 'a' + 10
                  : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                         : -1;
    if (d < 0)
      break;
    v = v * 16 + static_cast<u64>(d);
  }
  return v;
}

// A remote verb's reply is lines of text. Each becomes a result line of the script, "<line> ok
// <text>"; the last one is "err" when the verb returns false. A line written as "err: <text>" is
// an error wherever it is, "ok: <text>" is ok whatever it says, and "| <text>" is a row of a list
// that comes before its result ("<line> | <text>").

// Writes "err: ", the parts and a newline to out. Returns false.
template <typename... Parts>
bool reply_err(StringSink& out, const Parts&... parts) noexcept {
  out.cat("err: ", parts..., '\n');
  return false;
}

// Formats a reply line as printf does, with a newline ("err: " first when not `ok`). Returns `ok`.
bool reply_printf(StringSink& out, bool ok, const char* fmt, ...) noexcept
    __attribute__((format(printf, 3, 4)));

// A string_view's length for printf's "%.*s".
constexpr int pf_len(std::string_view s) noexcept { return static_cast<int>(s.size()); }

// A remote script verb answered by a free function, which returns false when the verb failed.
struct RemoteVerb {
  std::string_view name;
  bool (*run)(std::string_view args, StringSink& out) noexcept;
};

// The verb in `verbs` named `cmd` (in any case); nullptr when there is none.
template <typename Verb>
const Verb* find_verb(std::span<const Verb> verbs, std::string_view cmd) noexcept {
  for (const Verb& v : verbs)
    if (iequals(v.name, cmd))
      return &v;
  return nullptr;
}

// Runs the verb in `verbs` named `cmd`: nullopt when there is none, otherwise whether it worked.
inline std::optional<bool> run_verb(std::span<const RemoteVerb> verbs, std::string_view cmd,
                                    std::string_view args, StringSink& out) noexcept {
  if (const RemoteVerb* v = find_verb(verbs, cmd))
    return v->run(args, out);
  return std::nullopt;
}

}  // namespace gz::app
