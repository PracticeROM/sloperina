#include "core/binary.hpp"
#include "features/debug/memview.hpp"

#include <array>
#include <cstdio>
#include <cstring>
#include <span>

#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "features/views/watches.hpp"
#include "game/camera.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

constexpr usize kRows = 12;
constexpr uptr kRowBytes = 8;
constexpr i32 kAddrDigits = 10;
constexpr i32 kCellsCol = kAddrDigits + 2;
constexpr i32 kFloatCellW = 13;
constexpr i32 kAddressDigitsCol = 9;
constexpr i32 kDigitBits = 4;
constexpr u32 kRepeatDelay = 15;
constexpr u32 kRepeatRate = 3;
constexpr u32 kDpad = app::btn::DLeft | app::btn::DRight | app::btn::DUp | app::btn::DDown;

// Rows on the page before the first memory row: address, view, go to, the arrows.
constexpr usize kFirstRow = 4;

constexpr std::array<std::string_view, 5> kViewNames = {
    {"byte", "halfword", "word", "float", "pointer"}};
constexpr std::array<i32, 5> kViewSize = {{1, 2, 4, 4, 8}};
constexpr std::array<WatchType, 5> kViewWatch = {
    {WatchType::U8, WatchType::U16, WatchType::Hex32, WatchType::F32, WatchType::Hex64}};

constexpr std::array<std::string_view, 2> kArrowHints = {
    {"L: scroll up a row (held: keeps going)", "L: scroll down a row (held: keeps going)"}};

// Link's status object: [[link + 8] + 0x6A0].
constexpr uptr kActorStatePtr = 0x8;
constexpr uptr kStateParamsPtr = 0x6A0;

uptr at_main() noexcept {
  const auto env = game::active_env();
  return env.valid() ? env.main_base : 0;
}

uptr at_module() noexcept {
  const auto region = platform::region_at(reinterpret_cast<uptr>(&memview_feature));
  return region ? region->base : 0;
}

uptr at_link() noexcept { return game::link_actor(); }

uptr at_status() noexcept {
  const auto env = game::active_env();
  const uptr link = game::link_actor();
  if (!env.valid() || !link)
    return 0;
  const auto state = env.mem->read_ptr(link + kActorStatePtr);
  if (!state || !*state)
    return 0;
  const auto params = env.mem->read_ptr(*state + kStateParamsPtr);
  return params ? *params : 0;
}

uptr at_camera() noexcept { return game::active_camera(); }

uptr at_gamedata() noexcept {
  const auto gd = game::active_gamedata();
  return gd ? gd->manager() : 0;
}

// The text of String64 object 0.
uptr at_strings() noexcept {
  const auto env = game::active_env();
  const auto gd = game::active_gamedata();
  if (!env.valid() || !gd)
    return 0;
  const auto t = gd->read_type(game::GdKind::String64);
  if (!t || t->count == 0)
    return 0;
  const auto text = env.mem->read_ptr(t->objects + game::GameData::layout(game::GdKind::String64).value_off);
  return text ? *text : 0;
}

struct Place {
  std::string_view name;
  uptr (*addr)() noexcept;
};

constexpr std::array<Place, 7> kPlaces = {{
    {"main", at_main},
    {"sloperinaGZ", at_module},
    {"link actor", at_link},
    {"link status", at_status},
    {"camera", at_camera},
    {"game data", at_gamedata},
    {"save strings", at_strings},
}};

constexpr std::array<std::string_view, kPlaces.size()> kPlaceNames = [] {
  std::array<std::string_view, kPlaces.size()> names{};
  for (usize i = 0; i < kPlaces.size(); ++i)
    names[i] = kPlaces[i].name;
  return names;
}();

bool read_cell(uptr addr, i32 size, u64& value) noexcept {
  value = 0;
  const auto env = game::active_env();
  if (!env.valid() || !env.mem->is_mapped(addr, static_cast<usize>(size), platform::MemPerm::Read))
    return false;
  return env.mem->read_bytes(addr, bytes_of(value).first(static_cast<usize>(size)))
      .has_value();
}

