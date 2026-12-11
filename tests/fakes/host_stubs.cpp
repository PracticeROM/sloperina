// Minimal host-only stubs for Switch-2-only symbols referenced by app/ & features/
// when linking real .cpp files into host unit tests.
#include "app/runtime.hpp"
#include "game/romfs.hpp"
#include "game/zstd.hpp"
#include "render/gpu_ui.hpp"
#include "platform/fs.hpp"
#include "platform/got.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"
#include "platform/svc.hpp"
#include "platform/swkbd.hpp"
#include "platform/time.hpp"
#include "fakes/fake_svc.hpp"

namespace gz::test {
namespace {
constinit FakeSvc g_fake_svc{};
}  // namespace
FakeSvc& fake_svc() noexcept { return g_fake_svc; }
}  // namespace gz::test

namespace gz::platform {

namespace {
constinit SafeMem g_dummy_safe_mem{};
constinit NpadInput g_dummy_input{};
constinit SdFs g_dummy_sdfs{};
}  // namespace

void SafeMem::begin_frame() noexcept {}
bool SafeMem::is_mapped(uptr, usize, MemPerms) noexcept { return false; }
Result<void, MemError> SafeMem::read_bytes(uptr, std::span<u8>) noexcept {
  return Err(MemError::Unmapped);
}
Result<void, MemError> SafeMem::write_bytes(uptr, std::span<const u8>) noexcept {
  return Err(MemError::Unmapped);
}
SafeMem& safe_mem() noexcept { return g_dummy_safe_mem; }

void NpadInput::update() noexcept {}
const char* NpadInput::hook_game(uptr) noexcept { return nullptr; }
void NpadInput::filter_game_states(void* states, int count) const noexcept {
  filter_npad_states(arbitrator_, states, count);
}
NpadInput& npad_input() noexcept { return g_dummy_input; }

uptr sdk_module() noexcept { return 0; }
bool SdFs::mount() noexcept { return false; }
bool SdFs::init_directory_api() noexcept { return false; }
bool SdFs::can_delete_tree() const noexcept { return false; }
Result<void, FsError> SdFs::create_dir(std::string_view) noexcept {
  return Err(FsError::NotMounted);
}
Result<void, FsError> SdFs::create_file(std::string_view, i64) noexcept {
  return Err(FsError::NotMounted);
}
Result<usize, FsError> SdFs::read_file(std::string_view, std::span<u8>) noexcept {
  return Err(FsError::NotMounted);
}
Result<void, FsError> SdFs::write_file(std::string_view, std::span<const u8>) noexcept {
  return Err(FsError::NotMounted);
}
Result<void, FsError> SdFs::delete_file(std::string_view) noexcept {
  return Err(FsError::NotMounted);
}
Result<FsFileHandle, FsError> SdFs::open_file(std::string_view, OpenModes) noexcept {
  return Err(FsError::NotMounted);
}
Result<i64, FsError> SdFs::file_size(FsFileHandle) noexcept { return Err(FsError::NotMounted); }
Result<usize, FsError> SdFs::read_at(FsFileHandle, i64, std::span<u8>) noexcept {
  return Err(FsError::NotMounted);
}
Result<void, FsError> SdFs::write_at(FsFileHandle, i64, std::span<const u8>, bool) noexcept {
  return Err(FsError::NotMounted);
}
void SdFs::close_file(FsFileHandle) noexcept {}
Result<FsDirHandle, FsError> SdFs::open_dir(std::string_view, OpenDirMode) noexcept {
  return Err(FsError::NotMounted);
}
Result<usize, FsError> SdFs::read_dir(FsDirHandle, std::span<DirEntry>) noexcept {
  return Err(FsError::NotMounted);
}
void SdFs::close_dir(FsDirHandle) noexcept {}
Result<void, FsError> SdFs::delete_tree(std::string_view) noexcept {
  return Err(FsError::NotMounted);
}
SdFs& sd_fs() noexcept { return g_dummy_sdfs; }

uptr* got_slot(uptr, std::string_view) noexcept { return nullptr; }
const char* got_hook(uptr, std::string_view, void*, void*, void**) noexcept { return "host stub"; }
void* got_export(uptr, std::string_view) noexcept { return nullptr; }
uptr got_module_of(uptr) noexcept { return 0; }

void log_raw(std::string_view) noexcept {}
void log_printf(const char*, ...) noexcept {}
std::string_view log_line(usize) noexcept { return {}; }
usize log_take_pending(std::span<char>) noexcept { return 0; }
void log_set_frame_counter(u32 (*)() noexcept) noexcept {}

std::optional<CalendarTime> now_calendar() noexcept { return std::nullopt; }
u64 monotonic_ticks() noexcept { return 0; }
u64 tick_frequency() noexcept { return 19200000ull; }
u64 ticks_to_ms(u64 ticks) noexcept {
  return (ticks / 19200000ull) * 1000ull + ((ticks % 19200000ull) * 1000ull) / 19200000ull;
}
u64 monotonic_ms() noexcept { return 0; }

Result<void, SwkbdError> show_swkbd(std::string_view, std::string_view, usize,
                                    FixedString<64>&) noexcept {
  return Err(SwkbdError::Unavailable);
}

namespace svc {
// Mapped regions come from fake_svc(); the gaps between them are reported as unmapped (perm 0),
// as Horizon does, up to the end of a 48-bit address space.
u32 query_memory(MemInfo* info, u64 addr) noexcept {
  const test::FakeSvc& f = test::fake_svc();
  if (!info || f.region_count == 0)
    return 1u;
  constexpr u64 kSpaceEnd = 1ull << 48;
  if (addr >= kSpaceEnd)
    return 1u;
  u64 gap_start = 0;
  for (usize i = 0; i < f.region_count; ++i) {
    const test::FakeSvcRegion& r = f.regions[i];
    if (addr < r.addr) {
      *info = MemInfo{.addr = gap_start, .size = r.addr - gap_start};
      return 0u;
    }
    if (addr < r.addr + r.size) {
      *info = MemInfo{.addr = r.addr, .size = r.size, .perm = r.perm};
      return 0u;
    }
    gap_start = r.addr + r.size;
  }
  *info = MemInfo{.addr = gap_start, .size = kSpaceEnd - gap_start};
  return 0u;
}
void sleep_ns(i64) noexcept {}
bool get_info(u32 type, u64, u64* out) noexcept {
  const test::FakeSvc& f = test::fake_svc();
  if (!out || type >= test::kFakeSvcInfoMax || !f.info_set[type])
    return false;
  *out = f.info[type];
  return true;
}
void output_debug_string(const char*, usize) noexcept {}
u64 tick() noexcept { return 0; }
u64 tick_freq() noexcept { return 19200000ull; }
}  // namespace svc

}  // namespace gz::platform

