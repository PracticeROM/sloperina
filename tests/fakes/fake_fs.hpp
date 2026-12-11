#pragma once

#include <algorithm>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "platform/fs.hpp"

namespace gz::test {

class FakeFileSystem final : public platform::IFileSystem {
 public:
  bool mount() noexcept override {
    mounted_ = true;
    return true;
  }

  bool is_mounted() const noexcept override { return mounted_; }
  void unmount_for_test() noexcept { mounted_ = false; }

  Result<void, platform::FsError> create_dir(std::string_view path) noexcept override {
    dirs_.insert(normalize(path));
    return {};
  }

  Result<void, platform::FsError> create_file(std::string_view path, i64 size) noexcept override {
    if (size < 0)
      return Err(platform::FsError::InvalidPath);
    files_[normalize(path)].assign(static_cast<usize>(size), 0);
    return {};
  }

  Result<usize, platform::FsError> read_file(std::string_view path,
                                             std::span<u8> out) noexcept override {
    auto it = files_.find(normalize(path));
    if (it == files_.end())
      return Err(platform::FsError::NotFound);
    if (it->second.size() > out.size())
      return Err(platform::FsError::BufferTooSmall);
    if (!it->second.empty())
      std::memcpy(out.data(), it->second.data(), it->second.size());
    return it->second.size();
  }

  Result<void, platform::FsError> write_file(std::string_view path,
                                             std::span<const u8> data) noexcept override {
    files_[normalize(path)].assign(data.begin(), data.end());
    return {};
  }

  Result<void, platform::FsError> delete_file(std::string_view path) noexcept override {
    auto it = files_.find(normalize(path));
    if (it == files_.end())
      return Err(platform::FsError::NotFound);
    files_.erase(it);
    return {};
  }

  Result<platform::FsFileHandle, platform::FsError> open_file(
      std::string_view path, platform::OpenModes mode) noexcept override {
    const std::string key = normalize(path);
    if (files_.find(key) == files_.end())
      return Err(platform::FsError::NotFound);
    const usize id = ++next_handle_;
    open_files_[id] = OpenFile{key, mode};
    return platform::FsFileHandle{reinterpret_cast<void*>(id)};
  }

  Result<i64, platform::FsError> file_size(platform::FsFileHandle h) noexcept override {
    auto it = open_files_.find(reinterpret_cast<usize>(h.raw));
    if (it == open_files_.end())
      return Err(platform::FsError::IoError);
    auto fit = files_.find(it->second.path);
    if (fit == files_.end())
      return Err(platform::FsError::NotFound);
    return static_cast<i64>(fit->second.size());
  }

  Result<usize, platform::FsError> read_at(platform::FsFileHandle h, i64 offset,
                                           std::span<u8> out) noexcept override {
    if (offset < 0)
      return Err(platform::FsError::IoError);
    auto it = open_files_.find(reinterpret_cast<usize>(h.raw));
    if (it == open_files_.end() || !it->second.mode.has(platform::OpenMode::Read))
      return Err(platform::FsError::IoError);
    auto fit = files_.find(it->second.path);
    if (fit == files_.end())
      return Err(platform::FsError::NotFound);
    const usize off = static_cast<usize>(offset);
    if (off >= fit->second.size())
      return static_cast<usize>(0);
    const usize n = std::min(out.size(), fit->second.size() - off);
    if (n > 0)
      std::memcpy(out.data(), fit->second.data() + off, n);
    return n;
  }

  Result<void, platform::FsError> write_at(platform::FsFileHandle h, i64 offset,
                                           std::span<const u8> data,
                                           bool /*flush*/) noexcept override {
    if (offset < 0)
      return Err(platform::FsError::IoError);
    auto it = open_files_.find(reinterpret_cast<usize>(h.raw));
    if (it == open_files_.end() || !it->second.mode.has(platform::OpenMode::Write))
      return Err(platform::FsError::IoError);
    auto fit = files_.find(it->second.path);
    if (fit == files_.end())
      return Err(platform::FsError::NotFound);
    const usize off = static_cast<usize>(offset);
    const usize end = off + data.size();
    if (end > fit->second.size()) {
      if (!it->second.mode.has(platform::OpenMode::AllowAppend))
        return Err(platform::FsError::IoError);
      fit->second.resize(end, 0);
    }
    if (!data.empty())
      std::memcpy(fit->second.data() + off, data.data(), data.size());
    return {};
  }

  void close_file(platform::FsFileHandle h) noexcept override {
    open_files_.erase(reinterpret_cast<usize>(h.raw));
  }