// `value` with the hex digit at `shift` stepped by `dir`, wrapping within the digit.
u64 step_digit(u64 value, i32 shift, int dir) noexcept {
  const u64 digit = ((value >> shift & 0xFu) + static_cast<u64>(dir + 16)) & 0xFu;
  return (value & ~(u64{0xF} << shift)) | digit << shift;
}

void append_buf(StringSink& out, const char* buf, int n) noexcept {
  if (n > 0)
    out.append({buf, static_cast<usize>(n)});
}

}  // namespace

constinit MemViewFeature g_memview{};

i32 MemViewFeature::cell_width() const noexcept {
  return format == MemViewFormat::Float ? kFloatCellW
                                        : 2 * kViewSize[static_cast<usize>(format)];
}

// The row's address, then each hex digit of its cells (a float row: only the address).
i32 MemViewFeature::row_positions() const noexcept {
  return 1 + (format == MemViewFormat::Float ? 0 : 2 * static_cast<i32>(kRowBytes));
}

bool MemViewFeature::editing(Edit e) const noexcept {
  return edit_ == e && app::menu_system().editing();
}

void MemViewFeature::format_address(StringSink& out) const noexcept {
  const uptr addr = editing(Edit::Address) ? edit_addr_ : base_addr_;
  std::array<char, 32> buf{};
  append_buf(out, buf.data(),
             std::snprintf(buf.data(), buf.size(), "address  %0*llx", kAddrDigits,
                           static_cast<unsigned long long>(addr)));
}

// The scroll arrows, then the low digit of each cell's address.
void MemViewFeature::format_header(StringSink& out) const noexcept {
  std::array<char, 80> buf{};
  int used = std::snprintf(buf.data(), buf.size(), "%c %c%*s", render::gfx_icon::kUp,
                           render::gfx_icon::kDown, kCellsCol - 3, "");
  const i32 size = kViewSize[static_cast<usize>(format)];
  for (i32 cell = 0; cell < static_cast<i32>(kRowBytes) / size && used > 0 &&
                     used < static_cast<int>(buf.size());
       ++cell) {
    const auto low = static_cast<unsigned>((base_addr_ + static_cast<uptr>(cell * size)) & 0xFu);
    used += std::snprintf(buf.data() + used, buf.size() - static_cast<usize>(used), "%-*x",
                          cell_width() + 1, low);
  }
  append_buf(out, buf.data(), used < static_cast<int>(buf.size()) ? used : static_cast<int>(buf.size()) - 1);
}

void MemViewFeature::format_row(usize r, StringSink& out) const noexcept {
  const uptr row = base_addr_ + r * kRowBytes;
  std::array<char, 80> buf{};
  const usize cap = buf.size();
  int used = std::snprintf(buf.data(), cap, "%0*llx  ", kAddrDigits,
                           static_cast<unsigned long long>(row));
  const i32 size = kViewSize[static_cast<usize>(format)];
  const i32 width = cell_width();
  for (i32 cell = 0; cell < static_cast<i32>(kRowBytes) / size && used > 0 &&
                     used < static_cast<int>(cap) - 1;
       ++cell) {
    char* at = buf.data() + used;
    const usize left = cap - static_cast<usize>(used);
    u64 value = 0;
    if (!read_cell(row + static_cast<uptr>(cell * size), size, value)) {
      used += std::snprintf(at, left, "%.*s", width, "?????????????????");
    } else if (format == MemViewFormat::Float) {
      const f32 f = std::bit_cast<f32>(static_cast<u32>(value));
      used += std::snprintf(at, left, "%13.6g", static_cast<double>(f));
    } else {
      used += std::snprintf(at, left, "%0*llx", width, static_cast<unsigned long long>(value));
    }
    if (used < static_cast<int>(cap) - 1) {
      buf[static_cast<usize>(used++)] = ' ';
      buf[static_cast<usize>(used)] = 0;
    }
  }
  append_buf(out, buf.data(), used < static_cast<int>(cap) ? used : static_cast<int>(cap) - 1);
}

