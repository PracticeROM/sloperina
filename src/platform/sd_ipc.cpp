#include "platform/sd_ipc.hpp"

#include <array>
#include <cstdint>

#include "platform/libc_imports.hpp"

namespace gz::platform {

namespace {

constinit const SdIpcTransport* g_transport = nullptr;

void* ipc_tls() noexcept {
  if (g_transport && g_transport->tls)
    return g_transport->tls();
#if defined(__aarch64__)
  void* tls = nullptr;
  __asm__ volatile("mrs %0, tpidrro_el0" : "=r"(tls));
  return tls;
#else
  return nullptr;
#endif
}

u32 ipc_send(u32 handle) noexcept {
  if (g_transport && g_transport->send)
    return g_transport->send(handle);
#if defined(__aarch64__)
  register u64 x0 __asm__("x0") = handle;
  __asm__ volatile("svc 0x21"
                   : "+r"(x0)
                   :
                   : "memory", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                     "x12", "x13", "x14", "x15", "x16", "x17", "x18");
  return static_cast<u32>(x0);
#else
  return kSdIpcBad;
#endif
}

u32 parse_reply(u32* w, const SdIpcRequest& r) noexcept {
  u32 at = 2;
  u32 copies = 0;
  u32 moves = 0;
  std::array<u32, 30> handles{};
  if (w[1] >> 31) {
    const u32 special = w[at++];
    if (special & 1u)
      at += 2;
    copies = (special >> 1) & 15u;
    moves = (special >> 5) & 15u;
    if (at + copies + moves > 64)
      return kSdIpcBad;
    for (u32 i = 0; i < copies + moves; ++i)
      handles[i] = w[at++];
  }
  const u32 descriptors = ((w[0] >> 16) & 15u) * 2u +
                          (((w[0] >> 20) & 15u) + ((w[0] >> 24) & 15u) + (w[0] >> 28)) * 3u;
  at += descriptors;
  const u32 end = at + (w[1] & 1023u);
  const u32 raw = (at + 3u) & ~3u;
  u32 result = kSdIpcBad;
  if (end <= 64 && raw + 4 <= end && w[raw] == 0x4F434653u && w[raw + 1] <= 1u) {
    result = w[raw + 2];
    if (!result &&
        (raw * 4u + 16u + r.output_size > end * 4u ||
         (r.out_handle ? (r.copy_out ? (copies != 1 || moves != 0) : (moves != 1 || copies != 0))
                       : (copies != 0 || moves != 0)))) {
      result = kSdIpcBad;
    }
    if (!result) {
      if (r.output_size)
        memcpy(r.output, w + raw + 4, r.output_size);
      if (r.out_handle) {
        *r.out_handle = handles[0];
        handles[0] = 0;
        if (!*r.out_handle)
          result = kSdIpcBad;
      }
    }
  }
  for (u32 i = 0; i < copies + moves; ++i)
    sd_ipc_close(handles[i]);
  return result;
}

}  // namespace

void sd_ipc_set_transport(const SdIpcTransport* transport) noexcept { g_transport = transport; }

void sd_ipc_close(u32 handle) noexcept {
  if (!handle)
    return;
  if (g_transport && g_transport->close) {
    g_transport->close(handle);
    return;
  }
#if defined(__aarch64__)
  register u64 x0 __asm__("x0") = handle;
  __asm__ volatile("svc 0x16"
                   : "+r"(x0)
                   :
                   : "memory", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11",
                     "x12", "x13", "x14", "x15", "x16", "x17", "x18");
#endif
}

u32 sd_ipc_call(u32 session, const SdIpcRequest& r) noexcept {
  if (r.out_handle)
    *r.out_handle = 0;
  if (!session || r.input_size > 64 || r.output_size > 64 || (r.input_size && !r.input) ||
      (r.output_size && !r.output) || r.buffer_size > UINT32_MAX || (r.buffer_size && !r.buffer)) {
    return kSdIpcBad;
  }

  auto* w = static_cast<u32*>(ipc_tls());
  if (!w)
    return kSdIpcBad;

  alignas(16) std::array<u32, 64> saved{};
  memcpy(saved.data(), w, sizeof(saved));
  memset(w, 0, sizeof(saved));

  w[0] = 4u | (r.path ? (1u << 16) : 0u) |
         (r.buffer_size ? (1u << (r.receive ? 24 : 20)) : 0u);
  w[1] = static_cast<u32>((32u + r.input_size + 3u) / 4u);
  u32 at = 2;
  if (r.pid || r.copy_handle) {
    w[1] |= 1u << 31;
    w[at++] = (r.pid ? 1u : 0u) | (r.copy_handle ? 2u : 0u);
    if (r.pid)
      at += 2;
    if (r.copy_handle)
      w[at++] = r.copy_handle;
  }
  if (r.path) {
    const uptr p = reinterpret_cast<uptr>(r.path);
    w[at++] = (0x301u << 16) | (static_cast<u32>((p >> 36) & 63u) << 6) |
              (static_cast<u32>((p >> 32) & 15u) << 12);
    w[at++] = static_cast<u32>(p);
  }
  if (r.buffer_size) {
    const uptr p = reinterpret_cast<uptr>(r.buffer);
    w[at++] = static_cast<u32>(r.buffer_size);
    w[at++] = static_cast<u32>(p);
    w[at++] = (r.nonsecure ? 1u : 0u) | (static_cast<u32>((p >> 36) & 0x3FFFFFu) << 2) |
              (static_cast<u32>((p >> 32) & 15u) << 28);
  }
  at = (at + 3u) & ~3u;
  w[at] = 0x49434653u;
  w[at + 2] = r.command;
  if (r.input_size)
    memcpy(w + at + 4, r.input, r.input_size);

  u32 rc = ipc_send(session);
  if (!rc)
    rc = parse_reply(w, r);
  memcpy(w, saved.data(), sizeof(saved));
  return rc;
}

}  // namespace gz::platform
