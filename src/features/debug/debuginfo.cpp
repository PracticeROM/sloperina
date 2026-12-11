#include "features/debug/debuginfo.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <optional>

#include "app/lang.hpp"
#include "app/runtime.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "features/debug/flaglog.hpp"
#include "features/debug/memview.hpp"
#include "game/gamedata.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

// --- heap -----------------------------------------------------------------------------------------

constexpr u32 kMemoryTypeHeap = 5;
constexpr u32 kHeapRefreshFrames = 30;

struct HeapInfo {
  u64 start = 0, size = 0;    // the heap region
  u64 mapped = 0, blocks = 0;  // how much of it is mapped, in how many blocks
  u64 total = 0, used = 0;     // the game's memory
  u32 updated_at = 0;
  bool ok = false;  // the region is known
};
constinit HeapInfo g_heap{};

void heap_update() noexcept {
  const u32 now = app::runtime_state().frames_run;
  if (g_heap.ok && now - g_heap.updated_at < kHeapRefreshFrames)
    return;
  g_heap.updated_at = now;
  const auto heap = platform::heap_region();
  g_heap.ok = heap.has_value();
  g_heap.start = heap ? heap->base : 0;
  g_heap.size = heap ? heap->size : 0;
  g_heap.total = platform::total_memory().value_or(0);
  g_heap.used = platform::used_memory().value_or(0);
  g_heap.mapped = 0;
  g_heap.blocks = 0;
  if (!heap)
    return;
  platform::for_each_region(heap->base, heap->end(), {}, [](const platform::Region& r) {
    if ((r.type & 0xFFu) == kMemoryTypeHeap) {
      g_heap.mapped += r.size;
      ++g_heap.blocks;
    }
    return true;
  });
}

// Bytes as MiB with one decimal.
void append_mib(StringSink& out, u64 bytes) noexcept {
  out.cat(bytes >> 20, ".", ((bytes & 0xFFFFFu) * 10u) >> 20, " MiB");
}

enum HeapLine : int { kHeapRegion, kHeapMapped, kHeapMemory, kHeapFree, kHeapLines };

void format_heap_line(int line, StringSink& out) noexcept {
  heap_update();
  std::array<char, 24> first{}, second{};
  StringSink a(first), b(second);
  switch (line) {
    case kHeapRegion:
      if (!g_heap.ok) {
        out.cat(app::tr("heap region   unknown"));
        return;
      }
      append_mib(a, g_heap.size);
      app::trf(out, "heap region   %010llx  %s", static_cast<unsigned long long>(g_heap.start),
               first.data());
      return;
    case kHeapMapped:
      append_mib(a, g_heap.mapped);
      app::trf(out, "heap in use   %s in %d blocks", first.data(), static_cast<int>(g_heap.blocks));
      return;
    case kHeapMemory:
      append_mib(a, g_heap.total);
      append_mib(b, g_heap.used);
      app::trf(out, "memory        %s of %s used", second.data(), first.data());
      return;
    default:
      append_mib(a, g_heap.total > g_heap.used ? g_heap.total - g_heap.used : 0);
      app::trf(out, "memory free   %s", first.data());
      return;
  }
}

// --- pause research -------------------------------------------------------------------------------

struct PauseField {
  std::string_view name;
  u32 hash;
  bool is_int;
};
constexpr std::array<PauseField, 9> kPauseFields = {{
    {"IsPause", 0x604AEBE1u, false},
    {"GamePauseRequestCount", 0x64A61098u, true},
    {"PreGamePauseRequestCount", 0xEF935C2Du, true},
    {"PostGamePauseRequestCount", 0xE8D033EAu, true},
    {"IsPreGamePause", 0xBF5BF25Fu, false},
    {"IsPostGamePause", 0xC2F987DBu, false},
    {"IsSceneTransitionPause", 0x9A9506E7u, false},
    {"IsEventBancChangePause", 0xF96989B6u, false},
    {"IsChangingBancFromRequestToPause", 0xF8633C7Fu, false},
}};

// Logged with them, not in the menu. 'b' Bool, 'e' Enum (its hash), 'f' Float.
struct ExtraField {
  std::string_view name;
  u32 hash;
  char type;
};
constexpr std::array<ExtraField, 6> kExtraFields = {{
    {"UI_IsNeedOpenShortCut", 0xE596D2BBu, 'b'},
    {"UI_IsShortCutBCancel", 0x16BF1503u, 'b'},
    {"UI_CurrentShortCutCategory", 0x2852C25Cu, 'e'},
    {"Sequence_ShortCutOpenHoldCounter", 0x28CB0DE7u, 'f'},
    {"Sequence_IsDisableTransitionPlusMenu", 0x9B24B37Cu, 'b'},
    {"menu screen (0x578D41E1)", 0x578D41E1u, 'e'},
}};