// A page (all rows) back or on.
void MemViewFeature::page(int dir) noexcept {
  const uptr step = kRows * kRowBytes;
  if (dir < 0)
    base_addr_ = base_addr_ < step ? 0 : base_addr_ - step;
  else if (dir > 0)
    base_addr_ += step;
}

void MemViewFeature::set_place(i32 place) noexcept {
  place_ = place;
  const auto& p = kPlaces[static_cast<usize>(place)];
  if (const uptr addr = p.addr())
    goto_addr(addr);
  else
    render::post_noticef("%s: not found right now", FixedString<32>(p.name).c_str());
}

void MemViewFeature::set_arrow(int dir) noexcept {
  arrow_ = dir < 0 ? 0 : 1;
  if (auto* p = app::menu_system().page(page_id_); p && header_item_ < p->items.size())
    p->items[header_item_].hint = kArrowHints[static_cast<usize>(arrow_)];
}

void MemViewFeature::scroll() noexcept {
  if (arrow_ == 0)
    base_addr_ = base_addr_ >= kRowBytes ? base_addr_ - kRowBytes : 0;
  else
    base_addr_ += kRowBytes;
}

u32 MemViewFeature::dpad_repeat(u32 held, u32 pressed) noexcept {
  if (pressed & kDpad) {
    held_frames_ = 0;
    return pressed & kDpad;
  }
  if (!(held & kDpad))
    return 0;
  ++held_frames_;
  if (held_frames_ >= kRepeatDelay && (held_frames_ - kRepeatDelay) % kRepeatRate == 0)
    return held & kDpad;
  return 0;
}

// --- the address line ---------------------------------------------------------------------------

void MemViewFeature::start_address_edit() noexcept {
  edit_addr_ = base_addr_;
  edit_pos_ = kAddrDigits - 1;
  edit_ = Edit::Address;
  app::menu_system().start_edit(
      [this](u32 held, u32 pressed, u32) noexcept { return address_edit(held, pressed); },
      "d-left/right: digit   d-up/down: change   L: go");
}

bool MemViewFeature::address_edit(u32 held, u32 pressed) noexcept {
  const u32 fired = dpad_repeat(held, pressed);
  if (fired & app::btn::DLeft) {
    edit_pos_ = edit_pos_ > 0 ? edit_pos_ - 1 : 0;
  } else if (fired & app::btn::DRight) {
    edit_pos_ = edit_pos_ < kAddrDigits - 1 ? edit_pos_ + 1 : kAddrDigits - 1;
  } else if (fired & (app::btn::DUp | app::btn::DDown)) {
    const i32 shift = (kAddrDigits - 1 - edit_pos_) * kDigitBits;
    edit_addr_ = static_cast<uptr>(step_digit(edit_addr_, shift, (fired & app::btn::DUp) ? 1 : -1));
  } else if (pressed & app::btn::L) {
    goto_addr(edit_addr_);
    render::post_noticef("memory %0*lx", kAddrDigits, static_cast<unsigned long>(base_addr_));
    edit_ = Edit::None;
    return false;
  }
  return true;
}

bool MemViewFeature::address_cursor(i16& start, i16& len) const noexcept {
  if (!editing(Edit::Address))
    return false;
  start = static_cast<i16>(kAddressDigitsCol + edit_pos_);
  len = 1;
  return true;
}

// --- rows ---------------------------------------------------------------------------------------

void MemViewFeature::start_row_edit(usize r) noexcept {
  edit_row_ = r;
  edit_pos_ = 0;
  edit_ = Edit::Row;
  app::menu_system().start_edit(
      [this](u32 held, u32 pressed, u32) noexcept { return row_edit(held, pressed); },
      "d-l/r: move  d-u/d: change  L on address: watch it");
}

