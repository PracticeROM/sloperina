#include "game/romfs.hpp"

#include <array>

#include "core/binary.hpp"
#include "core/string.hpp"
#include "game/zstd.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"
#include "platform/nn_sdk.hpp"

namespace gz::game {

namespace {
constexpr usize kFileAlign = 16;
constexpr usize kMaxRomfsFile = 64u << 20;
constexpr int kFsRead = 1;
}  // namespace

std::span<const u8> sarc_find_member(std::span<const u8> sarc, std::string_view name) noexcept {
  if (sarc.size() < 0x20)
    return {};
  BinaryReader r(sarc);
  auto magic = r.read_le<u32>();
  auto hdr_len = r.read_le<u16>();
  auto bom = r.read_le<u16>();
  auto file_size = r.read_le<u32>();
  auto data_off = r.read_le<u32>();
  if (!magic || *magic != 0x43524153u || !bom || *bom != 0xFEFFu || !hdr_len || !file_size ||
      !data_off || *data_off > sarc.size()) {
    return {};
  }

  const usize sfat_off = *hdr_len;
  if (sfat_off + 0x0C > sarc.size())
    return {};
  BinaryReader sfat(sarc.subspan(sfat_off));
  auto sfat_magic = sfat.read_le<u32>();
  auto sfat_hdr = sfat.read_le<u16>();
  auto node_count = sfat.read_le<u16>();
  (void)sfat.skip(4);  // hash key
  if (!sfat_magic || *sfat_magic != 0x54414653u || !sfat_hdr || !node_count)
    return {};

  const usize nodes_off = sfat_off + *sfat_hdr;
  const usize sfnt_off = nodes_off + static_cast<usize>(*node_count) * 0x10u;
  if (sfnt_off + 8 > sarc.size())
    return {};
  const usize names_base = sfnt_off + 8u;

  for (u16 i = 0; i < *node_count; ++i) {
    BinaryReader nr(sarc.subspan(nodes_off + static_cast<usize>(i) * 0x10u, 0x10));
    (void)nr.skip(4);  // name hash
    auto attrs = nr.read_le<u32>();
    auto start = nr.read_le<u32>();
    auto end = nr.read_le<u32>();
    if (!attrs || !start || !end || *end < *start)
      continue;
    const usize name_off = names_base + static_cast<usize>(*attrs & 0xFFFFu) * 4u;
    if (name_off >= sarc.size())
      continue;
    usize nlen = 0;
    while (name_off + nlen < sarc.size() && sarc[name_off + nlen] != 0)
      ++nlen;
    const std::string_view entry_name(reinterpret_cast<const char*>(sarc.data() + name_off), nlen);
    if (entry_name == name) {
      const usize abs_start = *data_off + *start;
      const usize len = *end - *start;
      if (abs_start + len <= sarc.size())
        return sarc.subspan(abs_start, len);
      return {};
    }
  }
  return {};
}

GameBuf romfs_read(std::string_view path) noexcept {
  FixedString<0x301> cpath(path);
  nn::fs::FileHandle fh{};
  if (nn::fs::OpenFile(&fh, cpath.c_str(), kFsRead) != 0)
    return {};
  ScopeExit close_fh([fh]() noexcept { nn::fs::CloseFile(fh); });

  long size = 0;
  if (nn::fs::GetFileSize(&size, fh) != 0 || size <= 0 ||
      static_cast<usize>(size) > kMaxRomfsFile) {
    return {};
  }
  GameBuf data = GameBuf::alloc(static_cast<usize>(size), kFileAlign);
  unsigned long got = 0;
  if (!data || nn::fs::ReadFile(&got, fh, 0, data.data(), static_cast<unsigned long>(size)) != 0 ||
      got != static_cast<unsigned long>(size)) {
    return {};
  }
  return data;
}

namespace {

constexpr std::string_view kZsDicPath = "content:/Pack/ZsDic.pack.zs";
constexpr usize kMaxDicts = 8;
constexpr u32 kDictMagic = 0xEC30A437u;  // the zstd dictionary magic

struct LoadedDict {
  u32 id = 0;
  ZstdDict dict{};
};

// The game's dictionaries: one is loaded the first time a frame asks for its ID, and kept until
// romfs_release (the fonts need only zs.zsdic, ID 1, and only at start-up).
constinit std::array<LoadedDict, kMaxDicts> g_dicts{};
constinit usize g_dict_count = 0;

const ZstdDict* load_dict(u32 id) noexcept {
  if (g_dict_count == kMaxDicts)
    return nullptr;
  GameBuf packed = romfs_read(kZsDicPath);
  if (!packed) {
    platform::log_printf("game files: can't read %.*s", static_cast<int>(kZsDicPath.size()),
                         kZsDicPath.data());
    return nullptr;
  }
  const char* why = nullptr;
  GameBuf sarc = zstd_decompress(packed.span(), nullptr, &why);
  packed = GameBuf{};
  if (!sarc) {
    platform::log_printf("game files: %.*s: %s", static_cast<int>(kZsDicPath.size()),
                         kZsDicPath.data(), why ? why : "error");
    return nullptr;
  }
  ZstdDict dict{};
  constexpr std::array<std::string_view, 4> kNames = {"zs.zsdic", "pack.zsdic", "bcett.byml.zsdic",
                                                       "bkprb.zsdic"};
  for (usize i = 0; i < kNames.size() && !dict; ++i) {
    const auto member = sarc_find_member(sarc.span(), kNames[i]);
    if (member.size() >= 8 && load_le<u32>(member.data()) == kDictMagic &&
        load_le<u32>(member.data() + 4) == id)
      dict = ZstdDict::load(member);  // it copies what it keeps
  }
  if (!dict) {
    platform::log_printf("game files: no zstd dictionary %u in %.*s", static_cast<unsigned>(id),
                         static_cast<int>(kZsDicPath.size()), kZsDicPath.data());
    return nullptr;
  }
  g_dicts[g_dict_count] = LoadedDict{id, std::move(dict)};
  return &g_dicts[g_dict_count++].dict;
}

const ZstdDict* dict_for(u32 id) noexcept {
  for (usize i = 0; i < g_dict_count; ++i) {
    if (g_dicts[i].id == id)
      return &g_dicts[i].dict;
  }
  return load_dict(id);
}

}  // namespace

void romfs_release() noexcept {
  while (g_dict_count)
    g_dicts[--g_dict_count] = LoadedDict{};
}

GameBuf romfs_read_zs(std::string_view path) noexcept {
  GameBuf packed = romfs_read(path);
  if (!packed) {
    platform::log_printf("game files: can't read %.*s", static_cast<int>(path.size()), path.data());
    return {};
  }
  const char* why = nullptr;
  GameBuf out{};
  const usize size = zstd_content_size(packed.span());
  const u32 id = zstd_frame_dict_id(packed.span());
  const ZstdDict* dict = nullptr;
  if (!size)
    why = "no size in its frame header";
  else if (size > kMaxRomfsFile)
    why = "its frame header claims too much";
  else if (id && (dict = dict_for(id)) == nullptr)
    why = "its zstd dictionary didn't load";
  else
    out = zstd_decompress(packed.span(), size, dict, &why);
  if (!out)
    platform::log_printf("game files: %.*s: %s", static_cast<int>(path.size()), path.data(),
                         why ? why : "error");
  return out;
}

RomFile RomFile::open(std::string_view path) noexcept {
  FixedString<0x301> cpath(path);
  nn::fs::FileHandle fh{};
  RomFile f;
  if (nn::fs::OpenFile(&fh, cpath.c_str(), kFsRead) == 0) {
    f.handle_ = fh.handle;
    f.open_ = true;
  }
  return f;
}

i64 RomFile::size() const noexcept {
  long size = 0;
  if (!open_ || nn::fs::GetFileSize(&size, nn::fs::FileHandle{handle_}) != 0)
    return -1;
  return static_cast<i64>(size);
}

usize RomFile::read_at(u64 at, std::span<u8> out) const noexcept {
  unsigned long got = 0;
  if (!open_ || nn::fs::ReadFile(&got, nn::fs::FileHandle{handle_}, static_cast<long>(at), out.data(),
                                 static_cast<unsigned long>(out.size())) != 0)
    return 0;
  return static_cast<usize>(got);
}

void RomFile::close() noexcept {
  if (open_)
    nn::fs::CloseFile(nn::fs::FileHandle{handle_});
  open_ = false;
}

}  // namespace gz::game
