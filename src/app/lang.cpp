#include "app/lang.hpp"

#include <array>
#include <cstdarg>
#include <cstring>

#include "core/hash.hpp"
#include "core/string.hpp"
#include "platform/libc_imports.hpp"
#include "platform/log.hpp"

namespace gz::app {

namespace {

constinit LangTable g_lang{};

// U+00C0..U+00FF folded to ASCII (both fonts are ASCII-only).
constexpr std::string_view kLatin1Fold =
    "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
static_assert(kLatin1Fold.size() == 0x40);

constexpr char fold_codepoint(u32 cp) noexcept {
  if (cp < 0x80u)
    return static_cast<char>(cp);
  if (cp >= 0xC0u && cp <= 0xFFu)
    return kLatin1Fold[cp - 0xC0u];
  return '?';
}

constexpr u32 hex_digit(char c) noexcept {
  if (c >= '0' && c <= '9')
    return static_cast<u32>(c - '0');
  c = ascii_lower(c);
  return (c >= 'a' && c <= 'f') ? static_cast<u32>(c - 'a' + 10) : 0u;
}

struct Decoded {
  std::string_view str;
  usize next = std::string_view::npos;  // npos: unterminated string
};

// `i` is just past an opening quote. Decodes the JSON string in place (it only ever shrinks),
// NUL-terminates it and returns it with the index past its closing quote. Escapes \n and \t become
// spaces, \uXXXX and UTF-8 sequences (up to 4 bytes) fold to one ASCII character.
Decoded decode_in_place(std::span<char> t, usize i) noexcept {
  const usize start = i;
  usize out = i;
  while (i < t.size() && t[i] != '"' && t[i] != '\0') {
    const auto c = static_cast<u8>(t[i++]);
    if (c == '\\') {
      const char esc = i < t.size() ? t[i++] : '\0';
      if (esc == 'u') {
        u32 cp = 0;
        for (int k = 0; k < 4 && i < t.size(); ++k, ++i)
          cp = cp * 16u + hex_digit(t[i]);
        t[out++] = fold_codepoint(cp);
      } else {
        t[out++] = (esc == 'n' || esc == 't') ? ' ' : esc;
      }
    } else if (c < 0x80u) {
      t[out++] = static_cast<char>(c);
    } else {
      const int cont = c >= 0xF0u ? 3 : c >= 0xE0u ? 2 : c >= 0xC0u ? 1 : 0;
      u32 cp = c & (0x3Fu >> cont);
      for (int k = 0; k < cont && i < t.size() && (static_cast<u8>(t[i]) & 0xC0u) == 0x80u; ++k)
        cp = (cp << 6) | (static_cast<u8>(t[i++]) & 0x3Fu);
      t[out++] = fold_codepoint(cp);
    }
  }
  if (i >= t.size() || t[i] != '"')
    return {};
  t[out] = '\0';  // out <= i: at worst overwrites the closing quote
  return {{t.data() + start, out - start}, i + 1};
}

// Calls pair(key, value) for each "key": "value" in the text, decoding it in place.
template <typename Pair>
void each_pair(std::span<char> text, Pair&& pair) noexcept {
  std::string_view key{};
  bool have_key = false;
  bool after_colon = false;
  for (usize i = 0; i < text.size() && text[i] != '\0';) {
    const char c = text[i++];
    if (c == '"') {
      const Decoded d = decode_in_place(text, i);
      if (d.next == std::string_view::npos)
        return;
      i = d.next;
      if (have_key && after_colon) {
        pair(key, d.str);
        have_key = false;
      } else {
        key = d.str;
        have_key = true;
      }
      after_colon = false;
    } else if (c == ':') {
      after_colon = have_key;
    } else if (c == ',' || c == '{' || c == '}' || c == '[' || c == ']') {
      have_key = false;
      after_colon = false;
    }
  }
}

// The conversions of a format, in order ("%-12s %*d" -> "s*d"); length modifiers are skipped. false
// for a format no argument list here fits: a numbered argument ("%2$s") or a wide string or character
// ("%ls", "%lc").
bool extract_format_specs(std::string_view fmt, FixedString<16>& out) noexcept {
  out.clear();
  constexpr usize kMax = 15;
  for (usize i = 0; i < fmt.size() && out.size() < kMax; ++i) {
    if (fmt[i] != '%')
      continue;
    ++i;
    auto stops = [](char c) noexcept {
      return (c >= 'a' && c <= 'z' && c != 'l' && c != 'h' && c != 'z') || c == '%' || c == 'X';
    };
    for (; i < fmt.size() && !stops(fmt[i]); ++i) {
      if (fmt[i] == '$')
        return false;
      if (fmt[i] == '*' && out.size() + 1 < kMax)
        out.push_back('*');
    }
    if (i >= fmt.size())
      break;
    if ((fmt[i] == 's' || fmt[i] == 'c') && fmt[i - 1] == 'l')
      return false;
    if (fmt[i] != '%')
      out.push_back(fmt[i]);
  }
  return true;
}

constexpr usize kNameLen = 24;  // a language's name as the menu shows it
constinit std::array<FixedString<kNameLen>, kLangCodes.size()> g_name_text{};
constinit std::array<std::string_view, kLangCodes.size()> g_names{};
constinit std::array<bool, kLangCodes.size()> g_found{};

// The code's file (the new folder's, else the old one's), NUL-padded; an error if it can't be opened,
// is empty or is 256 KiB or more.
Result<GameBuf, platform::FsError> read_lang_file(platform::IFileSystem& fs,
                                                  std::string_view code) noexcept {
  Result<platform::ScopedFile, platform::FsError> file = Err(platform::FsError::NotFound);
  for (const std::string_view dir : {platform::kSdDir, platform::kSdOldDir}) {
    FixedString<128> path(dir);
    path.cat("/lang/", code, ".json");
    file = fs.open_scoped_file(path.view(), platform::OpenMode::Read);
    if (file.has_value())
      break;
  }
  if (!file.has_value())
    return Err(file.error());
  GZ_TRY(size, file->size());
  if (size <= 0 || static_cast<u64>(size) >= LangTable::kMaxFileSize)
    return Err(platform::FsError::BufferTooSmall);
  const auto n = static_cast<usize>(size);
  GameBuf buf = GameBuf::alloc(n + 1);
  if (!buf)
    return Err(platform::FsError::IoError);
  const usize got = file->read_at(0, buf.span().first(n)).value_or(0);
  std::memset(buf.data() + got, 0, n + 1 - got);
  return GameBuf(buf.release(), got);
}

void set_names_to_codes() noexcept {
  for (usize i = 0; i < kLangCodes.size(); ++i) {
    g_name_text[i].assign(i == 0 ? std::string_view{"english"} : kLangCodes[i]);
    g_names[i] = g_name_text[i].view();
  }
}

}  // namespace

bool format_specs_compatible(std::string_view en, std::string_view translated) noexcept {
  FixedString<16> a, b;
  return extract_format_specs(en, a) && extract_format_specs(translated, b) && a.view() == b.view();
}

LangTable& lang_table() noexcept { return g_lang; }

void LangTable::clear() noexcept {
  slots_.fill({});
  count_ = 0;
  text_ = {};
  language_ = {};
  file_.reset();
}

std::string_view LangTable::str_at(u32 off) const noexcept {
  return cstr_view(text_.data() + off, text_.size() - off);
}

void LangTable::insert(std::string_view key, std::string_view val) noexcept {
  if (count_ >= kSlots * 3 / 4)
    return;
  const u32 hash = murmur3(key);
  const auto key_off = static_cast<u32>(key.data() - text_.data());
  const auto val_off = static_cast<u32>(val.data() - text_.data());
  for (usize n = 0, i = hash & (kSlots - 1); n < kSlots; ++n, i = (i + 1) & (kSlots - 1)) {
    Slot& s = slots_[i];
    if (s.key == 0) {
      s = {hash, key_off + 1u, val_off};
      ++count_;
      return;
    }
    if (s.hash == hash && str_at(s.key - 1u) == key) {
      s.val = val_off;  // a later duplicate wins
      return;
    }
  }
}

bool LangTable::load_json(std::span<char> text) noexcept {
  clear();
  text_ = text;
  each_pair(text, [this](std::string_view key, std::string_view val) noexcept {
    if (key == "language")
      language_ = val;
    else if (!key.empty() && !val.empty())
      insert(key, val);
  });
  return count_ > 0;
}

bool LangTable::load_from_fs(platform::IFileSystem& fs, std::string_view lang_code) noexcept {
  clear();
  if (lang_code.empty() || lang_code == "en")
    return true;
  auto buf = read_lang_file(fs, lang_code);
  if (!buf.has_value()) {
    platform::log_printf("lang: couldn't read %.*s.json", static_cast<int>(lang_code.size()),
                         lang_code.data());
    return false;
  }
  auto text = std::span<char>(reinterpret_cast<char*>(buf->data()), buf->size() + 1);
  (void)load_json(text);  // clears, so adopt the buffer only afterwards
  file_ = std::move(*buf);
  std::string_view name = lang_code;
  for (usize i = 1; i < kLangCodes.size(); ++i) {
    if (kLangCodes[i] == lang_code && g_found[i])
      name = g_names[i];
  }
  platform::log_printf("lang: %.*s, %d strings", static_cast<int>(name.size()), name.data(),
                       static_cast<int>(count_));
  return true;
}

void lang_scan(platform::IFileSystem& fs) noexcept {
  set_names_to_codes();
  int found = 0;
  for (usize i = 1; i < kLangCodes.size(); ++i) {
    g_found[i] = false;
    auto buf = read_lang_file(fs, kLangCodes[i]);
    if (!buf.has_value())
      continue;
    auto text = std::span<char>(reinterpret_cast<char*>(buf->data()), buf->size() + 1);
    each_pair(text, [i](std::string_view key, std::string_view val) noexcept {
      if (key == "language")
        g_name_text[i].assign(val);
    });
    g_names[i] = g_name_text[i].view();
    g_found[i] = true;
    ++found;
  }
  platform::log_printf("lang: %d language file%s found in %.*s/lang", found, found == 1 ? "" : "s",
                       static_cast<int>(platform::kSdDir.size()), platform::kSdDir.data());
}

std::span<const std::string_view> lang_names() noexcept {
  if (g_names[0].empty())
    set_names_to_codes();
  return g_names;
}

bool lang_found(usize index) noexcept {
  return index == 0 || (index < kLangCodes.size() && g_found[index]);
}

i32 lang_index_of(std::string_view code) noexcept {
  for (usize i = 1; i < kLangCodes.size(); ++i) {
    if (kLangCodes[i] == code && g_found[i])
      return static_cast<i32>(i);
  }
  return 0;
}

std::string_view LangTable::translate(std::string_view en) const noexcept {
  if (count_ == 0)
    return en;
  const u32 hash = murmur3(en);
  for (usize n = 0, i = hash & (kSlots - 1); n < kSlots; ++n, i = (i + 1) & (kSlots - 1)) {
    const Slot& s = slots_[i];
    if (s.key == 0)
      break;
    if (s.hash == hash && str_at(s.key - 1u) == en)
      return str_at(s.val);
  }
  return en;
}

std::string_view LangTable::translate_fmt(std::string_view en) const noexcept {
  const std::string_view t = translate(en);
  return format_specs_compatible(en, t) ? t : en;
}

void trf(StringSink& out, const char* en_fmt, ...) noexcept {
  if (!en_fmt)
    return;
  const char* fmt = lang_table().translate_fmt(en_fmt).data();
  std::array<char, 256> buf{};
  va_list ap;
  va_start(ap, en_fmt);
  const int n = vsnprintf(buf.data(), buf.size(), fmt, ap);
  va_end(ap);
  if (n > 0) {
    const usize len = static_cast<usize>(n) < buf.size() - 1 ? static_cast<usize>(n) : buf.size() - 1;
    out.append({buf.data(), len});
  }
}

}  // namespace gz::app
