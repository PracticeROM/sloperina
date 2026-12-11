#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "core/alloc.hpp"
#include "core/containers.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "platform/sd_ipc.hpp"

namespace gz::platform {

inline constexpr const char* kSdMount = "ootgz";
inline constexpr std::string_view kSdPrefix = "ootgz:";
inline constexpr std::string_view kSdDir = "ootgz:/sloperinaGZ";
inline constexpr std::string_view kSdOldDir = "ootgz:/ootgz";

// A path relative to kSdDir, as a template argument of sd_path().
template <usize N>
struct SdRelPath {
  std::array<char, N> text{};
  consteval SdRelPath(const char (&s)[N]) noexcept {
    for (usize i = 0; i < N; ++i)
      text[i] = s[i];
  }
};

template <SdRelPath Rel>
inline constexpr auto kSdPathChars = [] {
  std::array<char, kSdDir.size() + 1 + Rel.text.size()> out{};
  usize k = 0;
  for (const char c : kSdDir)
    out[k++] = c;
  out[k++] = '/';
  for (usize i = 0; i + 1 < Rel.text.size(); ++i)
    out[k++] = Rel.text[i];
  return out;
}();

// kSdDir joined with Rel: sd_path<"dump/frametrace.txt">() is
// "ootgz:/sloperinaGZ/dump/frametrace.txt" (NUL-terminated).
template <SdRelPath Rel>
constexpr std::string_view sd_path() noexcept {
  return {kSdPathChars<Rel>.data(), kSdPathChars<Rel>.size() - 1};
}

enum class FsError : u8 {
  NotMounted,
  InvalidPath,
  NotFound,
  IoError,
  BufferTooSmall,
  Unsupported,
};

enum class OpenMode : u8 {
  Read = 1,
  Write = 2,
  AllowAppend = 4,
};

using OpenModes = BitFlags<OpenMode>;

constexpr OpenModes operator|(OpenMode a, OpenMode b) noexcept {
  return OpenModes(a) | OpenModes(b);
}

enum class OpenDirMode : u32 {
  Directories = 1,
  Files = 2,
  All = 3,
};

enum class DirEntryType : i8 {
  Directory = 0,
  File = 1,
};

// Matches Horizon nn::fs::DirectoryEntry and FS service IPC wire layout.
struct DirEntry {
  char name[769]{};
  u8 pad0[3]{};
  DirEntryType type = DirEntryType::File;
  u8 pad1[3]{};
  i64 size = 0;

  std::string_view name_view() const noexcept { return cstr_view(name, sizeof(name)); }
  bool is_dot_entry() const noexcept {
    const auto n = name_view();
    return n == "." || n == "..";
  }
};
static_assert(sizeof(DirEntry) == 0x310 && offsetof(DirEntry, size) == 0x308,
              "DirEntry must match nn::fs::DirectoryEntry ABI");

struct FsFileHandle {
  void* raw = nullptr;
  constexpr explicit operator bool() const noexcept { return raw != nullptr; }
};

struct FsDirHandle {
  void* raw = nullptr;
  constexpr explicit operator bool() const noexcept { return raw != nullptr; }
};

class ScopedFile;
class ScopedDir;

// Abstract filesystem interface (implemented by SdFs on Switch 2 and FakeFileSystem on host).
class IFileSystem {
 protected:
  ~IFileSystem() = default;

 public:
  virtual bool mount() noexcept = 0;
  virtual bool is_mounted() const noexcept = 0;

  // One-shot helpers
  [[nodiscard]] virtual Result<void, FsError> create_dir(std::string_view path) noexcept = 0;
  [[nodiscard]] virtual Result<usize, FsError> read_file(std::string_view path, std::span<u8> out) noexcept = 0;
  [[nodiscard]] virtual Result<void, FsError> write_file(std::string_view path, std::span<const u8> data) noexcept = 0;
  [[nodiscard]] virtual Result<void, FsError> delete_file(std::string_view path) noexcept = 0;

  // Streaming / offset file operations
  [[nodiscard]] virtual Result<void, FsError> create_file(std::string_view path, i64 size) noexcept = 0;
  [[nodiscard]] virtual Result<FsFileHandle, FsError> open_file(std::string_view path, OpenModes mode) noexcept = 0;
  [[nodiscard]] virtual Result<i64, FsError> file_size(FsFileHandle h) noexcept = 0;
  [[nodiscard]] virtual Result<usize, FsError> read_at(FsFileHandle h, i64 offset, std::span<u8> out) noexcept = 0;
  [[nodiscard]] virtual Result<void, FsError> write_at(FsFileHandle h, i64 offset, std::span<const u8> data,
                                         bool flush = true) noexcept = 0;
  virtual void close_file(FsFileHandle h) noexcept = 0;

