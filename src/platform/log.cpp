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
  std::array<char, 512> buf{};
  usize pos = 0;
  for (char c : kPrefix)
    buf[pos++] = c;
  const usize avail = buf.size() - pos - 1;
  const usize n = msg.size() < avail ? msg.size() : avail;
  if (n > 0)
    memcpy(buf.data() + pos, msg.data(), n);
  pos += n;
  if (pos == 0 || buf[pos - 1] != '\n')
    buf[pos++] = '\n';
  svc::output_debug_string(buf.data(), pos);
}

void log_printf(const char* fmt, ...) noexcept {
  std::array<char, 512> buf{};
  usize pos = 0;
  for (char c : kPrefix)
    buf[pos++] = c;

  std::va_list ap;
  va_start(ap, fmt);
  const int written = vsnprintf(buf.data() + pos, buf.size() - pos - 1, fmt, ap);
  va_end(ap);

  if (written < 0)
    return;

  const usize avail = buf.size() - pos - 2;
  const usize msg_len = static_cast<usize>(written) < avail ? static_cast<usize>(written) : avail;
  const std::string_view msg(buf.data() + pos, msg_len);

  usize dbg_len = pos + msg_len;
  if (dbg_len == 0 || buf[dbg_len - 1] != '\n')
    buf[dbg_len++] = '\n';
  svc::output_debug_string(buf.data(), dbg_len);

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
