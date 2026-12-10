#pragma once

#include <span>

#include "core/alloc.hpp"
#include "core/types.hpp"

struct dictionary_s;

namespace gz::game {

// Move-only RAII wrapper around a parsed Zstd dictionary (.zsdic).
class ZstdDict {
 public:
  constexpr ZstdDict() noexcept = default;
  explicit ZstdDict(dictionary_s* raw) noexcept : dict_(raw) {}
  ZstdDict(const ZstdDict&) = delete;
  ZstdDict& operator=(const ZstdDict&) = delete;

  ZstdDict(ZstdDict&& o) noexcept : dict_(o.dict_) { o.dict_ = nullptr; }
  ZstdDict& operator=(ZstdDict&& o) noexcept {
    if (this != &o) {
      reset();
      dict_ = o.dict_;
      o.dict_ = nullptr;
    }
    return *this;
  }
  ~ZstdDict() noexcept { reset(); }

  static ZstdDict load(std::span<const u8> data) noexcept;

  explicit operator bool() const noexcept { return dict_ != nullptr; }
  dictionary_s* raw() const noexcept { return dict_; }
  void reset() noexcept;

 private:
  dictionary_s* dict_ = nullptr;
};

// Decompresses a Zstandard frame using a pre-parsed ZstdDict (or nullptr for no dictionary).
GameBuf zstd_decompress(std::span<const u8> src, const ZstdDict* dict) noexcept;

// Convenience overload accepting raw dictionary bytes (parses & frees automatically).
GameBuf zstd_decompress(std::span<const u8> src, std::span<const u8> dict = {}) noexcept;

}  // namespace gz::game