constinit std::array<std::optional<i32>, kPauseFields.size()> g_pause_last{};
constinit std::array<std::optional<u32>, kExtraFields.size()> g_extra_last{};
constinit bool g_pause_seen = false;  // the last values are held

std::optional<i32> pause_value(const PauseField& f) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd)
    return std::nullopt;
  if (f.is_int)
    return gd->get_int(f.hash);
  if (auto b = gd->get_bool(f.hash))
    return *b ? 1 : 0;
  return std::nullopt;
}

// The raw bits (a float's too).
std::optional<u32> extra_value(const ExtraField& f) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd)
    return std::nullopt;
  switch (f.type) {
    case 'b':
      if (auto b = gd->get_bool(f.hash))
        return *b ? 1u : 0u;
      return std::nullopt;
    case 'e':
      return gd->get_enum(f.hash);
    default:
      if (auto v = gd->get_float(f.hash))
        return std::bit_cast<u32>(*v);
      return std::nullopt;
  }
}

void format_extra(const ExtraField& f, std::optional<u32> raw, StringSink& out) noexcept {
  if (!raw)
    out.cat("??");
  else if (f.type == 'e')
    out.cat(Hex{*raw, 8, false});
  else if (f.type == 'f')
    out.cat(Fixed{std::bit_cast<f32>(*raw), 2});
  else
    out.cat(*raw);
}

void research_frame() noexcept {
  const u32 frame = app::runtime_state().frames_run;
  for (usize i = 0; i < kPauseFields.size(); ++i) {
    const auto value = pause_value(kPauseFields[i]);
    if (g_pause_seen && value != g_pause_last[i]) {
      platform::log_printf("pause research: frame %u: %.*s %d -> %d", frame,
                           static_cast<int>(kPauseFields[i].name.size()), kPauseFields[i].name.data(),
                           g_pause_last[i].value_or(-1), value.value_or(-1));
    }
    g_pause_last[i] = value;
  }
  for (usize i = 0; i < kExtraFields.size(); ++i) {
    const auto value = extra_value(kExtraFields[i]);
    if (g_pause_seen && value != g_extra_last[i]) {
      std::array<char, 24> was{}, now{};
      StringSink was_out(was), now_out(now);
      format_extra(kExtraFields[i], g_extra_last[i], was_out);
      format_extra(kExtraFields[i], value, now_out);
      platform::log_printf("pause research: frame %u: %.*s %s -> %s", frame,
                           static_cast<int>(kExtraFields[i].name.size()), kExtraFields[i].name.data(),
                           was.data(), now.data());
    }
    g_extra_last[i] = value;
  }
  g_pause_seen = true;
}

// --- log ------------------------------------------------------------------------------------------

constexpr int kLogRows = 5;          // messages shown at once
constexpr usize kMaxLogTypes = 24;
constexpr usize kLogTypeMaxLen = 18;  // a ':' further in isn't after a type
constexpr usize kLogLineWidth = 60;
constexpr std::string_view kFlagLogType = "event flag";

enum LogFilter : int { kFilterAll, kFilterProblems, kFilterFlags, kFilterFirstType };

constinit std::array<FixedString<20>, kMaxLogTypes> g_log_types{};
constinit usize g_n_log_types = 0;
constinit int g_log_filter = kFilterAll;
constinit int g_log_top = 0;  // how many matching messages are scrolled past

// A message's type: what's before its ':' (letters and spaces, a short way in), or "other".
std::string_view log_type(std::string_view message) noexcept {
  usize n = 0;
  while (n < message.size() && n < kLogTypeMaxLen &&
         ((message[n] >= 'a' && message[n] <= 'z') || message[n] == ' '))
    ++n;
  if (n > 0 && n < message.size() && message[n] == ':')
    return sv_slice(message, 0, n);
  return "other";
}

// A message saying something couldn't be done.
bool log_problem(std::string_view message) noexcept {
  static constexpr std::array<std::string_view, 7> kWords = {
      "couldn't", "can't", "fail", "refused", "not found", "error", "abandoned"};
  for (const auto w : kWords) {
    if (message.find(w) != std::string_view::npos)
      return true;
  }
  return false;
}

// The types present, for the filter.
void log_scan_types() noexcept {
  g_n_log_types = 0;
  for (usize i = 0; i < platform::kLogLines; ++i) {
    const auto message = platform::log_line(i);
    if (message.empty())
      continue;
    const auto type = log_type(message);
    if (type == kFlagLogType)
      continue;
    usize known = 0;
    while (known < g_n_log_types && g_log_types[known].view() != type)
      ++known;
    if (known == g_n_log_types && g_n_log_types < kMaxLogTypes)
      g_log_types[g_n_log_types++].assign(type);
  }
  if (g_log_filter >= kFilterFirstType + static_cast<int>(g_n_log_types))
    g_log_filter = kFilterAll;
}