  // Directory enumeration & recursive deletion
  [[nodiscard]] virtual Result<FsDirHandle, FsError> open_dir(std::string_view path,
                                                OpenDirMode mode = OpenDirMode::All) noexcept = 0;
  [[nodiscard]] virtual Result<usize, FsError> read_dir(FsDirHandle h, std::span<DirEntry> out) noexcept = 0;
  virtual void close_dir(FsDirHandle h) noexcept = 0;
  [[nodiscard]] virtual Result<void, FsError> delete_tree(std::string_view path) noexcept = 0;
  virtual bool can_delete_tree() const noexcept = 0;

  [[nodiscard]] Result<ScopedFile, FsError> open_scoped_file(std::string_view path, OpenModes mode) noexcept;
  [[nodiscard]] Result<ScopedDir, FsError> open_scoped_dir(std::string_view path,
                                             OpenDirMode mode = OpenDirMode::All) noexcept;
};

// Move-only RAII ownership of an IFileSystem handle, closed through `Close` on scope exit.
template <typename H, void (IFileSystem::*Close)(H) noexcept>
class ScopedFsHandle {
 public:
  constexpr ScopedFsHandle() noexcept = default;
  ScopedFsHandle(IFileSystem& fs, H handle) noexcept : fs_(&fs), handle_(handle) {}
  ScopedFsHandle(const ScopedFsHandle&) = delete;
  ScopedFsHandle& operator=(const ScopedFsHandle&) = delete;
  ScopedFsHandle(ScopedFsHandle&& o) noexcept
      : fs_(std::exchange(o.fs_, nullptr)), handle_(std::exchange(o.handle_, H{})) {}
  ScopedFsHandle& operator=(ScopedFsHandle&& o) noexcept {
    if (this != &o) {
      close();
      fs_ = std::exchange(o.fs_, nullptr);
      handle_ = std::exchange(o.handle_, H{});
    }
    return *this;
  }
  ~ScopedFsHandle() noexcept { close(); }

  explicit operator bool() const noexcept { return fs_ != nullptr && static_cast<bool>(handle_); }
  H handle() const noexcept { return handle_; }

  void close() noexcept {
    if (fs_ && handle_)
      (fs_->*Close)(handle_);
    fs_ = nullptr;
    handle_ = {};
  }

 protected:
  IFileSystem* fs_ = nullptr;
  H handle_{};
};

// Move-only RAII wrapper for an open streaming file handle.
class ScopedFile : public ScopedFsHandle<FsFileHandle, &IFileSystem::close_file> {
 public:
  using ScopedFsHandle::ScopedFsHandle;

  [[nodiscard]] Result<i64, FsError> size() noexcept {
    return fs_ ? fs_->file_size(handle_) : Err(FsError::IoError);
  }
  [[nodiscard]] Result<usize, FsError> read_at(i64 offset, std::span<u8> out) noexcept {
    return fs_ ? fs_->read_at(handle_, offset, out) : Err(FsError::IoError);
  }
  [[nodiscard]] Result<void, FsError> write_at(i64 offset, std::span<const u8> data, bool flush = true) noexcept {
    return fs_ ? fs_->write_at(handle_, offset, data, flush) : Err(FsError::IoError);
  }
};

// Move-only RAII wrapper for an open directory handle.
class ScopedDir : public ScopedFsHandle<FsDirHandle, &IFileSystem::close_dir> {
 public:
  using ScopedFsHandle::ScopedFsHandle;

