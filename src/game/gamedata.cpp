#include "game/gamedata.hpp"

#include <array>
#include <cstring>

#include "core/hash.hpp"
#include "game/env.hpp"
#include "game/offsets.hpp"
#include "game/patch_abi.hpp"
#include "platform/memory.hpp"

namespace gz::game {

namespace {

constexpr u32 kMaxFieldCount = 0x10000u;
constexpr u32 kMaxTableSize = 0x100000u;

struct TypeLayout {
  u32 mgr_offset;
  u32 stride;
  u32 value_off;
};

constexpr TypeLayout layout_for(GdKind k) noexcept {
  switch (k) {
    case GdKind::Int: return {off::kGdIntType.off, off::kGdIntStride, off::kGdIntValue.off};
    case GdKind::Bool: return {off::kGdBoolType.off, off::kGdBoolStride, off::kGdBoolValue.off};
    case GdKind::Float: return {off::kGdFloatType.off, off::kGdFloatStride, off::kGdFloatValue.off};
    case GdKind::Enum: return {off::kGdEnumType.off, off::kGdEnumStride, off::kGdEnumValue.off};
    case GdKind::String64: return {off::kGdStringType.off, off::kGdStringStride, off::kGdStringValue.off};
    case GdKind::Vec3: return {off::kGdVec3Type.off, off::kGdVec3Stride, off::kGdVec3Value.off};
  }
  return {0, 0, 0};
}

}  // namespace

uptr GameData::manager() const noexcept {
  auto mgr = platform::GamePtr<void>(&mem_, main_ + build_.gd_mgr_ptr)
                 .follow()
                 .and_then([](auto holder) { return holder.follow(); });
  return mgr.has_value() ? mgr->addr() : 0;
}

std::optional<GdTypeEntry> GameData::read_type_at(u32 mgr_offset) const noexcept {
  const uptr mgr = manager();
  if (!mgr)
    return std::nullopt;
  auto entry = mem_.read<GdTypeEntry>(mgr + mgr_offset);
  if (!entry.has_value())
    return std::nullopt;
  if (entry->count == 0 || entry->count >= kMaxFieldCount || entry->table_size == 0 ||
      entry->table_size >= kMaxTableSize) {
    return std::nullopt;
  }
  if (!mem_.is_mapped(entry->table, static_cast<usize>(entry->table_size) * off::kGdKeySize,
                      platform::MemPerm::Read) ||
      !mem_.is_mapped(entry->objects, 8u, platform::MemPerm::ReadWrite)) {
    return std::nullopt;
  }
  return *entry;
}

std::optional<GdTypeEntry> GameData::read_type(GdKind kind) const noexcept {
  const auto lay = layout_for(kind);
  auto entry = read_type_at(lay.mgr_offset);
  if (!entry.has_value())
    return std::nullopt;
  if (kind == GdKind::Bool && entry->vtable != main_ + build_.vt_bool_type)
    return std::nullopt;
  if (kind == GdKind::Float && entry->vtable != main_ + build_.vt_float_type)
    return std::nullopt;
  if (kind == GdKind::Enum && entry->vtable != main_ + build_.vt_enum_type)
    return std::nullopt;
  return *entry;
}

std::optional<u32> GameData::lookup_index(const GdTypeEntry& t, u32 hash) const noexcept {
  if (hash == 0 || t.table_size == 0)
    return std::nullopt;
  const u32 start = hash % t.table_size;
  u32 slot = start;
  do {
    auto pair = mem_.read<std::array<u32, 2>>(t.table + static_cast<usize>(slot) * off::kGdKeySize);
    if (!pair.has_value())
      return std::nullopt;
    if ((*pair)[0] == hash) {
      return (*pair)[1] < t.count ? std::optional<u32>((*pair)[1]) : std::nullopt;
    }
    if ((*pair)[0] == 0)
      return std::nullopt;
    slot = (slot + 1u >= t.table_size) ? 0u : (slot + 1u);
  } while (slot != start);
  return std::nullopt;
}

std::optional<uptr> GameData::value_addr(GdKind kind, u32 hash) const noexcept {
  auto t = read_type(kind);
  if (!t.has_value())
    return std::nullopt;
  auto idx = lookup_index(*t, hash);
  if (!idx.has_value())
    return std::nullopt;
  const auto lay = layout_for(kind);
  return t->objects + static_cast<usize>(*idx) * lay.stride + lay.value_off;
}

// As the game's own Int objects stand once its save data is set up: the first one's vtable.
bool GameData::ready() const noexcept {
  const auto t = read_type(GdKind::Int);
  if (!t.has_value())
    return false;
  const auto vt = mem_.read_ptr(t->objects);
  return vt.has_value() && *vt == main_ + build_.vt_int_field;
}

template <typename T>
std::optional<T> GameData::read_value(GdKind kind, u32 hash) const noexcept {
  return value_addr(kind, hash).and_then([this](uptr a) { return to_optional(mem_.read<T>(a)); });
}

template <typename T>
bool GameData::write_shadowed(GdKind kind, u32 hash, const T& value) const noexcept {
  const auto addr = value_addr(kind, hash);
  return addr.has_value() && mem_.write<T>(*addr, value).has_value() &&
         mem_.write<T>(*addr + sizeof(T), value).has_value();
}

std::optional<i32> GameData::get_int(u32 hash) const noexcept {
  const uptr mgr = manager();
  if (!mgr || !ready())
    return std::nullopt;
  if (!build_.gd_getint)
    return read_value<i32>(GdKind::Int, hash);
  i32 out = 0;
  const bool ok = call_game<bool(void*, i32*, u32)>(main_, *build_.gd_getint,
                                                    reinterpret_cast<void*>(mgr), &out, hash);
  return ok ? std::optional<i32>(out) : std::nullopt;
}

bool GameData::poke_int(u32 hash, i32 value) const noexcept {
  return write_shadowed<i32>(GdKind::Int, hash, value);
}

void GameData::set_int(u32 hash, i32 value) const noexcept {
  const uptr mgr = manager();
  if (!mgr || !ready())
    return;
  call_game<void(void*, i32, u32)>(main_, build_.gd_setint, reinterpret_cast<void*>(mgr), value,
                                   hash);
}

std::optional<bool> GameData::get_bool(u32 hash) const noexcept {
  return read_value<u8>(GdKind::Bool, hash).transform([](u8 v) { return v != 0; });
}

bool GameData::set_bool(u32 hash, bool value) const noexcept {
  return write_shadowed<u8>(GdKind::Bool, hash, value ? 1u : 0u);
}

std::optional<f32> GameData::get_float(u32 hash) const noexcept {
  return read_value<f32>(GdKind::Float, hash);
}

bool GameData::set_float(u32 hash, f32 value) const noexcept {
  return write_shadowed<f32>(GdKind::Float, hash, value);
}

std::optional<u32> GameData::get_enum(u32 hash) const noexcept {
  return read_value<u32>(GdKind::Enum, hash);
}

bool GameData::set_enum(u32 hash, u32 value) const noexcept {
  return write_shadowed<u32>(GdKind::Enum, hash, value);
}

std::optional<Vec3> GameData::get_vec3(u32 hash) const noexcept {
  return read_value<Vec3>(GdKind::Vec3, hash);
}

// Only into a table that is all writable and whose objects are all of one type.
bool GameData::set_vec3(u32 hash, const Vec3& value) const noexcept {
  const auto t = read_type(GdKind::Vec3);
  if (!t.has_value())
    return false;
  const auto lay = layout_for(GdKind::Vec3);
  const usize size = static_cast<usize>(t->count) * lay.stride;
  if (!mem_.is_mapped(t->objects, size, platform::MemPerm::ReadWrite))
    return false;
  if (t->count > 1 &&
      mem_.read_ptr(t->objects).value_or(0) != mem_.read_ptr(t->objects + lay.stride).value_or(0))
    return false;
  return write_shadowed<Vec3>(GdKind::Vec3, hash, value);
}

namespace {
constexpr usize kStrLen = 64;
}

// A String64 field holds a pointer to its 64-byte character buffer, then the buffer's capacity:
// the text as the game's GetString64 leaves it, or nothing.
std::optional<uptr> GameData::string_text(uptr field) const noexcept {
  const auto text = mem_.read_ptr(field);
  const auto capacity = mem_.read<u32>(field + sizeof(uptr));
  if (!text.has_value() || *text < 0x1000u || !capacity.has_value() || *capacity < kStrLen ||
      !mem_.is_mapped(*text, kStrLen, platform::MemPerm::ReadWrite))
    return std::nullopt;
  return *text;
}

std::optional<FixedString<64>> GameData::read_string_at(uptr field) const noexcept {
  const auto text = string_text(field);
  if (!text.has_value())
    return std::nullopt;
  return GameEnv{&mem_, main_, &build_}.read_cstr<64>(*text);
}

GameData::Layout GameData::layout(GdKind kind) noexcept {
  const auto lay = layout_for(kind);
  return {lay.stride, lay.value_off};
}

std::optional<FixedString<64>> GameData::get_str_index(const GdTypeEntry& strings,
                                                       u32 index) const noexcept {
  if (index >= strings.count)
    return std::nullopt;
  const auto lay = layout_for(GdKind::String64);
  return read_string_at(strings.objects + static_cast<usize>(index) * lay.stride + lay.value_off);
}

std::optional<FixedString<64>> GameData::get_str(u32 hash) const noexcept {
  return value_addr(GdKind::String64, hash).and_then([this](uptr field) {
    return read_string_at(field);
  });
}

std::optional<uptr> GameData::str_addr(u32 hash) const noexcept {
  return value_addr(GdKind::String64, hash).and_then([this](uptr field) { return string_text(field); });
}

bool GameData::set_str16(u32 hash, const char* value) const noexcept {
  const uptr mgr = manager();
  if (!mgr || !build_.gd_set_string16)
    return false;
  call_game<void(void*, const char* const*, u32)>(main_, build_.gd_set_string16,
                                                  reinterpret_cast<void*>(mgr), &value, hash);
  return true;
}

bool GameData::set_str(u32 hash, std::string_view value) const noexcept {
  auto field_ptr_addr = value_addr(GdKind::String64, hash);
  if (!field_ptr_addr.has_value())
    return false;
  auto str_ptr = string_text(*field_ptr_addr);
  if (!str_ptr.has_value())
    return false;

  std::array<u8, kStrLen> raw{};
  const usize n = value.size() < 63 ? value.size() : 63;
  std::memcpy(raw.data(), value.data(), n);
  return mem_.write_bytes(*str_ptr, std::span<const u8>(raw.data(), raw.size())).has_value();
}

bool GameData::game_paused(bool* is_pause, i32* pause_requests) const noexcept {
  constexpr u32 kSeqIsPause = "Sequence_IsPause"_mmh3;
  constexpr u32 kSeqGamePauseReq = 0x64A61098u;
  const bool pause = get_bool(kSeqIsPause).value_or(false);
  const i32 reqs = get_int(kSeqGamePauseReq).value_or(0);
  if (is_pause)
    *is_pause = pause;
  if (pause_requests)
    *pause_requests = reqs;
  return pause || reqs > 0;
}

bool GameData::game_pausing() const noexcept {
  constexpr u32 kSeqIsPrePause = "Sequence_IsPreGamePause"_mmh3;
  constexpr u32 kSeqPrePauseReq = "Sequence_PreGamePauseRequestCount"_mmh3;
  return get_bool(kSeqIsPrePause).value_or(false) || get_int(kSeqPrePauseReq).value_or(0) > 0;
}

std::string_view GameData::menu_screen_name() const noexcept {
  constexpr u32 kMenuScreen = 0x578D41E1u;
  static constexpr auto kNames = make_named_hashes(std::to_array<std::string_view>({
      "None", "ItemMenu", "EquipmentMenu", "CollectMenu", "SystemMenu", "Save",
      "Load", "Option", "ActionGuide", "ToTitle", "WorldMap", "DungeonMap",
      "FieldMap", "UnopenMap", "ChallengeMenu", "ChallengeMenuFullScreen",
      "ImportantMenu", "Ocarina", "Title", "Loading", "GameOver",
  }));
  auto screen = get_enum(kMenuScreen);
  if (!screen.has_value())
    return {};
  return find_named_hash(kNames, *screen).value_or("?");
}

bool GameData::game_menu_screen() const noexcept {
  constexpr u32 kMenuScreen = 0x578D41E1u;
  constexpr u32 kMenuScreenNone = "None"_mmh3;
  auto screen = get_enum(kMenuScreen);
  return !screen.has_value() || *screen != kMenuScreenNone;
}

FixedString<64> current_map() noexcept {
  const auto gd = active_gamedata();
  return gd.has_value() ? gd->get_str(field::kCurrentMap).value_or(FixedString<64>{})
                        : FixedString<64>{};
}

std::optional<GameData> active_gamedata() noexcept {
  const auto& env = active_env();
  if (!env)
    return std::nullopt;
  return GameData(*env.mem, env.main_base, *env.build);
}

}  // namespace gz::game
