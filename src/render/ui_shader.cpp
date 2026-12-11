#include "render/ui_shader.hpp"

#include <array>
#include <atomic>
#include <cstring>

#include "core/binary.hpp"
#include "game/romfs.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"

namespace gz::render {

namespace {

constexpr std::string_view kShaderFile =
    "content:/Layout2Shader/MergeShader.Product.100.Nin_Ounce_NVN2.bfsha.zs";
constexpr u32 kControlMagic = 0x98761234u;
constexpr int kMaxKeyWords = 8;

constinit std::array<UiShaderProgram, static_cast<usize>(UiProgram::Count)> g_programs{};
constinit GameBuf g_kept{};
constinit std::atomic<bool> g_loaded{false};

struct BfshaFile {
  const u8* d = nullptr;
  usize n = 0;
  bool bad = false;

  bool in_file(u64 at, u64 len) const noexcept { return at <= n && len <= n - at; }

  u64 rd(u64 at, int bytes) noexcept {
    if (!in_file(at, static_cast<u64>(bytes))) {
      bad = true;
      return 0;
    }
    u64 v = 0;
    for (int i = bytes; i-- > 0;)
      v = (v << 8) | d[at + static_cast<u64>(i)];
    return v;
  }

  bool name_is(u64 at, std::string_view name) noexcept {
    const u64 len = rd(at, 2);
    if (bad || len != name.size() || !in_file(at + 2, len))
      return false;
    for (u64 i = 0; i < len; ++i) {
      if (d[at + 2 + i] != static_cast<u8>(name[static_cast<usize>(i)]))
        return false;
    }
    return true;
  }
};

struct OptionSpec {
  std::string_view name;
  int value;
};

int find_program(BfshaFile& f, u64 sm, std::span<const OptionSpec> want) noexcept {
  const u64 options = f.rd(sm + 0x08, 8);
  const u64 keys = f.rd(sm + 0x90, 8);
  const int n_options = static_cast<int>(f.rd(sm + 0xe4, 2));
  const int n_programs = static_cast<int>(f.rd(sm + 0xe8, 2));
  const int static_words = static_cast<int>(f.rd(sm + 0xea, 1));
  const int dynamic_words = static_cast<int>(f.rd(sm + 0xeb, 1));
  if (f.bad || static_words <= 0 || static_words > kMaxKeyWords)
    return -1;

  u32 key[kMaxKeyWords]{};
  usize matched = 0;
  for (int i = 0; i < n_options; ++i) {
    const u64 r = options + 0x28u * static_cast<u64>(i);
    i16 choice = static_cast<i16>(f.rd(r + 0x1a, 2));
    const u32 mask = static_cast<u32>(f.rd(r + 0x20, 4));
    const int word = static_cast<int>(f.rd(r + 0x24, 1));
    const int shift = static_cast<int>(f.rd(r + 0x25, 1));
    for (const auto& w : want) {
      if (f.name_is(f.rd(r, 8), w.name)) {
        choice = static_cast<i16>(w.value);
        ++matched;
      }
    }
    if (word >= static_words || shift > 31)
      return -1;
    key[word] = (key[word] & ~mask) |
                ((static_cast<u32>(choice < 0 ? 0 : choice) << shift) & mask);
  }
  if (f.bad || matched != want.size())
    return -1;

  for (int p = 0; p < n_programs; ++p) {
    bool same = true;
    for (int w = 0; w < static_words && same; ++w) {
      const u64 off = keys + 4u * (static_cast<u64>(static_words + dynamic_words) *
                                       static_cast<u64>(p) +
                                   static_cast<u64>(w));
      same = (f.rd(off, 4) == key[w]);
    }
    if (same && !f.bad)
      return p;
  }
  return -1;
}

struct StageAt {
  u64 control = 0;
  u64 control_size = 0;
  u64 code = 0;
  u64 code_size = 0;
};

bool stage_of(BfshaFile& f, u64 bnsh, u64 binary, int desc_at, StageAt& out) noexcept {
  const u64 desc = bnsh + f.rd(binary + static_cast<u64>(desc_at), 8);
  out.control = bnsh + f.rd(desc + 0x08, 8);
  out.code = bnsh + f.rd(desc + 0x10, 8);
  out.code_size = f.rd(desc + 0x18, 4);
  out.control_size = f.rd(desc + 0x1c, 4);
  return !f.bad && out.control_size >= 0x48 && out.code_size > 0 &&
         f.in_file(out.control, out.control_size) && f.in_file(out.code, out.code_size) &&
         f.rd(out.control, 4) == kControlMagic && f.rd(out.control + 0x44, 4) == out.code_size;
}

bool program_at(BfshaFile& f, u64 sm, int p, StageAt stages[2]) noexcept {
  const u64 variation = f.rd(f.rd(sm + 0x88, 8) + 0x40u * static_cast<u64>(p) + 0x20u, 8);
  const u64 bnsh = f.rd(sm + 0xa8, 8);
  const u64 binary = bnsh + f.rd(variation + 0x10, 8);
  return !f.bad && stage_of(f, bnsh, binary, 0x08, stages[0]) &&
         stage_of(f, bnsh, binary, 0x28, stages[1]);
}

}  // namespace

bool ui_shader_load() noexcept {
  if (g_loaded.load(std::memory_order_acquire))
    return true;
  GameBuf data = game::romfs_read_zs(kShaderFile);
  if (!data)
    return false;  // (the game's files said why)

  BfshaFile f{data.data(), data.size(), false};
  static constexpr OptionSpec kSolid[] = {
      {"o_IsProceduralShapeBlendedWithPaneColor", 1},
      {"o_PaneCenter", 4},
  };
  static constexpr OptionSpec kTexture[] = {
      {"o_IsProceduralShapeBlendedWithPaneColor", 1},
      {"o_PaneCenter", 4},
      {"Texture_ActiveCount", 1},
  };

  bool ok = data.size() > 0x50 && f.rd(0, 4) == 0x41485346u /* "FSHA" */;
  const u64 sm = ok ? f.rd(0x48, 8) : 0;
  const int found[2] = {
      ok ? find_program(f, sm, kSolid) : -1,
      ok ? find_program(f, sm, kTexture) : -1,
  };

  StageAt at[2][2]{};
  usize total = 0;
  for (int i = 0; i < 2 && ok; ++i) {
    ok = found[i] >= 0 && program_at(f, sm, found[i], at[i]);
    for (int s = 0; s < 2 && ok; ++s)
      total += static_cast<usize>(at[i][s].control_size + at[i][s].code_size) + 32u;
  }
  if (ok) {
    g_kept = GameBuf::alloc(total, 16);
    ok = static_cast<bool>(g_kept);
  }
  if (!ok) {
    platform::log_printf("ui shader: %.*s isn't the shader this module knows", static_cast<int>(kShaderFile.size()),
                         kShaderFile.data());
    return false;
  }

  usize used = 0;
  for (int i = 0; i < 2; ++i) {
    UiShaderStage* stages[2] = {&g_programs[static_cast<usize>(i)].vertex,
                                &g_programs[static_cast<usize>(i)].fragment};
    for (int s = 0; s < 2; ++s) {
      u8* control = g_kept.data() + used;
      std::memcpy(control, data.data() + at[i][s].control,
                  static_cast<usize>(at[i][s].control_size));
      used += (static_cast<usize>(at[i][s].control_size) + 15u) & ~usize{15u};
      u8* code = g_kept.data() + used;
      std::memcpy(code, data.data() + at[i][s].code, static_cast<usize>(at[i][s].code_size));
      used += (static_cast<usize>(at[i][s].code_size) + 15u) & ~usize{15u};
      *stages[s] = UiShaderStage{
          control, static_cast<u32>(at[i][s].control_size),
          code, static_cast<u32>(at[i][s].code_size),
      };
    }
  }
  g_loaded.store(true, std::memory_order_release);
  platform::log_printf("ui shader: programs %d and %d of the game's MergeShader", found[0], found[1]);
  return true;
}

const UiShaderProgram* ui_shader_program(UiProgram which) noexcept {
  if (!g_loaded.load(std::memory_order_acquire))
    return nullptr;
  const int idx = std::to_underlying(which);
  if (idx < 0 || idx >= static_cast<int>(UiProgram::Count))
    return nullptr;
  return &g_programs[static_cast<usize>(idx)];
}

}  // namespace gz::render
