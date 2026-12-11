#pragma once

#include <span>
#include <string_view>

#include "core/alloc.hpp"
#include "core/types.hpp"

namespace gz::game {

// Finds a named member inside a little-endian SARC archive (pure, host-testable).
std::span<const u8> sarc_find_member(std::span<const u8> sarc, std::string_view name) noexcept;

// Reads a file from the game's mounted RomFS ("content:/...") into a 16-byte-aligned GameBuf.
GameBuf romfs_read(std::string_view path) noexcept;

// Reads and Zstd-decompresses a ".zs" RomFS file (with the game's dictionary of the ID its frame
// names, from Pack/ZsDic.pack.zs) into a move-only GameBuf; empty on an error (logged).
GameBuf romfs_read_zs(std::string_view path) noexcept;

// Frees what romfs_read_zs keeps between calls (the zstd dictionaries).
void romfs_release() noexcept;

// A RomFS file open for reading a piece at a time (move-only, closed with it).
class RomFile {
 public:
  constexpr RomFile() noexcept = default;
  RomFile(const RomFile&) = delete;
  RomFile& operator=(const RomFile&) = delete;
  RomFile(RomFile&& o) noexcept : handle_(o.handle_), open_(o.open_) { o.open_ = false; }
  RomFile& operator=(RomFile&& o) noexcept {
    if (this != &o) {
      close();
      handle_ = o.handle_;
      open_ = o.open_;
      o.open_ = false;
    }
    return *this;
  }
  ~RomFile() noexcept { close(); }

  static RomFile open(std::string_view path) noexcept;
  explicit operator bool() const noexcept { return open_; }
  // The file's size, or -1.
  i64 size() const noexcept;
  // Up to out.size() bytes from `at`: the bytes read, 0 at the end or on an error.
  usize read_at(u64 at, std::span<u8> out) const noexcept;
  void close() noexcept;

 private:
  void* handle_ = nullptr;
  bool open_ = false;
};

}  // namespace gz::game