  [[nodiscard]] Result<usize, FsError> read(std::span<DirEntry> out) noexcept {
    return fs_ ? fs_->read_dir(handle_, out) : Err(FsError::IoError);
  }
};

inline Result<ScopedFile, FsError> IFileSystem::open_scoped_file(std::string_view path,
                                                                 OpenModes mode) noexcept {
  return open_file(path, mode).transform([this](FsFileHandle h) { return ScopedFile(*this, h); });
}

inline Result<ScopedDir, FsError> IFileSystem::open_scoped_dir(std::string_view path,
                                                               OpenDirMode mode) noexcept {
  return open_dir(path, mode).transform([this](FsDirHandle h) { return ScopedDir(*this, h); });
}

// Creates directory `path` and each missing directory above it, below the mount root.
[[nodiscard]] inline Result<void, FsError> ensure_dir_path(IFileSystem& fs, std::string_view path) noexcept {
  const usize root = path.find(":/");
  if (root == std::string_view::npos)
    return Err(FsError::InvalidPath);
  for (usize i = root + 2; i < path.size(); ++i) {
    if (path[i] != '/')
      continue;
    if (auto made = fs.create_dir(sv_slice(path, 0, i)); !made.has_value())
      return made;
  }
  return fs.create_dir(path);
}

// Appends `data` to the end of `path`, creating the file if needed.
[[nodiscard]] inline Result<void, FsError> append_file(IFileSystem& fs, std::string_view path,
                                         std::span<const u8> data) noexcept {
  constexpr auto kMode = OpenMode::Write | OpenMode::AllowAppend;
  auto file = fs.open_scoped_file(path, kMode);
  if (!file.has_value()) {
    if (auto made = fs.create_file(path, 0); !made.has_value())
      return Err(made.error());
    file = fs.open_scoped_file(path, kMode);
  }
  if (!file.has_value())
    return Err(file.error());
  GZ_TRY(size, file->size());
  return file->write_at(size, data);
}

// Reads a whole file into a fresh heap buffer followed by `pad` zero bytes (e.g. 1 for a NUL
// terminator); files larger than `max_size` fail with BufferTooSmall. The returned size excludes
// the padding.
[[nodiscard]] inline Result<GameBuf, FsError> read_file_alloc(IFileSystem& fs, std::string_view path,
                                                usize max_size, usize pad = 0) noexcept {
  GZ_TRY(file, fs.open_scoped_file(path, OpenMode::Read));
  GZ_TRY(size, file.size());
  if (size <= 0 || static_cast<u64>(size) > max_size)
    return Err(FsError::BufferTooSmall);
  const auto n = static_cast<usize>(size);
  GameBuf buf = GameBuf::alloc(n + pad);
  if (!buf)
    return Err(FsError::IoError);
  GZ_TRY(got, file.read_at(0, buf.span().first(n)));
  std::memset(buf.data() + got, 0, n + pad - got);
  return GameBuf(buf.release(), got);
}

enum class PathRoute : i8 {
  Sdk = 0,
  PrivateSd = 1,
  Rejected = -1,
};

inline bool is_sd_mount_path(std::string_view path) noexcept {
  return path.starts_with("ootgz:") || path.starts_with("sd:");
}

// Validates and strips "ootgz:" / "sd:" prefix for kaiHEN private SD fallback
// (strictly confined to /sloperinaGZ and /ootgz, rejecting traversal and backslashes).
inline bool validate_private_sd_path(std::string_view full_path, char out[0x301]) noexcept {
  std::string_view p = full_path;
  if (p.starts_with("ootgz:"))
    p.remove_prefix(6);
  else if (p.starts_with("sd:"))
    p.remove_prefix(3);
  else
    return false;

  const bool ok_root =
      (p.starts_with("/sloperinaGZ") && (p.size() == 12 || p[12] == '/')) ||
      (p.starts_with("/ootgz") && (p.size() == 6 || p[6] == '/'));
  if (!ok_root || p.size() >= 0x301)
    return false;
  for (usize i = 0; i < p.size(); ++i) {
    if (p[i] == '\\' || p[i] == ':')
      return false;
    if (p[i] == '/') {
      if (i + 1 < p.size() && p[i + 1] == '/')
        return false;
      if (i + 1 < p.size() && p[i + 1] == '.') {
        const bool dot_end = (i + 2 == p.size() || p[i + 2] == '/');
        const bool dotdot_end =
            (i + 2 < p.size() && p[i + 2] == '.' && (i + 3 == p.size() || p[i + 3] == '/'));
        if (dot_end || dotdot_end)
          return false;
      }
    }
  }
  for (usize i = 0; i < 0x301; ++i)
    out[i] = (i < p.size()) ? p[i] : '\0';
  return true;
}

// Decides whether a path goes to nn::fs SDK (e.g. save:, content:, or native SD mount)
// or to kaiHEN private SD IPC.
inline PathRoute route_sd_path(std::string_view path, bool kaihen_active,
                               char out[0x301]) noexcept {
  if (!kaihen_active || !is_sd_mount_path(path))
    return PathRoute::Sdk;
  return validate_private_sd_path(path, out) ? PathRoute::PrivateSd : PathRoute::Rejected;
}

// Base address of the loaded Nintendo SDK module (resolved from nn::fs::OpenFile).
uptr sdk_module() noexcept;

// Save-data commit interception: hooks main's imports of nn::fs::CommitSaveData and nn::fs::Commit
// so `observer` hears of every successful commit (with its mount name). Returns nullptr when either
// is hooked, else an error message (also when the sdk's directory functions are missing).
using SaveCommitObserver = void (*)(std::string_view mount) noexcept;
const char* hook_save_commits(uptr main_base, SaveCommitObserver observer) noexcept;

// Commits `mount` through the sdk's nn::fs::CommitSaveData without notifying the observer; false if
// the hooks weren't installed or the commit failed.
bool commit_save_data(const char* mount) noexcept;

class SdFs final : public IFileSystem {
 public:
  static constexpr usize kMaxPrivateHandles = 64;

