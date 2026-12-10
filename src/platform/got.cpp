#include "platform/got.hpp"

#include <array>
#include <atomic>
#include <optional>

#include "platform/memory.hpp"

namespace gz::platform {

namespace {

constexpr i64 kDtNull = 0;
constexpr i64 kDtPltRelSz = 2;
constexpr i64 kDtHash = 4;
constexpr i64 kDtStrTab = 5;
constexpr i64 kDtSymTab = 6;
constexpr i64 kDtRela = 7;
constexpr i64 kDtRelaSz = 8;
constexpr i64 kDtJmpRel = 23;

constexpr u32 kRelAbs64 = 257;
constexpr u32 kRelGlobDat = 1025;
constexpr u32 kRelJumpSlot = 1026;

constexpr u32 kMod0Magic = 0x30444F4Du;  // "MOD0"
constexpr usize kMaxDynamicEntries = 256;
constexpr u16 kShnUndef = 0;

struct ElfDyn {
  i64 tag;
  u64 val;
};

struct ElfSym {
  u32 name;
  u8 info;
  u8 other;
  u16 shndx;
  u64 value;
  u64 size;
};

struct ElfRela {
  u64 offset;
  u64 info;
  i64 addend;
};

bool cstr_equals(const char* a, std::string_view b) noexcept {
  for (usize i = 0; i < b.size(); ++i) {
    if (a[i] == '\0' || a[i] != b[i])
      return false;
  }
  return a[b.size()] == '\0';
}

bool code_outside(uptr addr, uptr module_base) noexcept {
  const auto region = region_at(addr);
  if (!region || !region->perm.has(MemPerm::Exec))
    return false;
  return module_base < region->base || (module_base - region->base) >= region->size;
}

// The module's dynamic-section tables, as offsets from module_base (sizes as-is); nullopt when
// it has no MOD0 header or no symbol/string table.
struct DynamicInfo {
  u64 symtab = 0, strtab = 0, hash = 0;
  u64 rela = 0, relasz = 0, jmprel = 0, pltrelsz = 0;
};

std::optional<DynamicInfo> parse_dynamic(uptr module_base) noexcept {
  const uptr mod0 = module_base + *reinterpret_cast<const u32*>(module_base + 4u);
  if (*reinterpret_cast<const u32*>(mod0) != kMod0Magic)
    return std::nullopt;

  const auto* dynamic =
      reinterpret_cast<const ElfDyn*>(mod0 + *reinterpret_cast<const i32*>(mod0 + 4u));
  DynamicInfo d;
  for (usize i = 0; i < kMaxDynamicEntries && dynamic[i].tag != kDtNull; ++i) {
    const u64 val = dynamic[i].val;
    const u64 offset = val >= module_base ? val - module_base : val;
    switch (dynamic[i].tag) {
      case kDtSymTab: d.symtab = offset; break;
      case kDtStrTab: d.strtab = offset; break;
      case kDtHash: d.hash = offset; break;
      case kDtRela: d.rela = offset; break;
      case kDtRelaSz: d.relasz = val; break;
      case kDtJmpRel: d.jmprel = offset; break;
      case kDtPltRelSz: d.pltrelsz = val; break;
      default: break;
    }
  }
  if (!d.symtab || !d.strtab)
    return std::nullopt;
  return d;
}

}  // namespace

uptr* got_slot(uptr module_base, std::string_view symbol_name) noexcept {
  const auto d = parse_dynamic(module_base);
  if (!d)
    return nullptr;
  const u64 symtab = d->symtab, strtab = d->strtab;

  struct Table {
    u64 at;
    u64 size;
  };
  const std::array<Table, 2> tables = {{{d->jmprel, d->pltrelsz}, {d->rela, d->relasz}}};
  for (const auto& t : tables) {
    if (!t.at)
      continue;
    const auto* relocs = reinterpret_cast<const ElfRela*>(module_base + t.at);
    const usize count = static_cast<usize>(t.size / sizeof(ElfRela));
    for (usize i = 0; i < count; ++i) {
      const u32 type = static_cast<u32>(relocs[i].info);
      const u32 sym_idx = static_cast<u32>(relocs[i].info >> 32);
      if (!sym_idx || (type != kRelGlobDat && type != kRelJumpSlot && type != kRelAbs64))
        continue;
      const auto* sym = reinterpret_cast<const ElfSym*>(module_base + symtab) + sym_idx;
      if (sym->shndx == kShnUndef &&
          cstr_equals(reinterpret_cast<const char*>(module_base + strtab + sym->name), symbol_name)) {
        return reinterpret_cast<uptr*>(module_base + relocs[i].offset);
      }
    }
  }
  return nullptr;
}

const char* got_hook(uptr module_base, std::string_view symbol_name, void* replacement,
                     void* fallback_fn, void** out_next) noexcept {
  uptr* slot = got_slot(module_base, symbol_name);
  if (!slot)
    return "import not found";
  if (!safe_mem().is_mapped(reinterpret_cast<uptr>(slot), sizeof(uptr), MemPerm::ReadWrite))
    return "GOT is read-only";

  const uptr old = __atomic_load_n(slot, __ATOMIC_ACQUIRE);
  void* target = code_outside(old, module_base) ? reinterpret_cast<void*>(old) : fallback_fn;
  if (!target)
    return "import unbound and no fallback definition provided";
  *out_next = target;
  __atomic_store_n(slot, reinterpret_cast<uptr>(replacement), __ATOMIC_RELEASE);
  return nullptr;
}

void* got_export(uptr module_base, std::string_view symbol_name) noexcept {
  const auto d = parse_dynamic(module_base);
  if (!d)
    return nullptr;
  const u64 symtab = d->symtab, strtab = d->strtab, hash = d->hash;

  const u64 count = hash ? reinterpret_cast<const u32*>(module_base + hash)[1]
                         : (strtab > symtab ? (strtab - symtab) / sizeof(ElfSym) : 0);
  const auto* syms = reinterpret_cast<const ElfSym*>(module_base + symtab);
  for (u64 i = 1; i < count; ++i) {
    if (syms[i].shndx != kShnUndef && syms[i].value != 0 &&
        cstr_equals(reinterpret_cast<const char*>(module_base + strtab + syms[i].name), symbol_name)) {
      return reinterpret_cast<void*>(module_base + syms[i].value);
    }
  }
  return nullptr;
}

uptr got_module_of(uptr addr) noexcept {
  const auto region = region_at(addr);
  if (!region || !region->perm.has(MemPerm::Exec))
    return 0;
  const uptr base = region->base;
  auto& mem = safe_mem();
  if (!mem.is_mapped(base, 8, MemPerm::Read))
    return 0;
  const u32 mod0_off = *reinterpret_cast<const u32*>(base + 4u);
  if (!mem.is_mapped(base + mod0_off, 4, MemPerm::Read))
    return 0;
  if (*reinterpret_cast<const u32*>(base + mod0_off) != kMod0Magic)
    return 0;
  return base;
}

}  // namespace gz::platform