  Result<platform::FsDirHandle, platform::FsError> open_dir(
      std::string_view path, platform::OpenDirMode mode) noexcept override {
    const std::string dir = normalize(path);
    const std::string prefix = dir.ends_with('/') ? dir : (dir + "/");
    if (!dir_exists(dir, prefix))
      return Err(platform::FsError::NotFound);
    std::vector<platform::DirEntry> entries;
    std::set<std::string> seen_dirs;

    const bool want_dirs =
        (static_cast<u32>(mode) & static_cast<u32>(platform::OpenDirMode::Directories)) != 0;
    const bool want_files =
        (static_cast<u32>(mode) & static_cast<u32>(platform::OpenDirMode::Files)) != 0;

    auto add_entry = [&](const std::string& name, platform::DirEntryType type, i64 size) {
      platform::DirEntry e{};
      const usize n = std::min(name.size(), sizeof(e.name) - 1);
      std::memcpy(e.name, name.data(), n);
      e.name[n] = '\0';
      e.type = type;
      e.size = size;
      entries.push_back(e);
    };

    if (want_dirs) {
      for (const auto& d : dirs_) {
        if (d.starts_with(prefix) && d.size() > prefix.size()) {
          const std::string rem = d.substr(prefix.size());
          const usize slash = rem.find('/');
          const std::string child = (slash == std::string::npos) ? rem : rem.substr(0, slash);
          if (!child.empty() && seen_dirs.insert(child).second)
            add_entry(child, platform::DirEntryType::Directory, 0);
        }
      }
      for (const auto& [f, _] : files_) {
        if (f.starts_with(prefix)) {
          const std::string rem = f.substr(prefix.size());
          const usize slash = rem.find('/');
          if (slash != std::string::npos) {
            const std::string child = rem.substr(0, slash);
            if (!child.empty() && seen_dirs.insert(child).second)
              add_entry(child, platform::DirEntryType::Directory, 0);
          }
        }
      }
    }

    if (want_files) {
      for (const auto& [f, bytes] : files_) {
        if (f.starts_with(prefix)) {
          const std::string rem = f.substr(prefix.size());
          if (!rem.empty() && rem.find('/') == std::string::npos)
            add_entry(rem, platform::DirEntryType::File, static_cast<i64>(bytes.size()));
        }
      }
    }

    const usize id = ++next_handle_;
    open_dirs_[id] = OpenDir{std::move(entries), 0};
    return platform::FsDirHandle{reinterpret_cast<void*>(id)};
  }

  Result<usize, platform::FsError> read_dir(platform::FsDirHandle h,
                                            std::span<platform::DirEntry> out) noexcept override {
    auto it = open_dirs_.find(reinterpret_cast<usize>(h.raw));
    if (it == open_dirs_.end())
      return Err(platform::FsError::IoError);
    auto& od = it->second;
    usize count = 0;
    while (count < out.size() && od.cursor < od.entries.size()) {
      out[count++] = od.entries[od.cursor++];
    }
    return count;
  }

  void close_dir(platform::FsDirHandle h) noexcept override {
    open_dirs_.erase(reinterpret_cast<usize>(h.raw));
  }

  Result<void, platform::FsError> delete_tree(std::string_view path) noexcept override {
    const std::string dir = normalize(path);
    const std::string prefix = dir.ends_with('/') ? dir : (dir + "/");
    for (auto it = files_.begin(); it != files_.end();) {
      if (it->first == dir || it->first.starts_with(prefix))
        it = files_.erase(it);
      else
        ++it;
    }
    for (auto it = dirs_.begin(); it != dirs_.end();) {
      if (*it == dir || it->starts_with(prefix))
        it = dirs_.erase(it);
      else
        ++it;
    }
    return {};
  }

  bool can_delete_tree() const noexcept override { return true; }

  std::string read_text(std::string_view path) const {
    auto it = files_.find(normalize(path));
    if (it == files_.end())
      return {};
    return std::string(reinterpret_cast<const char*>(it->second.data()), it->second.size());
  }

  bool exists(std::string_view path) const {
    const std::string key = normalize(path);
    return files_.find(key) != files_.end() || dirs_.find(key) != dirs_.end();
  }

  usize open_file_count() const noexcept { return open_files_.size(); }
  usize open_dir_count() const noexcept { return open_dirs_.size(); }

 private:
  struct OpenFile {
    std::string path;
    platform::OpenModes mode;
  };
  struct OpenDir {
    std::vector<platform::DirEntry> entries;
    usize cursor = 0;
  };

  // a mount's root, a folder made, or one with something in it
  bool dir_exists(const std::string& dir, const std::string& prefix) const {
    if (dir.ends_with(":/") || dirs_.contains(dir))
      return true;
    for (const auto& d : dirs_)
      if (d.starts_with(prefix))
        return true;
    for (const auto& [f, _] : files_)
      if (f.starts_with(prefix))
        return true;
    return false;
  }

  static std::string normalize(std::string_view path) {
    std::string s(path);
    while (s.size() > 1 && s.back() == '/' && !s.ends_with(":/"))
      s.pop_back();
    return s;
  }

  bool mounted_ = false;
  usize next_handle_ = 100;
  std::set<std::string> dirs_;
  std::map<std::string, std::vector<u8>> files_;
  std::map<usize, OpenFile> open_files_;
  std::map<usize, OpenDir> open_dirs_;
};

}  // namespace gz::test
