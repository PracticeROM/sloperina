#pragma once

#include <span>

#include "core/alloc.hpp"
#include "core/types.hpp"

struct dictionary_s;

namespace gz::game {

// The reason of a call that ran out of memory (compared as a pointer: worth trying again later).
extern const char kZstdNoMemory[];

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
  constexpr ~ZstdDict() noexcept {
    if (dict_)
      reset();
  }

  // A dictionary from a .zsdic (it copies what it keeps); empty if it's damaged.
  static ZstdDict load(std::span<const u8> data) noexcept;

  explicit operator bool() const noexcept { return dict_ != nullptr; }
  dictionary_s* raw() const noexcept { return dict_; }
  void reset() noexcept;

 private:
  dictionary_s* dict_ = nullptr;
};

// The frame's decompressed size from its header; 0 when the header doesn't say or it isn't zstd.
usize zstd_content_size(std::span<const u8> src) noexcept;
// The dictionary ID a frame asks for; 0 = none.
u32 zstd_frame_dict_id(std::span<const u8> src) noexcept;

// Decompresses a frame of `size` bytes (its header's content size) with `dict` (nullptr: none).
// Empty unless exactly `size` bytes came out, with *why set; nothing is left allocated either way.
GameBuf zstd_decompress(std::span<const u8> src, usize size, const ZstdDict* dict,
                        const char** why = nullptr) noexcept;

// The same with the size from the frame's header.
GameBuf zstd_decompress(std::span<const u8> src, const ZstdDict* dict = nullptr,
                        const char** why = nullptr) noexcept;

// A frame too big to hold, decoded a block at a time (no dictionary): its output passes through a
// window of the frame's Window_Size (at most 16 MiB) and goes to the sink as it comes. All the
// memory it needs is taken when it starts (the window and 1 MiB more, and 0.6 MiB for the decoder),
// so it doesn't run out half way. read: up to n bytes of the file from `at`, 0 at its end (or on an
// error). sink: the output's bytes [at, at + n); false when nothing more is wanted. Game thread only.
struct ZstdStream;
using ZstdRead = usize (*)(void* user, u64 at, u8* buf, usize n) noexcept;
using ZstdSink = bool (*)(void* user, u64 at, const u8* data, usize n) noexcept;
ZstdStream* zstd_stream_new(ZstdRead read, void* user, const char** why) noexcept;
// Decodes blocks until about `budget` more bytes are out: 1 more to come, 0 the end (of the frame
// or of what the sink wanted), -1 an error (*why).
int zstd_stream_step(ZstdStream* s, usize budget, ZstdSink sink, void* user, const char** why) noexcept;
void zstd_stream_free(ZstdStream* s) noexcept;

}  // namespace gz::game
