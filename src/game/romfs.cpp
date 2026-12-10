#include "game/romfs.hpp"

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

constinit GameBuf g_zsdic_pack{};
constinit ZstdDict g_zsdic{};
constinit bool g_zsdic_tried = false;

// zs.zsdic from Pack/ZsDic.pack.zs, parsed once and kept for every later read.
const ZstdDict* get_zs_dict() noexcept {
  if (!g_zsdic_tried) {
    g_zsdic_tried = true;
    if (GameBuf raw = romfs_read("content:/Pack/ZsDic.pack.zs"))
      g_zsdic_pack = zstd_decompress(raw.span());
    if (g_zsdic_pack)
      g_zsdic = ZstdDict::load(sarc_find_member(g_zsdic_pack.span(), "zs.zsdic"));
  }
  return g_zsdic ? &g_zsdic : nullptr;
}

}  // namespace

GameBuf romfs_read_zs(std::string_view path) noexcept {
  GameBuf raw = romfs_read(path);
  if (!raw)
    return {};

  // Try plain zstd first; if it needs a dictionary (FHD dict_id_flag != 0), pass zs.zsdic.
  const bool wants_dict = raw.size() >= 5 && (raw.data()[4] & 0x03u) != 0;
  return zstd_decompress(raw.span(), wants_dict ? get_zs_dict() : nullptr);
}

}  // namespace gz::game
