#pragma once

#include <array>
#include <span>
#include <string_view>

#include "core/alloc.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "platform/fs.hpp"

namespace gz::app {

// English, then the codes whose sd:/sloperinaGZ/lang/<code>.json is looked for (settings.ini's
// language=<code>).
inline constexpr std::array<std::string_view, 19> kLangCodes = {
    "en", "es", "fr", "de", "it", "pt", "nl", "pl", "sv", "da",
    "no", "fi", "cs", "hu", "tr", "ro", "ca", "id", "custom",
};

// Looks for each code's file (the new folder, else the old one) and takes its "language" name.
void lang_scan(platform::IFileSystem& fs) noexcept;
// One per kLangCodes entry: "english", a found file's "language" (its code if it names none), or the
// code of a file that wasn't found.
std::span<const std::string_view> lang_names() noexcept;
bool lang_found(usize index) noexcept;
// The code's index in kLangCodes if its file was found, else 0 (English).
i32 lang_index_of(std::string_view code) noexcept;

// A translated printf format is used only if it has the English one's conversions in the same order
// (length modifiers aside; '*' counts).
bool format_specs_compatible(std::string_view en, std::string_view translated) noexcept;

// Translation table for sd:/sloperinaGZ/lang/<code>.json (lang/template.json's layout).
//
// The file is kept whole in memory with its strings decoded in place, and every "key": "value" pair
// at any depth is indexed by the MurmurHash3 of its English key in an open-addressing table
// (all-zero, so the global lives in .bss). "language", at any depth, names the language; pairs with
// an empty value are untranslated and fall back to English.
class LangTable {
 public:
  static constexpr usize kMaxFileSize = 256 * 1024;
  static constexpr usize kSlots = 4096;  // power of two; keeps the load factor under ~0.5

  constexpr LangTable() noexcept = default;

  void clear() noexcept;
  // Indexes `text` in place (decoding JSON escapes and folding UTF-8 to ASCII). The table refers
  // into `text`, which must outlive it (load_from_fs keeps its own copy).
  bool load_json(std::span<char> text) noexcept;
  bool load_from_fs(platform::IFileSystem& fs, std::string_view lang_code) noexcept;

  std::string_view translate(std::string_view en) const noexcept;
  std::string_view translate_fmt(std::string_view en) const noexcept;
  std::string_view language_name() const noexcept { return language_; }
  usize count() const noexcept { return count_; }

 private:
  struct Slot {
    u32 hash;
    u32 key;  // offset + 1 of the NUL-terminated key in text_ (0 = empty slot)
    u32 val;  // offset of the NUL-terminated value in text_
  };

  void insert(std::string_view key, std::string_view val) noexcept;
  std::string_view str_at(u32 off) const noexcept;

  std::array<Slot, kSlots> slots_{};
  usize count_ = 0;
  std::span<char> text_{};
  std::string_view language_{};
  GameBuf file_{};
};

LangTable& lang_table() noexcept;

inline std::string_view tr(std::string_view en) noexcept { return lang_table().translate(en); }

// gz's TF: printf into `out` with the translation of `en_fmt` (the English one if its conversions
// differ).
void trf(StringSink& out, const char* en_fmt, ...) noexcept __attribute__((format(printf, 2, 3)));

}  // namespace gz::app