bool MemViewFeature::row_cursor(i16& start, i16& len) const noexcept {
  if (!editing(Edit::Row))
    return false;
  const i32 pos = edit_pos_ < row_positions() ? edit_pos_ : row_positions() - 1;
  if (pos == 0) {
    start = 0;
    len = static_cast<i16>(kAddrDigits);
    return true;
  }
  const i32 digit = pos - 1;
  const i32 cell_digits = 2 * kViewSize[static_cast<usize>(format)];
  start = static_cast<i16>(kCellsCol + digit / cell_digits * (cell_width() + 1) +
                           digit % cell_digits);
  len = 1;
  return true;
}

void MemViewFeature::change_digit(uptr row, int dir) noexcept {
  const i32 digit = edit_pos_ - 1;
  const i32 size = kViewSize[static_cast<usize>(format)];
  const i32 cell_digits = 2 * size;
  const uptr addr = row + static_cast<uptr>(digit / cell_digits * size);
  const i32 shift = (cell_digits - 1 - digit % cell_digits) * kDigitBits;
  u64 value = 0;
  if (!read_cell(addr, size, value))
    return;
  value = step_digit(value, shift, dir);
  const auto env = game::active_env();
  if (!env.valid() ||
      !env.mem->write_bytes(addr, bytes_of(std::as_const(value)).first(static_cast<usize>(size)))) {
    render::post_notice("that memory is read-only");
  }
}

// A memory watch on the row's address, as the current view's type; then the watches menu.
void MemViewFeature::watch_row(uptr row) noexcept {
  auto& w = watches_feature();
  for (usize i = 0; i < w.watch_count(); ++i) {
    if (const auto* m = w.watch_at(i); m && m->addr == row) {
      render::post_notice("that address is already watched");
      return;
    }
  }
  if (!w.add_watch(row, kViewWatch[static_cast<usize>(format)], "")) {
    render::post_notice("that address is already watched");
    return;
  }
  render::post_noticef("added watch %0*lx", kAddrDigits, static_cast<unsigned long>(row));
  auto& ms = app::menu_system();
  const u16 watches = app::MenuBuilder(ms, ms.root_page()).submenu("watches").page_id();
  if (watches != app::MenuBuilder::kNoPage)
    ms.goto_page(watches);
}

// Goes where the pointer under the cursor points.
void MemViewFeature::follow_pointer(uptr row) noexcept {
  const i32 cell = (edit_pos_ - 1) / (2 * 8);
  u64 target = 0;
  const auto env = game::active_env();
  if (read_cell(row + static_cast<uptr>(cell * 8), 8, target) && env.valid() &&
      env.mem->is_mapped(static_cast<uptr>(target), 1, platform::MemPerm::Read)) {
    goto_addr(static_cast<uptr>(target));
    render::post_noticef("memory %0*lx", kAddrDigits, static_cast<unsigned long>(base_addr_));
  } else {
    render::post_notice("that doesn't point anywhere readable");
  }
}

bool MemViewFeature::row_edit(u32 held, u32 pressed) noexcept {
  const uptr row = base_addr_ + edit_row_ * kRowBytes;
  const i32 n = row_positions();
  if (edit_pos_ >= n)
    edit_pos_ = n - 1;
  const u32 fired = dpad_repeat(held, pressed);
  if (fired & app::btn::DLeft) {
    edit_pos_ = edit_pos_ > 0 ? edit_pos_ - 1 : 0;
  } else if (fired & app::btn::DRight) {
    edit_pos_ = edit_pos_ < n - 1 ? edit_pos_ + 1 : n - 1;
  } else if (edit_pos_ > 0 && (fired & (app::btn::DUp | app::btn::DDown))) {
    change_digit(row, (fired & app::btn::DUp) ? 1 : -1);
  } else if (pressed & app::btn::L) {
    edit_ = Edit::None;
    if (edit_pos_ == 0)
      watch_row(row);
    else if (format == MemViewFormat::Pointer)
      follow_pointer(row);
    return false;
  }
  return true;
}

