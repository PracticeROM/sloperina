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

// Writes "err: ", the parts and a newline to out. Returns false.
template <typename... Parts>
bool reply_err(StringSink& out, const Parts&... parts) noexcept {
  out.cat("err: ", parts..., '\n');
  return false;
}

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