namespace gz::app {
namespace {
constinit RuntimeState g_host_runtime{};
}
const RuntimeState& runtime_state() noexcept { return g_host_runtime; }
}  // namespace gz::app

namespace gz::game {
std::span<const u8> sarc_find_member(std::span<const u8>, std::string_view) noexcept { return {}; }
GameBuf romfs_read_zs(std::string_view) noexcept { return {}; }
void romfs_release() noexcept {}
RomFile RomFile::open(std::string_view) noexcept { return {}; }
i64 RomFile::size() const noexcept { return -1; }
usize RomFile::read_at(u64, std::span<u8>) const noexcept { return 0; }
void RomFile::close() noexcept { open_ = false; }
const char kZstdNoMemory[] = "out of memory";
ZstdStream* zstd_stream_new(ZstdRead, void*, const char** why) noexcept {
  *why = "host stub";
  return nullptr;
}
int zstd_stream_step(ZstdStream*, usize, ZstdSink, void*, const char** why) noexcept {
  *why = "host stub";
  return -1;
}
void zstd_stream_free(ZstdStream*) noexcept {}
}  // namespace gz::game

namespace gz::render {
bool gpu_ui_ready() noexcept { return false; }
struct NvnTraceHooks;
void nvn_request_texdump(uptr, int) noexcept {}
void nvn_texdump_write() noexcept {}
bool nvn_texture_info(uptr, int&, int&, int&) noexcept { return false; }
void nvn_set_trace_hooks(const NvnTraceHooks*) noexcept {}
void nvn_set_hud_test(uptr, uptr, int) noexcept {}
usize nvn_hud_binds(std::span<uptr>, std::span<int>) noexcept { return 0; }
void nvn_hud_bind_log(StringSink&) noexcept {}
}  // namespace gz::render