// --- the arrows ---------------------------------------------------------------------------------

// Scrolls a row at once, then on while L is held.
void MemViewFeature::start_scroll() noexcept {
  scroll();
  held_frames_ = 0;
  edit_ = Edit::Scroll;
  app::menu_system().start_edit([this](u32 held, u32, u32) noexcept { return scroll_edit(held); },
                                kArrowHints[static_cast<usize>(arrow_)]);
}

bool MemViewFeature::scroll_edit(u32 held) noexcept {
  if (!(held & app::btn::L)) {
    edit_ = Edit::None;
    return false;
  }
  ++held_frames_;
  if (held_frames_ >= kRepeatDelay && (held_frames_ - kRepeatDelay) % kRepeatRate == 0)
    scroll();
  return true;
}

// --- menu ---------------------------------------------------------------------------------------

void MemViewFeature::open_at(uptr addr, MemViewFormat view) noexcept {
  goto_addr(addr);
  format = view;
  if (page_id_ == 0xFFFFu)
    return;
  auto& ms = app::menu_system();
  ms.goto_page(page_id_);
  if (auto* p = ms.page(page_id_); p && kFirstRow < p->items.size())
    p->cursor = kFirstRow;
}

void MemViewFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("memory", [this](app::MenuBuilder& m) {
      page_id_ = m.page_id();
      auto* pg = app::menu_system().page(page_id_);
      if (!pg)
        return;
      // main's start the first time; then wherever it was left (0 included).
      pg->on_enter = [this]() noexcept {
        if (!shown_)
          goto_addr(at_main());
        shown_ = true;
      };
      m.dynamic_value(
           "", [this](StringSink& out) noexcept { format_address(out); }, true,
           [this]() noexcept { start_address_edit(); }, [this](int dir) noexcept { page(dir); })
          .activate_on_press()
          .cursor([](i16& start, i16& len) noexcept {
            return memview_feature().address_cursor(start, len);
          })
          .grid()
          .hint("L: type an address   d-left/right: a page back/on");
      m.choice("view", format, kViewNames);
      m.choice(
           "go to", [this]() noexcept { return place_; },
           [this](i32 v) noexcept { set_place(v); }, kPlaceNames)
          .hint("d-left/right: jump there");
      header_item_ = pg->items.size();
      m.dynamic_value(
           "", [this](StringSink& out) noexcept { format_header(out); }, true,
           [this]() noexcept { start_scroll(); }, [this](int dir) noexcept { set_arrow(dir); })
          .activate_on_press()
          .cursor([](i16& start, i16& len) noexcept {
            start = memview_feature().arrow_ ? 2 : 0;
            len = 1;
            return true;
          })
          .grid()
          .hint(kArrowHints[0]);
      for (usize r = 0; r < kRows; ++r) {
        m.dynamic_value(
             "", [this, r](StringSink& out) noexcept { format_row(r, out); }, true,
             [this, r]() noexcept { start_row_edit(r); }, [this](int dir) noexcept { page(dir); })
            .activate_on_press()
            .cursor([](i16& start, i16& len) noexcept {
              return memview_feature().row_cursor(start, len);
            })
            .grid()
            .hint("L: edit this row   d-left/right: a page back/on");
      }
    });
  });
}

bool MemViewFeature::remote_memview(std::string_view /*args*/, StringSink& out) noexcept {
  out.cat("0x", Hex{base_addr_, 16});
  return true;
}

std::span<const app::FeatureVerb> MemViewFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("memview", &MemViewFeature::remote_memview)};
  return kVerbs;
}

}  // namespace gz::features
