// Host CMIF/HIPC wire-format & error-handling tests for platform/sd_ipc.cpp
// (ported from master:tests/sd_ipc.c using SdIpcTransport injection).
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>

#include "platform/sd_ipc.hpp"

using namespace gz;
using namespace gz::platform;

namespace {

alignas(16) std::array<u32, 64> g_tls{};
const SdIpcRequest* g_expected = nullptr;
u32 g_mode = 0;
u32 g_closed = 0;

void* mock_tls() noexcept { return g_tls.data(); }

void mock_close(u32 handle) noexcept {
  if (handle)
    ++g_closed;
}

u32 mock_send(u32 handle) noexcept {
  assert(handle == 77);
  const auto& r = *g_expected;

  // Verify HIPC request header & descriptors.
  const u32 type = g_tls[0] & 0xFFFFu;
  const u32 num_send_statics = (g_tls[0] >> 16) & 15u;
  const u32 num_send_bufs = (g_tls[0] >> 20) & 15u;
  const u32 num_recv_bufs = (g_tls[0] >> 24) & 15u;
  assert(type == 4u);  // CmifCommandType_Request
  assert(num_send_statics == (r.path ? 1u : 0u));
  assert(num_send_bufs == ((r.buffer_size && !r.receive) ? 1u : 0u));
  assert(num_recv_bufs == ((r.buffer_size && r.receive) ? 1u : 0u));

  u32 at = 2;
  const bool has_special = (g_tls[1] >> 31) != 0;
  assert(has_special == (r.pid || r.copy_handle != 0));
  if (has_special) {
    const u32 special = g_tls[at++];
    const bool send_pid = (special & 1u) != 0;
    const u32 num_copies = (special >> 1) & 15u;
    assert(send_pid == r.pid);
    assert(num_copies == (r.copy_handle ? 1u : 0u));
    if (send_pid)
      at += 2;
    if (r.copy_handle)
      assert(g_tls[at++] == r.copy_handle);
  }

  if (r.path) {
    const u32 w0 = g_tls[at++];
    const u32 w1 = g_tls[at++];
    const u32 sz = w0 >> 16;
    const uptr addr = static_cast<uptr>(w1) | (static_cast<uptr>((w0 >> 12) & 15u) << 32) |
                      (static_cast<uptr>((w0 >> 6) & 63u) << 36);
    assert(sz == 0x301u);
    assert(addr == reinterpret_cast<uptr>(r.path));
  }

  if (r.buffer_size) {
    const u32 bsize = g_tls[at++];
    const u32 addr_lo = g_tls[at++];
    const u32 flags = g_tls[at++];
    const uptr addr = static_cast<uptr>(addr_lo) | (static_cast<uptr>(flags >> 28) << 32) |
                      (static_cast<uptr>((flags >> 2) & 0x3FFFFFu) << 36);
    assert(bsize == r.buffer_size);
    assert(addr == reinterpret_cast<uptr>(r.buffer));
    assert((flags & 3u) == (r.nonsecure ? 1u : 0u));
  }

  at = (at + 3u) & ~3u;
  assert(g_tls[at] == 0x49434653u);  // "SFCI"
  assert(g_tls[at + 2] == r.command);
  if (r.input_size)
    assert(std::memcmp(g_tls.data() + at + 4, r.input, r.input_size) == 0);

  if (g_mode == 4)
    return 98;

  // Build HIPC reply.
  g_tls.fill(0);
  const bool want_handle = r.out_handle != nullptr;
  const u32 num_copies = (want_handle && r.copy_out) ? 1u : 0u;
  const u32 num_moves = (want_handle && !r.copy_out) ? 1u : 0u;
  u32 rat = 2;
  g_tls[0] = 0;
  g_tls[1] = 12u;
  if (want_handle) {
    g_tls[1] |= 1u << 31;
    g_tls[rat++] = (num_copies << 1) | (num_moves << 5);
    g_tls[rat++] = 88u;
  }
  const u32 raw = (rat + 3u) & ~3u;
  g_tls[raw] = (g_mode == 1) ? 0u : 0x4F434653u;  // "SFCO"
  g_tls[raw + 1] = 0;
  g_tls[raw + 2] = (g_mode == 2) ? 99u : 0u;
  if (g_mode == 3)
    g_tls[1] = (g_tls[1] & ~1023u) | 1u;  // truncated data section
  if (r.output_size)
    std::memset(g_tls.data() + raw + 4, 0x5A, r.output_size);
  return 0;
}

u32 run_req(const SdIpcRequest& r) {
  std::memset(g_tls.data(), 0x39, sizeof(g_tls));
  const auto before = g_tls;
  g_expected = &r;
  const u32 rc = sd_ipc_call(77, r);
  assert(g_tls == before);  // TLS must be restored cleanly
  return rc;
}

}  // namespace

int main() {
  const SdIpcTransport transport{
      .tls = &mock_tls,
      .send = &mock_send,
      .close = &mock_close,
  };
  sd_ipc_set_transport(&transport);

  u64 pid = 0;
  u32 handle = 0;

  // 1. Copy handle + PID request
  assert(run_req({.command = 4, .input = &pid, .input_size = 8, .pid = true, .copy_handle = 0xFFFF8001u}) == 0);

  // 2. Copy-out handle response
  const SdIpcRequest copy_out_req{
      .command = 65004,
      .input = &pid,
      .input_size = 8,
      .pid = true,
      .out_handle = &handle,
      .copy_out = true,
  };
  assert(run_req(copy_out_req) == 0 && handle == 88);

  // 3. Malformed / error replies must fail, zero out_handle, and close leaked handles.
  for (g_mode = 1; g_mode <= 4; ++g_mode) {
    const u32 before_closed = g_closed;
    assert(run_req(copy_out_req) != 0 && handle == 0);
    assert(g_closed == before_closed + (g_mode != 4 ? 1u : 0u));
  }
  g_mode = 0;

  // 4. Send-static path descriptor (42-bit address encoding) + move-out handle
  const auto* fake_path = reinterpret_cast<const char*>(static_cast<uptr>(0x1AB12345678ull));
  assert(run_req({.command = 8, .path = fake_path, .input = &pid, .input_size = 4, .out_handle = &handle}) == 0);
  assert(handle == 88);

  // 5. NonSecure receive & send map buffers + output payload
  alignas(8) std::array<u8, 40> buffer{};
  assert(run_req({.command = 0,
                  .input = &pid,
                  .input_size = 8,
                  .output = &pid,
                  .output_size = 8,
                  .buffer = buffer.data(),
                  .buffer_size = buffer.size(),
                  .receive = true,
                  .nonsecure = true}) == 0);
  assert(pid == 0x5A5A5A5A5A5A5A5Aull);

  assert(run_req({.command = 1,
                  .input = &pid,
                  .input_size = 8,
                  .buffer = buffer.data(),
                  .buffer_size = buffer.size(),
                  .receive = false,
                  .nonsecure = true}) == 0);

  // 6. Invalid argument guards return kSdIpcBad (0xF601)
  assert(sd_ipc_call(0, {.command = 0}) == kSdIpcBad);
  assert(sd_ipc_call(77, {.command = 0, .input_size = 8}) == kSdIpcBad);

  sd_ipc_set_transport(nullptr);
  std::printf("test_sd_ipc: all checks passed\n");
  return 0;
}
