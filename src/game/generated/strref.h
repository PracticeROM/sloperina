/* A string of a generated table: its offset in the generated file's string array, 0 for none. C sees the
 * offset; C++ sees a Str that converts to the string (nullptr for none). */
#ifndef STRREF_H
#define STRREF_H

#include <stdint.h>

#ifdef __cplusplus
#include <string_view>

namespace gz::game::data {
template <const char* Strs>
struct Str {
  uint32_t off;

  operator const char*() const noexcept { return off ? Strs + off : nullptr; }
  operator std::string_view() const noexcept { return off ? std::string_view(Strs + off) : std::string_view(); }
};
}  // namespace gz::game::data

#define GZ_STR(strs) ::gz::game::data::Str<strs>
#else
#define GZ_STR(strs) uint32_t
#endif

#endif
