#ifndef OOTGZ_MEMFILEFIELDS_H
#define OOTGZ_MEMFILEFIELDS_H

#include <stdint.h>

#include "strref.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const char memfilefields_strs[];

typedef struct {
  uint32_t hash;
  GZ_STR(memfilefields_strs) name;
} memfilefield_t;

extern const memfilefield_t memfilefields[];
extern const int memfilefields_count;

#ifdef __cplusplus
}

#include <span>

namespace gz::game::data {
inline std::span<const memfilefield_t> memfile_fields() noexcept {
  return {memfilefields, static_cast<std::size_t>(memfilefields_count)};
}
}  // namespace gz::game::data
#endif

#endif
