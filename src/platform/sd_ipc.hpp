#pragma once

#include "core/types.hpp"

namespace gz::platform {

inline constexpr u32 kSdIpcBad = 0xF601u;

struct SdIpcRequest {
  u32 command = 0;
  const char* path = nullptr;
  const void* input = nullptr;
  usize input_size = 0;
  void* output = nullptr;
  usize output_size = 0;
  void* buffer = nullptr;
  usize buffer_size = 0;
  bool receive = false;
  bool nonsecure = false;
  bool pid = false;
  u32 copy_handle = 0;
  u32* out_handle = nullptr;
  bool copy_out = false;
};

// Optional transport hook for host unit testing.
// Passing nullptr restores the default Horizon AArch64 SVC transport.
struct SdIpcTransport {
  void* (*tls)() noexcept = nullptr;
  u32 (*send)(u32 handle) noexcept = nullptr;
  void (*close)(u32 handle) noexcept = nullptr;
};

void sd_ipc_set_transport(const SdIpcTransport* transport) noexcept;

u32 sd_ipc_call(u32 session, const SdIpcRequest& req) noexcept;
void sd_ipc_close(u32 handle) noexcept;

}  // namespace gz::platform
