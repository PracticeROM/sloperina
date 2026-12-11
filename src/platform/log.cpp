#include "platform/log.hpp"

#include <array>
#include <cstdarg>

#include "core/types.hpp"
#include "platform/libc_imports.hpp"
#include "platform/svc.hpp"
#include "platform/time.hpp"

namespace gz::platform {

namespace {

constexpr std::string_view kPrefix = "sloperinaGZ: ";

constinit std::array<std::array<char, kLogLineLen>, kLogLines> g_ring{};
constinit usize g_ring_head = 0;

constinit std::array<char, kLogPendingCap> g_pending{};
constinit usize g_pending_len = 0;
constinit unsigned char g_lock = 0;
constinit u32 (*g_frame_counter)() noexcept = nullptr;

void lock_take() noexcept {
  while (__atomic_test_and_set(&g_lock, __ATOMIC_ACQUIRE)) {
  }
}

void lock_release() noexcept { __atomic_clear(&g_lock, __ATOMIC_RELEASE); }

void pending_add(std::string_view text) noexcept {
  lock_take();
  const u64 ms = monotonic_ms();
  const u32 frame = g_frame_counter ? g_frame_counter() : 0u;
  char stamp[40];
  const int stamp_len = snprintf(stamp, sizeof(stamp), "[%5u.%03u f%u] ",
                                 static_cast<unsigned>(ms / 1000ull),
                                 static_cast<unsigned>(ms % 1000ull),
                                 static_cast<unsigned>(frame));
  if (stamp_len > 0) {
    const usize slen = static_cast<usize>(stamp_len);
    if (g_pending_len + slen + text.size() + 1 < g_pending.size()) {
      memcpy(g_pending.data() + g_pending_len, stamp, slen);
      if (!text.empty())
        memcpy(g_pending.data() + g_pending_len + slen, text.data(), text.size());
      g_pending_len += slen + text.size();
      g_pending[g_pending_len++] = '\n';
    }
  }
  lock_release();
}

}  // namespace

void log_set_frame_counter(u32 (*provider)() noexcept) noexcept { g_frame_counter = provider; }

void log_raw(std::string_view msg) noexcept {
  std::array<char, 160> buf{};
  usize pos = 0;
  for (char c : kPrefix)
    buf[pos++] = c;
  for (usize i = 0; i < msg.size() && msg[i] != '\0' && pos < buf.size() - 1; ++i)
    buf[pos++] = msg[i];
  svc::output_debug_string(buf.data(), pos);
}

void log_printf(const char* fmt, ...) noexcept {
  std::array<char, 256> buf{};
  for (usize i = 0; i < kPrefix.size(); ++i)
    buf[i] = kPrefix[i];
  char* message = buf.data() + kPrefix.size();
  const usize message_max = buf.size() - kPrefix.size() - 1;

  std::va_list ap;
  va_start(ap, fmt);
  const int written = vsnprintf(message, buf.size() - kPrefix.size(), fmt, ap);
  va_end(ap);
  if (written < 0)
    return;

  const usize msg_len =
      static_cast<usize>(written) < message_max ? static_cast<usize>(written) : message_max;
  const std::string_view msg(message, msg_len);
  svc::output_debug_string(buf.data(), kPrefix.size() + msg_len);

  // the menu's copy (without the prefix), cut to a line
  lock_take();
  g_ring_head = (g_ring_head + 1) % kLogLines;
  const usize ring_len = msg.size() < (kLogLineLen - 1) ? msg.size() : (kLogLineLen - 1);
  if (ring_len > 0)
    memcpy(g_ring[g_ring_head].data(), msg.data(), ring_len);
  g_ring[g_ring_head][ring_len] = '\0';
  lock_release();

  pending_add(msg);
}

std::string_view log_line(usize index) noexcept {
  if (index >= kLogLines)
    return {};
  const usize slot = (g_ring_head + kLogLines - index) % kLogLines;
  const char* s = g_ring[slot].data();
  if (s[0] == '\0')
    return {};
  return std::string_view(s, strlen(s));
}

usize log_take_pending(std::span<char> out) noexcept {
  if (out.empty())
    return 0;
  lock_take();
  const usize taken = g_pending_len < out.size() ? g_pending_len : out.size();
  if (taken > 0) {
    memcpy(out.data(), g_pending.data(), taken);
    const usize rem = g_pending_len - taken;
    if (rem > 0)
      memmove(g_pending.data(), g_pending.data() + taken, rem);
    g_pending_len = rem;
  }
  lock_release();
  return taken;
}

}  // namespace gz::platform
