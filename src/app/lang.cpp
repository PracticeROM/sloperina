#include "app/lang.hpp"

#include <array>

#include "core/hash.hpp"
#include "core/string.hpp"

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
// NUL-terminates it and returns it with the index past its closing quote. Escapes \n, \t and \r
// become spaces, \uXXXX and UTF-8 sequences (up to 4 bytes) fold to one ASCII character.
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
        t[out++] = (esc == 'n' || esc == 't' || esc == 'r') ? ' ' : esc;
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

void extract_format_specs(std::string_view fmt, FixedString<32>& out) noexcept {
  out.clear();
  for (usize i = 0; i < fmt.size(); ++i) {
    if (fmt[i] != '%')
      continue;
    if (i + 1 < fmt.size() && fmt[i + 1] == '%') {
      ++i;
      continue;
    }
    ++i;
    while (i < fmt.size() && (fmt[i] == '-' || fmt[i] == '+' || fmt[i] == ' ' || fmt[i] == '#' ||
                              fmt[i] == '0' || (fmt[i] >= '0' && fmt[i] <= '9') || fmt[i] == '.')) {
      ++i;
    }
    while (i < fmt.size() && (fmt[i] == 'l' || fmt[i] == 'h' || fmt[i] == 'z')) {
      out.push_back(fmt[i]);
      ++i;
    }
    if (i < fmt.size())
      out.push_back(fmt[i]);
    out.push_back(',');
  }
}

}  // namespace

bool format_specs_compatible(std::string_view en, std::string_view translated) noexcept {
  FixedString<32> a, b;
  extract_format_specs(en, a);
  extract_format_specs(translated, b);
  return a.view() == b.view();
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
  std::string_view key{};
  bool have_key = false;
  bool after_colon = false;
  int depth = 0;  // "language" names the file only at the top level; deeper it's a menu string
  for (usize i = 0; i < text.size() && text[i] != '\0';) {
    const char c = text[i++];
    if (c == '"') {
      const Decoded d = decode_in_place(text, i);
      if (d.next == std::string_view::npos)
        break;
      i = d.next;
      if (have_key && after_colon) {
        if (depth == 1 && key == "language")
          language_ = d.str;
        else if (!key.empty() && !d.str.empty())
          insert(key, d.str);
        have_key = false;
      } else {
        key = d.str;
        have_key = true;
      }
      after_colon = false;
    } else if (c == ':') {
      after_colon = have_key;
    } else if (c == ',' || c == '{' || c == '}' || c == '[' || c == ']') {
      depth += (c == '{') - (c == '}');
      have_key = false;
      after_colon = false;
    }
  }
  return count_ > 0;
}

bool LangTable::load_from_fs(platform::IFileSystem& fs, std::string_view lang_code) noexcept {
  clear();
  if (lang_code.empty() || lang_code == "en")
    return true;
  for (const std::string_view dir : {platform::kSdDir, platform::kSdOldDir}) {
    FixedString<128> path(dir);
    path.cat("/lang/", lang_code, ".json");
    auto buf = platform::read_file_alloc(fs, path.view(), kMaxFileSize, 1);
    if (!buf.has_value())
      continue;
    auto text = std::span<char>(reinterpret_cast<char*>(buf->data()), buf->size() + 1);
    const bool ok = load_json(text);  // clears, so adopt the buffer only afterwards
    file_ = std::move(*buf);
    return ok;
  }
  return false;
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

}  // namespace gz::app
