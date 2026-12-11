#include "platform/fs.hpp"

#include <cstdint>
#include <limits>

#include "core/alloc.hpp"
#include "core/string.hpp"
#include "platform/got.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "platform/nn_sdk.hpp"
#include "platform/sd_ipc.hpp"
#include "platform/svc.hpp"

namespace gz::platform {

namespace {

constexpr int kWriteFlush = 1;
constexpr u8 kKindFile = 1;
constexpr u8 kKindDir = 2;

using OpenDirFn = u32 (*)(nn::fs::DirectoryHandle*, const char*, int);
using ReadDirFn = u32 (*)(i64*, DirEntry*, nn::fs::DirectoryHandle, i64);
using CloseDirFn = void (*)(nn::fs::DirectoryHandle);
using DeleteTreeFn = u32 (*)(const char*);

constinit OpenDirFn g_sdk_open_dir = nullptr;
constinit ReadDirFn g_sdk_read_dir = nullptr;
constinit CloseDirFn g_sdk_close_dir = nullptr;
constinit DeleteTreeFn g_sdk_delete_tree = nullptr;

constinit SdFs g_sd_fs{};

void close_ipc_handle(u32 h) noexcept { sd_ipc_close(h); }
using ScopedIpcHandle = ScopedHandle<u32, close_ipc_handle, 0u>;

// Rewrites legacy "sd:" prefix to our private mount name "ootgz:" for nn::fs SDK calls.
// Game mounts ("save:", "content:", etc.) and "ootgz:" pass through untouched.
FixedString<0x301> sdk_path(std::string_view path) noexcept {
  FixedString<0x301> out;
  if (path.starts_with("sd:")) {
    out.cat(kSdPrefix, sv_slice(path, 3));
  } else {
    out.cat(path);
  }
  // nn::fs::OpenDirectory aborts with 2002-6005 (InvalidPath) on bare mount roots like "save:".
  if (!out.empty() && out.view().back() == ':')
    out.push_back('/');
  return out;
}

[[nodiscard]] Result<void, FsError> ok_or(bool ok, FsError err) noexcept {
  return ok ? Result<void, FsError>{} : Err(err);
}

// True when [offset, offset + size) fits in an i64 file range.
bool range_fits(i64 offset, usize size) noexcept {
  return static_cast<u64>(size) <=
         static_cast<u64>(std::numeric_limits<i64>::max()) - static_cast<u64>(offset);
}

u32 path_call(u32 session, u32 command, const char path[0x301], const void* input, usize size,
              u32* out_handle) noexcept {
  return sd_ipc_call(session, {.command = command,
                               .path = path,
                               .input = input,
                               .input_size = size,
                               .out_handle = out_handle});
}

using CommitFn = u32 (*)(const char*);
constinit CommitFn g_sdk_commit_save = nullptr;
constinit CommitFn g_next_commit_save = nullptr;
constinit CommitFn g_next_commit = nullptr;
constinit SaveCommitObserver g_commit_observer = nullptr;

u32 hook_commit_save_data(const char* mount) {
  const u32 rc = g_next_commit_save ? g_next_commit_save(mount) : 0u;
  if (rc == 0 && mount && g_commit_observer)
    g_commit_observer(mount);
  return rc;
}

u32 hook_commit(const char* mount) {
  const u32 rc = g_next_commit ? g_next_commit(mount) : 0u;
  if (rc == 0 && mount && g_commit_observer)
    g_commit_observer(mount);
  return rc;
}

}  // namespace

const char* hook_save_commits(uptr main_base, SaveCommitObserver observer) noexcept {
  const uptr sdk = sdk_module();
  if (!sdk)
    return "sdk module not found";
  if (!sd_fs().init_directory_api())
    return "nn::fs directory functions not found in the sdk";
  g_commit_observer = observer;
  auto* commit_save =
      reinterpret_cast<CommitFn>(got_export(sdk, "_ZN2nn2fs14CommitSaveDataEPKc"));
  auto* commit = reinterpret_cast<CommitFn>(got_export(sdk, "_ZN2nn2fs6CommitEPKc"));
  g_sdk_commit_save = commit_save;
  // got_hook publishes the next function before swapping the slot: a commit racing the install
  // still reaches it.
  const char* e1 = commit_save ? got_hook<CommitFn>(main_base, "_ZN2nn2fs14CommitSaveDataEPKc",
                                                    &hook_commit_save_data, g_next_commit_save,
                                                    commit_save)
                               : "CommitSaveData not in the sdk";
  const char* e2 = commit ? got_hook<CommitFn>(main_base, "_ZN2nn2fs6CommitEPKc", &hook_commit,
                                               g_next_commit, commit)
                          : "Commit not in the sdk";
  return e1 && e2 ? e1 : nullptr;
}

bool commit_save_data(const char* mount) noexcept {
  return g_sdk_commit_save != nullptr && g_sdk_commit_save(mount) == 0;
}

uptr sdk_module() noexcept {
  return got_module_of(reinterpret_cast<uptr>(&nn::fs::OpenFile));
}

SdFs& sd_fs() noexcept { return g_sd_fs; }

void SdFs::lock() noexcept {
  while (lock_flag_.test_and_set(std::memory_order_acquire))
    svc::sleep_ns(1000000);
}

void SdFs::unlock() noexcept { lock_flag_.clear(std::memory_order_release); }

u32 SdFs::session() const noexcept { return kaihen_session_.load(std::memory_order_acquire); }

Result<PathRoute, FsError> SdFs::route(std::string_view path, char (&wire)[0x301]) noexcept {
  if (is_sd_mount_path(path) && !mounted_ && !mount())
    return Err(FsError::NotMounted);
  const PathRoute r = route_sd_path(path, session() != 0, wire);
  if (r == PathRoute::Rejected)
    return Err(FsError::InvalidPath);
  return r;
}

u32 SdFs::private_path_call(u32 command, const char (&wire)[0x301], const void* input,
                            usize input_size, u32* out_handle) noexcept {
  const auto guard = locked();
  return path_call(session(), command, wire, input, input_size, out_handle);
}

void* SdFs::private_open(u32 command, const char (&wire)[0x301], int mode, u8 kind) noexcept {
  const auto guard = locked();
  u32 ipc_handle = 0;
  if (path_call(session(), command, wire, &mode, sizeof(mode), &ipc_handle) != 0)
    return nullptr;
  return alloc_slot(ipc_handle, kind);
}

u32 SdFs::private_handle_call(void* token, u8 kind, SdIpcRequest req) noexcept {
  const auto guard = locked();
  HandleSlot* s = lookup_slot(token, kind);
  return s ? sd_ipc_call(s->handle, req) : kSdIpcBad;
}

bool SdFs::is_tagged(void* p) const noexcept {
  return session() != 0 && (reinterpret_cast<uptr>(p) & 1u) != 0;
}

void* SdFs::alloc_slot(u32 ipc_handle, u8 kind) noexcept {
  for (usize i = 0; i < kMaxPrivateHandles; ++i) {
    if (!slots_[i].handle) {
      slots_[i].handle = ipc_handle;
      slots_[i].kind = kind;
      if (!++slots_[i].generation)
        ++slots_[i].generation;
      const uptr token =
          (static_cast<uptr>(slots_[i].generation) << 16) | (static_cast<uptr>(i) << 1) | 1u;
      return reinterpret_cast<void*>(token);
    }
  }
  sd_ipc_close(ipc_handle);
  return nullptr;
}

SdFs::HandleSlot* SdFs::lookup_slot(void* p, u8 kind) noexcept {
  const uptr token = reinterpret_cast<uptr>(p);
  const usize i = (token >> 1) & 63u;
  if (!is_tagged(p) || (token & 0xFF80u) != 0 || (token >> 48) != 0)
    return nullptr;
  HandleSlot* s = &slots_[i];
  return (s->handle && s->kind == kind && s->generation == static_cast<u32>(token >> 16)) ? s
                                                                                          : nullptr;
}

void SdFs::close_private(void* token, u8 kind) noexcept {
  const auto guard = locked();
  if (HandleSlot* s = lookup_slot(token, kind)) {
    sd_ipc_close(s->handle);
    s->handle = 0;
  }
}

bool SdFs::init_directory_api() noexcept {
  if (g_sdk_open_dir)
    return g_sdk_read_dir != nullptr && g_sdk_close_dir != nullptr;
  const uptr sdk = sdk_module();
  if (!sdk)
    return false;
  g_sdk_read_dir = reinterpret_cast<ReadDirFn>(
      got_export(sdk, "_ZN2nn2fs13ReadDirectoryEPlPNS0_14DirectoryEntryENS0_15DirectoryHandleEl"));
  g_sdk_close_dir = reinterpret_cast<CloseDirFn>(
      got_export(sdk, "_ZN2nn2fs14CloseDirectoryENS0_15DirectoryHandleE"));
  g_sdk_delete_tree = reinterpret_cast<DeleteTreeFn>(
      got_export(sdk, "_ZN2nn2fs26DeleteDirectoryRecursivelyEPKc"));
  g_sdk_open_dir = reinterpret_cast<OpenDirFn>(
      got_export(sdk, "_ZN2nn2fs13OpenDirectoryEPNS0_15DirectoryHandleEPKci"));
  return g_sdk_open_dir != nullptr && g_sdk_read_dir != nullptr && g_sdk_close_dir != nullptr;
}

bool SdFs::can_delete_tree() const noexcept {
  return g_sdk_delete_tree != nullptr || session() != 0;
}

bool SdFs::mount() noexcept {
  if (mounted_ || session() != 0) {
    mounted_ = true;
    return true;
  }
  if (mount_tried_)
    return false;
  mount_tried_ = true;
  if (nn::fs::MountSdCard(kSdMount) == 0 || nn::fs::MountSdCardForDebug(kSdMount) == 0) {
    mounted_ = true;
    return true;
  }

  // Fallback: kaiHEN homebrew SD session via nn::sm::GetServiceHandle.
  const uptr sdk = sdk_module();
  if (!sdk)
    return false;
  using GetServiceFn = u32 (*)(u32*, const char*, usize);
  auto get_service = reinterpret_cast<GetServiceFn>(
      got_export(sdk, "_ZN2nn2sm16GetServiceHandleEPNS_3svc6HandleEPKcm"));
  if (!get_service)
    return false;

  constexpr u32 kRoInit = 4;
  constexpr u32 kRoOpenHomebrew = 65004;
  constexpr u32 kHenFsRoot = 16;
  constexpr u32 kFsOpenSd = 18;
  ScopedIpcHandle ro, hen, root, sd;
  u64 pid = 0;
  u32 rc = get_service(ro.put(), "ldr:ro", 6);
  if (!rc) {
    rc = sd_ipc_call(ro.get(), {.command = kRoInit,
                                .input = &pid,
                                .input_size = sizeof(pid),
                                .pid = true,
                                .copy_handle = 0xFFFF8001u});
  }
  if (!rc) {
    rc = sd_ipc_call(ro.get(), {.command = kRoOpenHomebrew,
                                .input = &pid,
                                .input_size = sizeof(pid),
                                .pid = true,
                                .out_handle = hen.put(),
                                .copy_out = true});
  }
  if (!rc) {
    rc = sd_ipc_call(hen.get(),
                     {.command = kHenFsRoot, .out_handle = root.put(), .copy_out = true});
  }
  if (!rc) {
    rc = sd_ipc_call(root.get(), {.command = kFsOpenSd, .out_handle = sd.put()});
  }
  if (rc) {
    log_printf("settings: kaiHEN SD mount failed (0x%08x)", rc);
    return false;
  }
  kaihen_session_.store(sd.release(), std::memory_order_release);
  mounted_ = true;
  log_printf("settings: SD mounted through kaiHEN");
  return true;
}

Result<void, FsError> SdFs::create_dir(std::string_view path) noexcept {
  char wire[0x301];
  GZ_TRY(r, route(path, wire));
  if (r == PathRoute::PrivateSd) {
    const u32 rc = private_path_call(2, wire);
    return ok_or(rc == 0 || (rc & 0x1FFu) == 2u, FsError::IoError);
  }

  const auto cpath = sdk_path(path);
  const u32 rc = nn::fs::CreateDirectory(cpath.c_str());
  return ok_or(rc == 0 || (rc & 0x1FFu) == 2u, FsError::IoError);
}

Result<void, FsError> SdFs::create_file(std::string_view path, i64 size) noexcept {
  if (size < 0)
    return Err(FsError::InvalidPath);
  char wire[0x301];
  GZ_TRY(r, route(path, wire));
  if (r == PathRoute::PrivateSd) {
    struct CreateIn {
      u32 option;
      u32 pad;
      i64 size;
    };
    const CreateIn in{0, 0, size};
    const u32 rc = private_path_call(0, wire, &in, sizeof(in));
    return ok_or(rc == 0, FsError::IoError);
  }

  const auto cpath = sdk_path(path);
  return ok_or(nn::fs::CreateFile(cpath.c_str(), static_cast<long>(size)) == 0, FsError::IoError);
}

Result<void, FsError> SdFs::delete_file(std::string_view path) noexcept {
  char wire[0x301];
  GZ_TRY(r, route(path, wire));
  if (r == PathRoute::PrivateSd) {
    const u32 rc = private_path_call(1, wire);
    return ok_or(rc == 0, FsError::NotFound);
  }

  const auto cpath = sdk_path(path);
  return ok_or(nn::fs::DeleteFile(cpath.c_str()) == 0, FsError::NotFound);
}

Result<void, FsError> SdFs::delete_tree(std::string_view path) noexcept {
  char wire[0x301];
  GZ_TRY(r, route(path, wire));
  if (r == PathRoute::PrivateSd) {
    return ok_or(private_path_call(4, wire) == 0, FsError::IoError);
  }

  init_directory_api();
  if (!g_sdk_delete_tree)
    return Err(FsError::Unsupported);
  const auto cpath = sdk_path(path);
  return ok_or(g_sdk_delete_tree(cpath.c_str()) == 0, FsError::IoError);
}

Result<FsFileHandle, FsError> SdFs::open_file(std::string_view path, OpenModes mode) noexcept {
  const int raw_mode = static_cast<int>(mode.raw());
  char wire[0x301];
  GZ_TRY(r, route(path, wire));
  if (r == PathRoute::PrivateSd) {
    void* token = private_open(8, wire, raw_mode, kKindFile);
    if (!token)
      return Err(FsError::NotFound);
    return FsFileHandle{token};
  }

  const auto cpath = sdk_path(path);
  nn::fs::FileHandle fh{};
  if (nn::fs::OpenFile(&fh, cpath.c_str(), raw_mode) != 0)
    return Err(FsError::NotFound);
  return FsFileHandle{fh.handle};
}

Result<i64, FsError> SdFs::file_size(FsFileHandle h) noexcept {
  if (!h)
    return Err(FsError::IoError);
  if (is_tagged(h.raw)) {
    i64 out_size = 0;
    const u32 rc = private_handle_call(h.raw, kKindFile,
                                       {.command = 4,
                                        .output = &out_size,
                                        .output_size = sizeof(out_size)});
    if (rc != 0 || out_size < 0)
      return Err(FsError::IoError);
    return out_size;
  }

  long out_size = 0;
  if (nn::fs::GetFileSize(&out_size, nn::fs::FileHandle{h.raw}) != 0 || out_size < 0)
    return Err(FsError::IoError);
  return static_cast<i64>(out_size);
}

Result<usize, FsError> SdFs::read_at(FsFileHandle h, i64 offset, std::span<u8> out) noexcept {
  if (!h || offset < 0)
    return Err(FsError::IoError);
  if (out.empty())
    return static_cast<usize>(0);
  if (!range_fits(offset, out.size()))
    return Err(FsError::IoError);

  if (is_tagged(h.raw)) {
    struct ReadIn {
      u32 option;
      u32 pad;
      i64 offset;
      u64 size;
    };
    const ReadIn in{0, 0, offset, static_cast<u64>(out.size())};
    u64 got = 0;
    const u32 rc = private_handle_call(h.raw, kKindFile,
                                       {.command = 0,
                                        .input = &in,
                                        .input_size = sizeof(in),
                                        .output = &got,
                                        .output_size = sizeof(got),
                                        .buffer = out.data(),
                                        .buffer_size = out.size(),
                                        .receive = true,
                                        .nonsecure = true});
    if (rc != 0 || got > out.size())
      return Err(FsError::IoError);
    return static_cast<usize>(got);
  }

  unsigned long got = 0;
  const u32 rc = nn::fs::ReadFile(&got, nn::fs::FileHandle{h.raw}, static_cast<long>(offset),
                                  out.data(), static_cast<unsigned long>(out.size()));
  if (rc != 0 || got > out.size())
    return Err(FsError::IoError);
  return static_cast<usize>(got);
}

Result<void, FsError> SdFs::write_at(FsFileHandle h, i64 offset, std::span<const u8> data,
                                     bool flush) noexcept {
  if (!h || offset < 0)
    return Err(FsError::IoError);
  if (data.empty())
    return {};
  if (!range_fits(offset, data.size()))
    return Err(FsError::IoError);

  const u32 opt_flags = flush ? static_cast<u32>(kWriteFlush) : 0u;
  if (is_tagged(h.raw)) {
    struct WriteIn {
      u32 option;
      u32 pad;
      i64 offset;
      u64 size;
    };
    const WriteIn in{opt_flags, 0, offset, static_cast<u64>(data.size())};
    const u32 rc = private_handle_call(h.raw, kKindFile,
                                       {.command = 1,
                                        .input = &in,
                                        .input_size = sizeof(in),
                                        .buffer = const_cast<u8*>(data.data()),
                                        .buffer_size = data.size(),
                                        .receive = false,
                                        .nonsecure = true});
    return ok_or(rc == 0, FsError::IoError);
  }

  const nn::fs::WriteOption opt{static_cast<int>(opt_flags)};
  const u32 rc = nn::fs::WriteFile(nn::fs::FileHandle{h.raw}, static_cast<long>(offset),
                                   data.data(), static_cast<unsigned long>(data.size()), opt);
  return ok_or(rc == 0, FsError::IoError);
}

void SdFs::close_file(FsFileHandle h) noexcept {
  if (!h)
    return;
  if (is_tagged(h.raw))
    close_private(h.raw, kKindFile);
  else
    nn::fs::CloseFile(nn::fs::FileHandle{h.raw});
}

Result<FsDirHandle, FsError> SdFs::open_dir(std::string_view path, OpenDirMode mode) noexcept {
  const int raw_mode = static_cast<int>(mode);
  char wire[0x301];
  GZ_TRY(r, route(path, wire));
  if (r == PathRoute::PrivateSd) {
    void* token = private_open(9, wire, raw_mode, kKindDir);
    if (!token)
      return Err(FsError::NotFound);
    return FsDirHandle{token};
  }

  if (!init_directory_api())
    return Err(FsError::Unsupported);
  const auto cpath = sdk_path(path);
  nn::fs::DirectoryHandle dh{};
  if (g_sdk_open_dir(&dh, cpath.c_str(), raw_mode) != 0)
    return Err(FsError::NotFound);
  return FsDirHandle{dh.handle};
}

Result<usize, FsError> SdFs::read_dir(FsDirHandle h, std::span<DirEntry> out) noexcept {
  if (!h || out.empty())
    return static_cast<usize>(0);
  if (out.size() > static_cast<usize>(UINT32_MAX) / sizeof(DirEntry))
    return Err(FsError::IoError);

  if (is_tagged(h.raw)) {
    i64 count = 0;
    const u32 rc = private_handle_call(h.raw, kKindDir,
                                       {.command = 0,
                                        .output = &count,
                                        .output_size = sizeof(count),
                                        .buffer = out.data(),
                                        .buffer_size = out.size() * sizeof(DirEntry),
                                        .receive = true,
                                        .nonsecure = false});
    if (rc != 0 || count < 0 || static_cast<usize>(count) > out.size())
      return Err(FsError::IoError);
    return static_cast<usize>(count);
  }

  if (!g_sdk_read_dir)
    return Err(FsError::Unsupported);
  i64 count = 0;
  const u32 rc =
      g_sdk_read_dir(&count, out.data(), nn::fs::DirectoryHandle{h.raw}, static_cast<i64>(out.size()));
  if (rc != 0 || count < 0 || static_cast<usize>(count) > out.size())
    return Err(FsError::IoError);
  return static_cast<usize>(count);
}

void SdFs::close_dir(FsDirHandle h) noexcept {
  if (!h)
    return;
  if (is_tagged(h.raw))
    close_private(h.raw, kKindDir);
  else if (g_sdk_close_dir)
    g_sdk_close_dir(nn::fs::DirectoryHandle{h.raw});
}

Result<usize, FsError> SdFs::read_file(std::string_view path, std::span<u8> out) noexcept {
  GZ_TRY(sf, open_scoped_file(path, OpenMode::Read));
  GZ_TRY(fsize, sf.size());
  if (static_cast<usize>(fsize) > out.size())
    return Err(FsError::BufferTooSmall);
  return sf.read_at(0, out.subspan(0, static_cast<usize>(fsize)));
}

Result<void, FsError> SdFs::write_file(std::string_view path, std::span<const u8> data) noexcept {
  if (is_sd_mount_path(path) && !mounted_ && !mount())
    return Err(FsError::NotMounted);
  (void)delete_file(path);
  if (auto cr = create_file(path, static_cast<i64>(data.size())); !cr.has_value())
    return cr;
  GZ_TRY(sf, open_scoped_file(path, OpenMode::Write | OpenMode::AllowAppend));
  return sf.write_at(0, data, true);
}

}  // namespace gz::platform