std::string_view filter_name(int filter) noexcept {
  switch (filter) {
    case kFilterAll: return "all";
    case kFilterProblems: return "problems";
    case kFilterFlags: return "event flags";
    default: return g_log_types[static_cast<usize>(filter - kFilterFirstType)].view();
  }
}

bool log_matches(std::string_view message) noexcept {
  if (g_log_filter == kFilterAll || g_log_filter == kFilterFlags)
    return true;
  if (g_log_filter == kFilterProblems)
    return log_problem(message);
  const usize index = static_cast<usize>(g_log_filter - kFilterFirstType);
  return index < g_n_log_types && log_type(message) == g_log_types[index].view();
}

// The n-th matching message (newest first), or empty; `count`: how many match.
std::string_view log_nth(int n, int* count = nullptr) noexcept {
  std::string_view found{};
  int matching = 0;
  const bool flags = g_log_filter == kFilterFlags;  // the flag log's own list
  const usize lines = flags ? FlagLogFeature::kLines : platform::kLogLines;
  for (usize i = 0; i < lines; ++i) {
    const auto message = flags ? flaglog_feature().line(i) : platform::log_line(i);
    if (message.empty() || !log_matches(message))
      continue;
    if (matching == n)
      found = message;
    ++matching;
  }
  if (count)
    *count = matching;
  return found;
}

int log_count() noexcept {
  int count = 0;
  (void)log_nth(0, &count);
  return count;
}

int max_top(int count) noexcept { return count > kLogRows ? count - kLogRows : 0; }

constinit u16 g_log_page = app::MenuBuilder::kNoPage;  // set when the page is built
constinit u16 g_log_filter_item = 0;
constinit std::array<std::string_view, kFilterFirstType + kMaxLogTypes> g_log_type_names{};
constinit FixedString<160> g_log_hint{};

// Keeps the window on the matching messages in range, and the scroll bar beside it told where it
// is; how many match.
int log_window() noexcept {
  const int count = log_count();
  g_log_top = std::clamp(g_log_top, 0, max_top(count));
  if (auto* p = app::menu_system().page(g_log_page)) {
    p->inner_items = count > kLogRows ? count : kLogRows;
    p->inner_top = g_log_top;
  }
  return count;
}

// The filter's choices are the types seen now, and its hint what the chosen one shows.
i32 get_log_filter() noexcept {
  log_scan_types();
  const usize n = kFilterFirstType + g_n_log_types;
  for (usize k = 0; k < n; ++k)
    g_log_type_names[k] = filter_name(static_cast<int>(k));
  FixedString<100> what;
  auto ws = what.sink();
  if (g_log_filter == kFilterAll)
    ws.cat(app::tr("every message, newest first (all also in sd:/sloperinaGZ/log.txt)"));
  else if (g_log_filter == kFilterProblems)
    ws.cat(app::tr("anything that couldn't be done"));
  else if (g_log_filter == kFilterFlags)
    ws.cat(app::tr("flag changes recorded by flag logging (debug > flag logging), newest first"));
  else
    app::trf(ws, "messages about %s", FixedString<24>(filter_name(g_log_filter)).c_str());
  g_log_hint.assign(app::tr("which messages:"));
  g_log_hint.cat("\n  ", app::tr(filter_name(g_log_filter)), ": ", what.view());
  if (auto* p = app::menu_system().page(g_log_page); p && g_log_filter_item < p->items.size()) {
    app::MenuItem& it = p->items[g_log_filter_item];
    if (auto* ch = std::get_if<app::ChoiceData>(&it.data))
      ch->options = std::span<const std::string_view>(g_log_type_names.data(), n);
    it.hint = g_log_hint.view();
  }
  return g_log_filter;
}

void set_log_filter(i32 filter) noexcept {
  g_log_filter = filter;
  g_log_top = 0;
}

// The up arrow (with which messages show) or the down arrow.
void format_log_arrow(int dir, StringSink& out) noexcept {
  const int count = log_window();
  const int last = g_log_top + kLogRows < count ? g_log_top + kLogRows : count;
  std::array<char, 40> buf{};
  const int n = dir < 0 ? std::snprintf(buf.data(), buf.size(), "%c  %d-%d / %d", render::gfx_icon::kUp,
                                        count ? g_log_top + 1 : 0, last, count)
                        : std::snprintf(buf.data(), buf.size(), "%c", render::gfx_icon::kDown);
  if (n > 0) {
    const usize len = static_cast<usize>(n) < buf.size() ? static_cast<usize>(n) : buf.size() - 1;
    out.append({buf.data(), len});
  }
}

