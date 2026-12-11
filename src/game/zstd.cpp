#include "game/zstd.hpp"

#include <array>
#include <cstring>
#include <utility>

#include "core/jump.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"

extern "C" {
#include "third_party/zstd_decompress.h"

// third_party/zstd_stream.c: the decoder's frame and block steps.
std::size_t zstd_glue_ctx_size(void);
std::size_t zstd_glue_begin(void* ctx, const std::uint8_t* in, std::size_t len, std::size_t* window,
                            std::size_t* content, std::uint32_t* dict_id);
std::size_t zstd_glue_block(void* ctx, std::uint8_t* dst, std::size_t cap, const std::uint8_t* src,
                            std::size_t len);
void zstd_glue_add_output(void* ctx, std::size_t n);
}

// The decoder handles every error by calling zstd_shim_fail(), which upstream exits on. Here it
// jumps back to the call that started the work, and every block the decoder allocated during that
// call is freed. The calls run on one thread (the game's), so the jump buffer and the allocation
// list are plain statics. A stream's decoder allocates from memory the stream took at its start
// (its arena, below).

namespace {

using gz::u8;
using gz::u32;
using gz::u64;
using gz::usize;

constexpr usize kAlign = 16;
constexpr int kMaxLive = 256;  // blocks the decoder holds at once: a few per block, and a dictionary's tables

constinit gz_jump_buf_t g_jump{};
constinit const char* g_fail_why = nullptr;
constinit bool g_out_of_memory = false;  // an allocation failed during this call
constinit std::array<void*, kMaxLive> g_live{};
constinit int g_live_count = 0;

// --- a stream's arena ---------------------------------------------------------------------------
// A stream's decoder allocates a few times each block, hundreds of times in a big file. From the
// heap, the decoding could run out half way, after the game took the memory meanwhile. So a stream
// takes what its decoder needs at its start, in two parts after the decoder's pattern:
//   small: its Huffman and FSE tables, kept from block to block, a slot each. In a frame a real
//     encoder makes they're at most 4 KiB, each freed before the one replacing it is made: at most
//     11 live at once, and the small literals and sequences of a block besides.
//   big: a block's literals and its sequences, freed at the block's end. They're put one after the
//     other, from the start again once neither is left. Literals and sequences take at most 4 x a
//     block's 128 KiB.
// A frame needing more is damaged. What the arena can't hold otherwise comes from the heap.
constexpr usize kStreamBlockMax = 128u * 1024u;  // a block's most output, and most input
constexpr usize kArenaSmall = 4096;
constexpr usize kArenaSlots = 16;
constexpr usize kArenaBig = 4 * kStreamBlockMax + 2 * kAlign;
constexpr usize kArenaSize = kArenaSlots * kArenaSmall + kArenaBig;
static_assert(kArenaSlots <= 32, "a bit each in small_used");

constexpr u32 kAllSlots = static_cast<u32>((u64{1} << kArenaSlots) - 1);

// the first free small slot, -1 when all are taken (small_used's bits past kArenaSlots are no slots)
constexpr int free_small_slot(u32 small_used) noexcept {
  const u32 free_slots = ~small_used & kAllSlots;
  return free_slots ? __builtin_ctz(free_slots) : -1;
}
static_assert(free_small_slot(0) == 0 && free_small_slot(kAllSlots >> 1) == static_cast<int>(kArenaSlots) - 1 &&
              free_small_slot(kAllSlots) == -1);

struct Arena {
  u8* mem = nullptr;  // the small slots, then the big part
  u32 small_used = 0;
  usize big_at = 0;  // the big part's first free byte
  int big_live = 0;  // blocks in the big part
};
constinit Arena* g_arena = nullptr;  // the stream's during its calls, else none

void arena_clear(Arena& a) noexcept {
  a.small_used = 0;
  a.big_at = 0;
  a.big_live = 0;
}

void free_live() noexcept {
  while (g_live_count)
    free(g_live[static_cast<usize>(--g_live_count)]);
}

const char* failed_why() noexcept {
  return g_out_of_memory ? gz::game::kZstdNoMemory : g_fail_why ? g_fail_why : "error";
}

}  // namespace

