#pragma once

#include <cstddef>

#include "core/containers.hpp"
#include "core/types.hpp"

namespace gz::render {

struct NvnDevice;
struct NvnQueue;
struct NvnWindow;
struct NvnTexture;

using NvnAddr = u64;
using NvnHandle = u64;
using NvnGetProcFn = void* (*)(NvnDevice*, const char*);

struct NvnRegion {
  i32 x, y, z, w, h, d;
};

struct NvnRect {
  i32 x, y, w, h;
};

// Strongly tagged opaque storage for NVN 1 / NVN 2 objects so proc signatures and array strides
// are checked at compile time (e.g. NVNvertexAttribState is 4B, NVNvertexStreamState is 8B).
template <typename Tag, usize Size, usize Align = 16>
struct alignas(Align) NvnStorage {
  u8 bytes[Size];
};

using NvnVertexAttribState = NvnStorage<struct NvnVertexAttribTag, 4, 4>;
using NvnVertexStreamState = NvnStorage<struct NvnVertexStreamTag, 8, 8>;
using NvnMemoryPoolBuilder = NvnStorage<struct NvnMemoryPoolBuilderTag, 0x100, 16>;
using NvnMemoryPool = NvnStorage<struct NvnMemoryPoolTag, 0x100, 16>;
using NvnCommandBuffer = NvnStorage<struct NvnCommandBufferTag, 0x100, 16>;
using NvnSync = NvnStorage<struct NvnSyncTag, 0x100, 16>;
using NvnProgram = NvnStorage<struct NvnProgramTag, 0x100, 16>;
using NvnObj = NvnStorage<struct NvnGenericTag, 0x400, 16>;

static_assert(sizeof(NvnVertexAttribState) == 4);
static_assert(sizeof(NvnVertexStreamState) == 8);

// Shared NVN memory-pool proc table used by both nvn_hook.cpp and gpu_ui.cpp.
struct NvnPoolProcs {
  void (*builder_defaults)(NvnMemoryPoolBuilder*) = nullptr;
  void (*builder_device)(NvnMemoryPoolBuilder*, NvnDevice*) = nullptr;
  void (*builder_flags)(NvnMemoryPoolBuilder*, int) = nullptr;
  void (*builder_storage)(NvnMemoryPoolBuilder*, void*, usize) = nullptr;
  bool (*init)(NvnMemoryPool*, const NvnMemoryPoolBuilder*) = nullptr;
  NvnAddr (*address)(const NvnMemoryPool*) = nullptr;

  // `missing`: the first function NVN doesn't have.
  bool load(NvnDevice* dev, NvnGetProcFn getproc, const char** missing = nullptr) noexcept {
    if (!dev || !getproc)
      return false;
    auto fetch = [&]<typename Fn>(Fn& dst, const char* name) -> bool {
      dst = reinterpret_cast<Fn>(getproc(dev, name));
      if (!dst && missing)
        *missing = name;
      return dst != nullptr;
    };
    return fetch(builder_defaults, "nvnMemoryPoolBuilderSetDefaults") &&
           fetch(builder_device, "nvnMemoryPoolBuilderSetDevice") &&
           fetch(builder_flags, "nvnMemoryPoolBuilderSetFlags") &&
           fetch(builder_storage, "nvnMemoryPoolBuilderSetStorage") &&
           fetch(init, "nvnMemoryPoolInitialize") &&
           fetch(address, "nvnMemoryPoolGetBufferAddress");
  }

  bool make_pool(NvnDevice* dev, NvnMemoryPool* pool, void* storage, usize size,
                 int flags) const noexcept {
    NvnMemoryPoolBuilder pb{};
    builder_defaults(&pb);
    builder_device(&pb, dev);
    builder_flags(&pb, flags);
    builder_storage(&pb, storage, size);
    return init(pool, &pb);
  }
};

enum class NvnPoolFlag : int {
  CpuNoAccess = 0x01,
  CpuUncached = 0x02,
  CpuCached = 0x04,
  GpuUncached = 0x10,
  GpuCached = 0x20,
  ShaderCode = 0x40,
  Compressible = 0x80,
};
using NvnPoolFlags = BitFlags<NvnPoolFlag>;
constexpr NvnPoolFlags operator|(NvnPoolFlag a, NvnPoolFlag b) noexcept {
  return NvnPoolFlags(a) | NvnPoolFlags(b);
}

enum class NvnBarrierBit : int {
  OrderPrimitives = 0x01,
  OrderFragments = 0x02,
  InvalidateTexture = 0x10,
  InvalidateTextureDescriptor = 0x40,
  InvalidateZcull = 0x80,
};
using NvnBarrierBits = BitFlags<NvnBarrierBit>;
constexpr NvnBarrierBits operator|(NvnBarrierBit a, NvnBarrierBit b) noexcept {
  return NvnBarrierBits(a) | NvnBarrierBits(b);
}

inline constexpr int kNvnPoolCpuUncached = std::to_underlying(NvnPoolFlag::CpuUncached);
inline constexpr int kNvnPoolCpuCached = std::to_underlying(NvnPoolFlag::CpuCached);
inline constexpr int kNvnPoolGpuUncached = std::to_underlying(NvnPoolFlag::GpuUncached);
inline constexpr int kNvnPoolGpuCached = std::to_underlying(NvnPoolFlag::GpuCached);
inline constexpr int kNvnSyncAllGpuComplete = 0;

inline constexpr int kNvnFmtRgba8 = 37;
inline constexpr int kNvnFmtRgba16F = 41;
inline constexpr int kNvnFmtRgbx8Srgb = 55;
inline constexpr int kNvnFmtRgba8Srgb = 56;
inline constexpr int kNvnFmtRgb10A2 = 61;

inline constexpr int kNvnSyncAlreadySignalled = 0;
inline constexpr int kNvnSyncConditionSatisfied = 1;

constexpr usize nvn_format_bpp(int fmt) noexcept;

// A swapchain format change drawing goes on through: to a supported format of the same pixel size.
constexpr bool nvn_format_change_ok(int from, int to) noexcept {
  return to == from || (nvn_format_bpp(to) != 0 && nvn_format_bpp(to) == nvn_format_bpp(from));
}

// Frame advance's kept picture is copied only into a texture of its own size and format.
constexpr bool nvn_same_target(int w, int h, int format, int kept_w, int kept_h,
                               int kept_format) noexcept {
  return w == kept_w && h == kept_h && format == kept_format;
}

constexpr usize nvn_format_bpp(int fmt) noexcept {
  switch (fmt) {
    case kNvnFmtRgba8:
    case kNvnFmtRgbx8Srgb:
    case kNvnFmtRgba8Srgb:
    case kNvnFmtRgb10A2:
      return 4;
    case kNvnFmtRgba16F:
      return 8;
    default:
      return 0;
  }
}

}  // namespace gz::render