void scroll_log(int dir) noexcept {
  g_log_top = std::clamp(g_log_top + dir, 0, max_top(log_count()));
  (void)log_window();
}

// Only gz's arrow shows the cursor.
bool arrow_cursor(const app::MenuItem&, i16& start, i16& len) noexcept {
  start = 0;
  len = 1;
  return true;
}

void add_log_arrow(app::MenuBuilder& m, int dir) noexcept {
  static constexpr std::array<std::string_view, 0> kNoParts{};
  m.buttons("", 1, [dir](int) noexcept { scroll_log(dir); },
            [dir](StringSink& out) noexcept { format_log_arrow(dir, out); })
      .part_hints(kNoParts, true)
      .item_cursor(arrow_cursor)
      .indent(1)  // as the messages, the scroll bar left of them
      .hint(dir < 0 ? "L: scroll to newer (held: keeps going)"
                    : "L: scroll to older (held: keeps going)");
}

// A log message, cut at a word with "..." when it's longer than a row holds.
void format_log_row(int row, StringSink& out) noexcept {
  if (row == 0)
    (void)log_window();
  const auto message = log_nth(g_log_top + row);
  if (message.size() <= kLogLineWidth) {
    out.cat(message);
    return;
  }
  usize cut = kLogLineWidth - 3;
  while (cut > kLogLineWidth / 2 && message[cut] != ' ')
    --cut;
  if (message[cut] != ' ')
    cut = kLogLineWidth - 3;
  out.cat(sv_slice(message, 0, cut), "...");
}

}  // namespace

constinit DebugInfoFeature g_debuginfo{};

void DebugInfoFeature::on_frame(bool /*menu_open*/) noexcept {
  if (pause_log)
    research_frame();
}

void DebugInfoFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("heap", [](app::MenuBuilder& m) {
      m.action("view the heap in memory",
               []() noexcept {
                 heap_update();
                 if (g_heap.ok)
                   memview_feature().open_at(g_heap.start, MemViewFormat::Pointer);
               })
          .hint("L: debug > memory at the start of the heap")
          .back("return")
          .blank();
      for (int line = 0; line < kHeapLines; ++line)
        m.dynamic_value("", [line](StringSink& out) noexcept { format_heap_line(line, out); });
    });
    d.submenu("memory", [](app::MenuBuilder&) {});
    d.submenu("pause research", [this](app::MenuBuilder& m) {
      m.check(
           "log changes", [this]() noexcept { return pause_log; },
           [this](bool on) noexcept {
             pause_log = on;
             g_pause_seen = false;
           })
          .hint("every change of these to the log, also with the menu closed (open the game's pause "
                "screen)")
          .heading("Sequence_");
      for (const PauseField& f : kPauseFields) {
        const PauseField* p = &f;
        if (f.is_int) {
          m.number(
              f.name, [p]() noexcept { return pause_value(*p).value_or(app::kNumUnknown); },
              [p](i32 value) noexcept {
                if (auto gd = game::active_gamedata(); gd.has_value())
                  (void)gd->set_int(p->hash, value);
              });
        } else {
          m.check(
              f.name, [p]() noexcept { return pause_value(*p).value_or(0) == 1; },
              [p](bool on) noexcept {
                if (auto gd = game::active_gamedata(); gd.has_value())
                  (void)gd->set_bool(p->hash, on);
              });
        }
        m.hint("the game's own value; changing it is an experiment");
      }
      m.end_group();
    });
    d.submenu("flag logging", [](app::MenuBuilder&) {});
    d.submenu("log", [](app::MenuBuilder& m) {
      g_log_page = m.page_id();
      m.heading("log history");
      if (const auto* pg = app::menu_system().page(g_log_page))
        g_log_filter_item = static_cast<u16>(pg->items.size());
      m.choice("filter", get_log_filter, set_log_filter, std::span(g_log_type_names.data(), 1))
          .log_label("");  // the list shows the filter: no log message for it
      add_log_arrow(m, -1);
      const i32 first = app::menu_system().page(g_log_page)
                            ? static_cast<i32>(app::menu_system().page(g_log_page)->items.size())
                            : 0;
      for (int row = 0; row < kLogRows; ++row) {
        // grey: they can't be selected; indented, room for the scroll bar left of them
        m.dynamic_value("", [row](StringSink& out) noexcept { format_log_row(row, out); })
            .indent(1);
      }
      m.inner_list(first, kLogRows, kLogRows, 0);
      add_log_arrow(m, 1);
    });
  });
}

}  // namespace gz::features