extern "C" {

[[noreturn]] void zstd_shim_fail(const char* why) {
  g_fail_why = why;
  GZ_JUMP_BACK(g_jump);
}

void* zstd_shim_alloc(std::size_t size) {
  // at least one unit: the decoder asks for 0 bytes (a block with no literals), and NULL is an error
  const usize n = size ? (size + kAlign - 1) & ~(kAlign - 1) : kAlign;
  if (g_arena && n > kArenaBig)
    zstd_shim_fail("a block bigger than the format allows");  // damaged, not out of memory
  if (g_arena) {
    if (const int slot = n <= kArenaSmall ? free_small_slot(g_arena->small_used) : -1; slot >= 0) {
      g_arena->small_used |= 1u << slot;
      return g_arena->mem + static_cast<usize>(slot) * kArenaSmall;
    }
    if (n <= kArenaBig - g_arena->big_at) {
      void* p = g_arena->mem + kArenaSlots * kArenaSmall + g_arena->big_at;
      g_arena->big_at += n;
      g_arena->big_live++;
      return p;
    }
  }
  if (g_live_count == kMaxLive) {
    gz::platform::log_printf("zstd: more than %d blocks at once", kMaxLive);
    return nullptr;  // the decoder reports it as an allocation error (more memory wouldn't help)
  }
  void* p = aligned_alloc(kAlign, n);
  if (p) {
    g_live[static_cast<usize>(g_live_count++)] = p;
  } else {
    gz::platform::log_printf("zstd: no memory for %u bytes", static_cast<unsigned>(size));
    g_out_of_memory = true;
  }
  return p;
}

void* zstd_shim_calloc(std::size_t count, std::size_t size) {
  if (size && count > static_cast<std::size_t>(-1) / size)
    return nullptr;
  void* p = zstd_shim_alloc(count * size);
  if (p)
    memset(p, 0, count * size);
  return p;
}

void zstd_shim_free(void* p) {
  if (!p)
    return;
  const auto at = reinterpret_cast<gz::uptr>(p) - reinterpret_cast<gz::uptr>(g_arena ? g_arena->mem : nullptr);
  if (g_arena && at < kArenaSize) {
    if (at < kArenaSlots * kArenaSmall)
      g_arena->small_used &= ~(1u << (at / kArenaSmall));
    else if (--g_arena->big_live == 0)
      g_arena->big_at = 0;
    return;
  }
  for (int i = g_live_count - 1; i >= 0; --i) {
    if (g_live[static_cast<usize>(i)] == p) {
      g_live[static_cast<usize>(i)] = g_live[static_cast<usize>(--g_live_count)];
      break;
    }
  }
  free(p);
}

}  // extern "C"