  constexpr SdFs() noexcept = default;

  bool mount() noexcept override;
  bool is_mounted() const noexcept override { return mounted_; }

  [[nodiscard]] Result<void, FsError> create_dir(std::string_view path) noexcept override;
  [[nodiscard]] Result<usize, FsError> read_file(std::string_view path, std::span<u8> out) noexcept override;
  [[nodiscard]] Result<void, FsError> write_file(std::string_view path, std::span<const u8> data) noexcept override;
  [[nodiscard]] Result<void, FsError> delete_file(std::string_view path) noexcept override;

  [[nodiscard]] Result<void, FsError> create_file(std::string_view path, i64 size) noexcept override;
  [[nodiscard]] Result<FsFileHandle, FsError> open_file(std::string_view path, OpenModes mode) noexcept override;
  [[nodiscard]] Result<i64, FsError> file_size(FsFileHandle h) noexcept override;
  [[nodiscard]] Result<usize, FsError> read_at(FsFileHandle h, i64 offset, std::span<u8> out) noexcept override;
  [[nodiscard]] Result<void, FsError> write_at(FsFileHandle h, i64 offset, std::span<const u8> data,
                                 bool flush = true) noexcept override;
  void close_file(FsFileHandle h) noexcept override;

  [[nodiscard]] Result<FsDirHandle, FsError> open_dir(std::string_view path,
                                        OpenDirMode mode = OpenDirMode::All) noexcept override;
  [[nodiscard]] Result<usize, FsError> read_dir(FsDirHandle h, std::span<DirEntry> out) noexcept override;
  void close_dir(FsDirHandle h) noexcept override;
  [[nodiscard]] Result<void, FsError> delete_tree(std::string_view path) noexcept override;
  bool can_delete_tree() const noexcept override;

  // Initializes dynamic nn::fs directory symbols from sdk_module() (called lazily).
  bool init_directory_api() noexcept;

 private:
  struct HandleSlot {
    u32 handle = 0;
    u32 generation = 0;
    u8 kind = 0;  // 1 = file, 2 = dir
  };

  void lock() noexcept;
  void unlock() noexcept;
  // Holds the handle-slot lock until the returned guard leaves scope.
  [[nodiscard]] auto locked() noexcept {
    lock();
    return ScopeExit([this]() noexcept { unlock(); });
  }
  u32 session() const noexcept;
  // The shared prologue of every path operation: an SD path needs the SD card mounted (tried once),
  // then picks the route (filling `wire` for PrivateSd); Rejected becomes InvalidPath.
  [[nodiscard]] Result<PathRoute, FsError> route(std::string_view path, char (&wire)[0x301]) noexcept;
  // kaiHEN path command `command` on `wire`, under the lock.
  u32 private_path_call(u32 command, const char (&wire)[0x301], const void* input = nullptr,
                        usize input_size = 0, u32* out_handle = nullptr) noexcept;
  // Opens `wire` (command 8: file, 9: directory) and gives it a tagged handle slot.
  void* private_open(u32 command, const char (&wire)[0x301], int mode, u8 kind) noexcept;
  // An IPC call on the tagged handle `token` (kSdIpcBad when it's stale), under the lock.
  u32 private_handle_call(void* token, u8 kind, SdIpcRequest req) noexcept;
  bool is_tagged(void* p) const noexcept;
  void* alloc_slot(u32 ipc_handle, u8 kind) noexcept;
  HandleSlot* lookup_slot(void* token, u8 kind) noexcept;
  void close_private(void* token, u8 kind) noexcept;

  bool mounted_ = false;
  bool mount_tried_ = false;  // a failed mount isn't tried again
  std::atomic<u32> kaihen_session_{0};
  std::atomic_flag lock_flag_{};
  std::array<HandleSlot, kMaxPrivateHandles> slots_{};
};

SdFs& sd_fs() noexcept;

}  // namespace gz::platform