namespace gz::game {

const char kZstdNoMemory[] = "out of memory";

namespace {

constexpr u32 kFrameMagic = 0xFD2FB528u;
constexpr usize kMaxContent = 64u << 20;  // nothing read whole is this big; a larger size is a bad header

u32 magic_of(std::span<const u8> s) noexcept {
  return static_cast<u32>(s[0]) | static_cast<u32>(s[1]) << 8 | static_cast<u32>(s[2]) << 16 |
         static_cast<u32>(s[3]) << 24;
}

}  // namespace

usize zstd_content_size(std::span<const u8> src) noexcept {
  if (src.size() < 6 || magic_of(src) != kFrameMagic)
    return 0;
  g_live_count = 0;
  if (GZ_JUMP_SET(g_jump) != 0) {
    free_live();
    return 0;
  }
  const usize n = ZSTD_get_decompressed_size(src.data(), src.size());
  g_live_count = 0;
  return n == static_cast<usize>(-1) ? 0 : n;
}

u32 zstd_frame_dict_id(std::span<const u8> src) noexcept {
  // frame header: magic, descriptor, the window byte unless single segment, then 0/1/2/4 bytes
  if (src.size() < 5 || magic_of(src) != kFrameMagic)
    return 0;
  const u8 descriptor = src[4];
  constexpr std::array<int, 4> kIdBytes = {0, 1, 2, 4};
  const int n = kIdBytes[descriptor & 3u];
  const usize at = 5u + ((descriptor & 0x20u) ? 0u : 1u);
  if (!n || at + static_cast<usize>(n) > src.size())
    return 0;
  u32 id = 0;
  for (int i = 0; i < n; ++i)
    id |= static_cast<u32>(src[at + static_cast<usize>(i)]) << (8 * i);
  return id;
}

ZstdDict ZstdDict::load(std::span<const u8> data) noexcept {
  if (data.empty())
    return {};
  g_live_count = 0;
  if (GZ_JUMP_SET(g_jump) != 0) {
    free_live();
    return {};
  }
  dictionary_t* d = create_dictionary();
  parse_dictionary(d, data.data(), data.size());
  g_live_count = 0;  // what it allocated is the dictionary's now
  return ZstdDict(d);
}

void ZstdDict::reset() noexcept {
  if (dict_) {
    free_dictionary(dict_);  // its tables, its content and itself, through zstd_shim_free
    dict_ = nullptr;
  }
}

namespace {

// Decodes into dst; the bytes written, or 0 with *why set.
usize decompress_into(u8* dst, usize cap, std::span<const u8> src, const ZstdDict* dict,
                      const char** why) noexcept {
  g_live_count = 0;
  g_fail_why = nullptr;
  g_out_of_memory = false;
  if (GZ_JUMP_SET(g_jump) != 0) {
    free_live();
    if (why)
      *why = failed_why();
    return 0;
  }
  const usize n = (dict && *dict)
                      ? ZSTD_decompress_with_dict(dst, cap, src.data(), src.size(), dict->raw())
                      : ZSTD_decompress(dst, cap, src.data(), src.size());
  free_live();  // the decoder frees its blocks itself; this only catches a leak
  return n;
}

}  // namespace

GameBuf zstd_decompress(std::span<const u8> src, usize size, const ZstdDict* dict,
                        const char** why) noexcept {
  if (!size || size > kMaxContent) {
    if (why)
      *why = size ? "its frame header claims too much" : "no size in its frame header";
    return {};
  }
  GameBuf dst = GameBuf::alloc(size, kAlign);
  if (!dst) {
    if (why)
      *why = kZstdNoMemory;
    return {};
  }
  const char* reason = nullptr;
  const usize n = decompress_into(dst.data(), size, src, dict, &reason);
  if (n != size) {
    if (why)
      *why = reason ? reason : "it's shorter than its header says";
    return {};
  }
  return dst;
}

GameBuf zstd_decompress(std::span<const u8> src, const ZstdDict* dict, const char** why) noexcept {
  return zstd_decompress(src, zstd_content_size(src), dict, why);
}

// --- a frame a block at a time --------------------------------------------------------------------

namespace {

constexpr usize kStreamInSize = 256u * 1024u;  // read at a time (a block, compressed, fits)
// output past the window before it slides back: less memory, against more copying (the whole window
// is copied back each time: for the game's Common archive, 8 MiB for every MiB of output)
constexpr usize kStreamSlideRoom = 1024u * 1024u;
constexpr usize kStreamSlidePiece = kStreamSlideRoom;  // the slide is done this much at a time, a step each
constexpr usize kStreamMaxWindow = 16u * 1024u * 1024u;

}  // namespace

struct ZstdStream {
  ZstdRead read;
  void* user;
  u64 read_at;  // the file offset of the next byte to read
  u64 total;    // bytes output so far
  u8* in;
  u8* out;
  void* ctx;           // the decoder's frame context
  usize in_pos, in_len;  // in[in_pos, in_len): read, not decoded yet
  usize out_pos, out_cap, window;
  usize slide_from, slide_done, slide_len;  // a slide of out[slide_from...] back to out[0...] under way
  bool in_end, done, failed;
  Arena arena;
  std::array<void*, kMaxLive> live;  // what the decoder took from the heap: its tables live from step to step
  int live_count;
};

namespace {

// the stream's allocations become the ones tracked here (an error frees them all), and back
void stream_enter(ZstdStream* s) noexcept {
  g_live = s->live;
  g_live_count = s->live_count;
  g_arena = s->arena.mem ? &s->arena : nullptr;
  g_fail_why = nullptr;
  g_out_of_memory = false;
}

void stream_leave(ZstdStream* s) noexcept {
  s->live = g_live;
  s->live_count = g_live_count;
  g_live_count = 0;
  g_arena = nullptr;
}

// at least `need` bytes in in[in_pos...], unless the file ends first
void stream_fill(ZstdStream* s, usize need) noexcept {
  if (s->in_len - s->in_pos >= need || s->in_end)
    return;
  const usize keep = s->in_len - s->in_pos;
  memmove(s->in, s->in + s->in_pos, keep);
  s->in_pos = 0;
  s->in_len = keep;
  while (s->in_len < kStreamInSize && !s->in_end) {
    const usize n = s->read(s->user, s->read_at, s->in + s->in_len, kStreamInSize - s->in_len);
    if (!n)
      s->in_end = true;
    s->read_at += n;
    s->in_len += n;
  }
}

void stream_release(ZstdStream* s) noexcept {
  stream_enter(s);
  free_live();  // what the decoder took from the heap
  stream_leave(s);
  free(s->arena.mem);
  free(s->ctx);
  free(s->in);
  free(s->out);
  free(s);
}

}  // namespace

ZstdStream* zstd_stream_new(ZstdRead read, void* user, const char** why) noexcept {
  auto* s = static_cast<ZstdStream*>(aligned_alloc(kAlign, sizeof(ZstdStream)));
  if (s) {
    std::memset(static_cast<void*>(s), 0, sizeof(*s));
    s->in = static_cast<u8*>(aligned_alloc(kAlign, kStreamInSize));
    s->ctx = s->in ? aligned_alloc(kAlign, zstd_glue_ctx_size()) : nullptr;
  }
  if (!s || !s->ctx) {
    if (s) {
      free(s->in);
      free(s);
    }
    *why = kZstdNoMemory;
    return nullptr;
  }
  s->read = read;
  s->user = user;
  stream_fill(s, 32);  // the magic number and the frame header (at most 14 bytes)
  stream_enter(s);
  if (GZ_JUMP_SET(g_jump) != 0) {
    const char* reason = failed_why();
    stream_leave(s);  // what the header's decoding allocated, freed with the rest
    stream_release(s);
    *why = reason;
    return nullptr;
  }
  usize content = 0;
  u32 dict_id = 0;
  s->in_pos = zstd_glue_begin(s->ctx, s->in, s->in_len, &s->window, &content, &dict_id);
  if (dict_id)
    zstd_shim_fail("it needs a dictionary");
  if (!s->window || s->window > kStreamMaxWindow)
    zstd_shim_fail("its window is too big to stream");
  s->out_cap = s->window + kStreamSlideRoom + kStreamBlockMax;
  if (content && content < s->out_cap - kStreamBlockMax)
    s->out_cap = content + kStreamBlockMax;  // all of it fits: it never slides
  // all the memory at the start: the decoding can't run out half way
  s->out = static_cast<u8*>(aligned_alloc(kAlign, s->out_cap));
  s->arena.mem = s->out ? static_cast<u8*>(aligned_alloc(kAlign, kArenaSize)) : nullptr;
  if (!s->arena.mem) {
    g_out_of_memory = true;
    zstd_shim_fail("out of memory");
  }
  stream_leave(s);
  return s;
}

int zstd_stream_step(ZstdStream* s, usize budget, ZstdSink sink, void* user, const char** why) noexcept {
  if (s->failed)
    return -1;
  if (s->done)
    return 0;
  stream_enter(s);
  if (GZ_JUMP_SET(g_jump) != 0) {
    *why = failed_why();
    free_live();  // the decoder's tables too: the stream is over
    arena_clear(s->arena);
    stream_leave(s);
    s->failed = true;
    return -1;
  }
  usize produced = 0;
  while (produced < budget && !s->done) {
    if (s->slide_len) {  // the window back to the start, a piece a step (the pieces don't overlap)
      const usize n = s->slide_len - s->slide_done < kStreamSlidePiece ? s->slide_len - s->slide_done
                                                                       : kStreamSlidePiece;
      memmove(s->out + s->slide_done, s->out + s->slide_from + s->slide_done, n);
      s->slide_done += n;
      if (s->slide_done == s->slide_len) {
        s->out_pos = s->slide_len;
        s->slide_len = 0;
      }
      produced += n;  // counted as work done
      break;
    }
    stream_fill(s, 3);
    if (s->in_len - s->in_pos < 3)
      zstd_shim_fail("it ends early");
    const u8* head = s->in + s->in_pos;
    const u32 block = static_cast<u32>(head[0]) | static_cast<u32>(head[1]) << 8 |
                      static_cast<u32>(head[2]) << 16;
    const bool last = block & 1u;
    const int type = static_cast<int>(block >> 1 & 3u);
    const usize size = block >> 3;
    if (type == 3 || size > kStreamBlockMax)
      zstd_shim_fail("a damaged block header");
    const usize need = 3 + (type == 1 ? 1 : size);
    stream_fill(s, need);
    if (s->in_len - s->in_pos < need)
      zstd_shim_fail("it ends early");
    head = s->in + s->in_pos;
    if (s->out_pos + kStreamBlockMax > s->out_cap) {  // back to the start, keeping the window
      if (s->out_pos <= s->window)
        zstd_shim_fail("it's longer than its header says");  // out_cap was made for its size
      const usize keep = s->window;
      s->slide_from = s->out_pos - keep;  // (memmove: each piece lands before what's still to move)
      s->slide_done = 0;
      s->slide_len = keep;
      continue;
    }
    u8* dst = s->out + s->out_pos;
    usize n = size;
    if (type == 0) {
      std::memcpy(dst, head + 3, size);
      zstd_glue_add_output(s->ctx, size);
    } else if (type == 1) {
      std::memset(dst, head[3], size);
      zstd_glue_add_output(s->ctx, size);
    } else {
      n = zstd_glue_block(s->ctx, dst, s->out_cap - s->out_pos, head + 3, size);
    }
    s->in_pos += need;
    s->out_pos += n;
    produced += n;
    if (n && !sink(user, s->total, dst, n))
      s->done = true;  // the caller has what it wanted
    s->total += n;
    if (last)
      s->done = true;
  }
  stream_leave(s);
  return s->done ? 0 : 1;
}

void zstd_stream_free(ZstdStream* s) noexcept {
  if (s)
    stream_release(s);
}

}  // namespace gz::game
