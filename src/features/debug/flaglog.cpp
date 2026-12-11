#include "core/binary.hpp"
#include "features/debug/flaglog.hpp"

#include <array>
#include <bit>
#include <cstdio>
#include <cstring>

#include "app/lang.hpp"
#include "app/remote.hpp"
#include "app/runtime.hpp"
#include "app/settings.hpp"
#include "core/alloc.hpp"
#include "app/ui/builder.hpp"
#include "features/views/savepos.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"
#include "game/link.hpp"
#include "platform/fs.hpp"
#include "platform/log.hpp"
#include "platform/time.hpp"
#include "render/cpu_ui.hpp"

#include "game/generated/flagnames.h"

#ifndef PACKAGE_VERSION
#define PACKAGE_VERSION "dev"
#endif

namespace gz::features {

namespace {

constexpr std::string_view kFlagLogDir = platform::sd_path<"flaglog">();
constexpr std::string_view kStatusFile = platform::sd_path<"flaglog/PlayerStatusChanges.csv">();
constexpr std::string_view kStoryFile = platform::sd_path<"flaglog/StoryEvents.csv">();
constexpr std::string_view kStatusPrefix = "PlayerStatus.";
constexpr std::string_view kEventPrefix = "HavePlayedEvent.";
constexpr std::string_view kTalkedPrefix = "HaveTalked_Special.";
constexpr int kMaxFiles = 999;
constexpr std::string_view kCsvHeader =
    "date,time,frame,source,map,x,y,z,link_state,type,hash,name,old,new,note\n";
constexpr std::string_view kStoryHeader =
    "date,time,frame,source,map,x,y,z,link_state,type,hash,name,old,new,note,cause,event,event_ago,"
    "npc,last_area,area_ago,entrance,arrival_event,message_target\n";
constexpr u32 kUiMessageTarget = 0x58E02405u;  // UI_MessageTargetActorName (String64)
constexpr u32 kStrMap = 0x1D6189DAu;
constexpr u32 kStrEvent = 0xA242CCC2u;
constexpr u32 kStrStarter = 0x3AD1FD51u;
constexpr u32 kStrSpawn = 0x0B570AB2u;
constexpr int kRecentSeconds = 10;  // an event or map change this recent is the cause
constexpr int kNpcSeconds = 60;     // an NPC's event this recent names the NPC

// Named fields left out: where Link is and which way he faces, for the map screen (every step).
constexpr std::array<std::string_view, 1> kIgnored = {"Player_Rot_For_Map"};

constexpr int kBulkLimit = 256;           // more changes than this in one pass: one row
constexpr u32 kMuteGap = 2 * kGameFps;    // frames: a change this soon after the last is "quick"
constexpr u8 kMuteBurst = 10;             // quick changes in a row before a field is muted
constexpr int kWriteGap = kGameFps;       // frames between writes to the SD card
constexpr usize kBufSize = 16384;         // rows waiting to be written, per file
constexpr u32 kNoticeGap = kGameFps;      // frames between on-screen notices of flags written
constexpr usize kLineLen = 96;
constexpr usize kMaxTracked = 6144;
constexpr usize kMaxStrings = 128;

// GameData object header: bit 0 of the reset bits, cleared on an area change; the save file, 0 for
// the save slot.
constexpr u32 kFieldResetBits = 0x08;
constexpr u32 kFieldSaveFile = 0x10;

constexpr std::array<game::GdKind, 4> kKinds = {game::GdKind::Bool, game::GdKind::Int,
                                                game::GdKind::Enum, game::GdKind::Float};

std::string_view kind_name(game::GdKind k) noexcept {
  switch (k) {
    case game::GdKind::Int: return "Int";
    case game::GdKind::Bool: return "Bool";
    case game::GdKind::Float: return "Float";
    case game::GdKind::Enum: return "Enum";
    default: return "";
  }
}

struct Tracked {
  uptr value = 0;  // address of the value in the game's object
  u32 hash = 0;
  u32 last = 0;  // the value as last seen (a Bool in the low byte)
  u32 last_frame = 0;
  game::GdKind kind = game::GdKind::Int;
  u8 burst = 0;  // quick changes in a row
  bool muted = false;
  bool status = false;  // PlayerStatus.*: its rows go to the player status file
  bool story = false;   // a quest's stage: also to the story file when the game changes it
  bool event = false;   // a HavePlayedEvent.* / HaveTalked_Special.* Bool
};

struct TrackedStr {
  u32 index = 0, hash = 0, last_frame = 0;
  u8 burst = 0;
  bool muted = false, status = false;
  FixedString<64> last{};
};

// Where a type's objects were when the copy was taken: if they move, it's taken again.
struct Place {
  uptr objects = 0;
  u32 count = 0;
};

struct Sink {
  FixedString<64> path{};
  std::array<char, kBufSize> buf{};
  usize len = 0;
  u32 rows = 0, muted = 0;
  bool open = false;    // rows go to it
  bool failed = false;  // couldn't be made or written: nothing more until its switch is cycled
};

struct State {
  Sink flags{}, status{}, story{};
  int file_number = 0;  // the flags-NNN.csv in use; 0 = not looked for yet
  bool recording = false;
  FixedVec<Tracked, kMaxTracked> fields{};
  std::array<int, 4> n_by_kind{};
  std::array<Place, 4> places{};
  FixedVec<TrackedStr, kMaxStrings> strings{};
  Place string_place{};
  u64 start_tick = 0;
  int frames_since_write = 0;
  std::array<std::array<char, kLineLen>, FlagLogFeature::kLines> lines{};
  usize line_head = 0, line_count = 0;
  int notice_pending = 0;
  u32 notice_frame = 0;
  // What happened last, for the story file's causes.
  FixedString<96> recent_event{};
  u64 recent_event_tick = 0;
  FixedString<136> recent_area{};
  FixedString<64> recent_entrance{}, recent_arrival{};
  u64 recent_area_tick = 0;
  // What the last exit reserved, kept until the map changes.
  FixedString<64> reserved_spawn{}, reserved_event{}, reserved_starter{};
  // One pass's changes.
  std::array<u16, kBulkLimit> changed{};
  std::array<u32, kBulkLimit> changed_old{};
};
constinit State g{};

// The game's own frame counter (the CSV's frame column, and every gap counted in frames).
u32 frame_now() noexcept { return game::frame_counter(); }

usize kind_index(game::GdKind k) noexcept { return static_cast<usize>(k); }

std::string_view field_name(u32 hash) noexcept {
  const char* n = flagname(hash);
  return n ? std::string_view(n) : std::string_view{};
}

std::string_view choice_name(u32 field, u32 choice) noexcept {
  int lo = 0, hi = flagchoices_count - 1;
  while (lo <= hi) {
    const int mid = (lo + hi) / 2;
    const flagchoice_t& c = flagchoices[mid];
    if (c.field == field && c.choice == choice)
      return c.name;
    if (c.field < field || (c.field == field && c.choice < choice))
      lo = mid + 1;
    else
      hi = mid - 1;
  }
  return {};
}

// A field worth watching: it has a known name and isn't ignored. `status`: a PlayerStatus.* field.
bool watched(u32 hash, bool& status) noexcept {
  const auto name = field_name(hash);
  if (name.empty())
    return false;
  for (const auto ignored : kIgnored) {
    if (name == ignored)
      return false;
  }
  status = name.starts_with(kStatusPrefix);
  return true;
}

// `s` with anything that would break a CSV field (commas, quotes, control bytes) as '_'.
template <usize N>
void csv_text(FixedString<N>& out, std::string_view s) noexcept {
  out.clear();
  for (const char c : s)
    out.push_back((c == ',' || c == '"' || c < 0x20 || c > 0x7E) ? '_' : c);
}

// The local date and time: "13/11/2026 15:47:02" (full) and "13/11 15:47:02" (brief); empty if the
// clock can't be read. Asked once a frame.
struct LocalTime {
  std::array<char, 40> full{};
  std::array<char, 32> brief{};
  u32 frame = 0;
  bool asked = false;
};
constinit LocalTime g_time{};

const LocalTime& local_time() noexcept {
  const u32 now = frame_now();
  if (g_time.asked && now == g_time.frame)
    return g_time;
  g_time.asked = true;
  g_time.frame = now;
  g_time.full[0] = g_time.brief[0] = 0;
  if (const auto cal = platform::now_calendar()) {
    std::snprintf(g_time.full.data(), g_time.full.size(), "%02d/%02d/%04d %02d:%02d:%02d", cal->day,
                  cal->month, cal->year, cal->hour, cal->minute, cal->second);
    std::snprintf(g_time.brief.data(), g_time.brief.size(), "%02d/%02d %02d:%02d:%02d", cal->day,
                  cal->month, cal->hour, cal->minute, cal->second);
  }
  return g_time;
}

void format_value(StringSink& out, game::GdKind kind, u32 hash, u32 value) noexcept {
  switch (kind) {
    case game::GdKind::Bool: out.append_int(value & 0xFFu); return;
    case game::GdKind::Int: out.append_int(static_cast<i32>(value)); return;
    case game::GdKind::Enum:
      if (const auto c = choice_name(hash, value); !c.empty()) {
        out.cat(c);
      } else {
        out.cat("0x", Hex{value, 8, false});
      }
      return;
    case game::GdKind::Float: out.append_fixed(std::bit_cast<f32>(value), 3); return;
    default: out.append_int(value); return;
  }
}

int seconds_since(u64 tick) noexcept {
  const u64 freq = platform::tick_frequency();
  if (!tick || !freq)
    return -1;
  return static_cast<int>((platform::monotonic_ticks() - tick) / freq);
}

// --- the files ------------------------------------------------------------------------------------

bool file_exists(std::string_view path) noexcept {
  auto& fs = platform::sd_fs();
  auto h = fs.open_file(path, platform::OpenMode::Read);
  if (!h)
    return false;
  fs.close_file(*h);
  return true;
}

void flush(Sink& out) noexcept {
  if (!out.len || out.path.empty())
    return;
  const auto bytes = bytes_of(std::as_const(out.buf).data(), out.len);
  if (!platform::append_file(platform::sd_fs(), out.path.view(), bytes)) {
    platform::log_printf("flag logging: couldn't write %s", out.path.c_str());
    out.failed = true;
    out.open = false;
  }
  out.len = 0;
}

void flush_all() noexcept {
  g.frames_since_write = 0;
  flush(g.flags);
  flush(g.status);
  flush(g.story);
}

void append(Sink& out, std::string_view text) noexcept {
  if (!out.open)
    return;
  if (out.len + text.size() > out.buf.size())
    flush(out);
  if (out.open && out.len + text.size() <= out.buf.size()) {
    std::memcpy(out.buf.data() + out.len, text.data(), text.size());
    out.len += text.size();
  }
}

// numbered: the newest flags-NNN.csv (the highest number before the first gap), or flags-001.csv;
// else `file`. Each is added to, and made with `header` when new.
bool open_sink(Sink& out, bool numbered, std::string_view file, std::string_view header) noexcept {
  auto& fs = platform::sd_fs();
  (void)platform::ensure_dir_path(fs, kFlagLogDir);
  out.len = 0;
  out.rows = out.muted = 0;
  auto numbered_path = [&out](int n) noexcept {
    std::array<char, 64> buf{};
    std::snprintf(buf.data(), buf.size(), "%.*s/flags-%03d.csv", static_cast<int>(kFlagLogDir.size()),
                  kFlagLogDir.data(), n);
    out.path.assign(buf.data());
  };
  if (numbered && !g.file_number) {
    while (g.file_number < kMaxFiles) {
      numbered_path(g.file_number + 1);
      if (!file_exists(out.path.view()))
        break;
      ++g.file_number;
    }
    if (!g.file_number)
      g.file_number = 1;
  }
  if (numbered)
    numbered_path(g.file_number);
  else
    out.path.assign(file);
  bool made = false;
  if (!file_exists(out.path.view())) {
    if (!fs.create_file(out.path.view(), 0)) {
      platform::log_printf("flag logging: couldn't make %s", out.path.c_str());
      out.path.clear();
      out.failed = true;
      return false;
    }
    made = true;
  }
  out.open = true;
  if (made)
    append(out, header);
  return true;
}

void close_sink(Sink& out, const char* what) noexcept {
  if (out.open) {
    flush(out);
    platform::log_printf("flag logging: %s stopped (%s, %u rows)", what, out.path.c_str(), out.rows);
  }
  out.open = false;
}

// --- rows -----------------------------------------------------------------------------------------

// One row to `out`: the context (date, time, map, Link), then type,hash,name,old,new,note, then
// `extra` (more columns, already CSV-safe). True if it went to an open file.
bool add_row(Sink& out, bool by_module, std::string_view type, u32 hash, std::string_view old_value,
             std::string_view new_value, std::string_view note, std::string_view extra = {}) noexcept {
  if (!out.open)
    return false;
  std::array<char, 1536> row{};
  StringSink s(row);
  const auto& t = local_time();
  s.cat(t.full.data(), ",");
  const u64 freq = platform::tick_frequency();
  const u64 centis = freq ? (platform::monotonic_ticks() - g.start_tick) * 100u / freq : 0;
  s.cat(centis / 100u, ".", Pad{centis % 100u, 2, '0'}, ",", frame_now());
  s.cat(by_module ? ",sloperinaGZ," : ",game,");
  FixedString<48> clean{};
  if (const auto gd = game::active_gamedata()) {
    if (const auto map = gd->get_str(kStrMap))
      csv_text(clean, map->view());
  }
  s.cat(clean.view(), ",");
  if (const auto pos = game::link_drawn_pos()) {
    s.cat(Fixed{pos->x, 2}, ",", Fixed{pos->y, 2}, ",", Fixed{pos->z, 2});
  } else {
    s.cat(",,");
  }
  s.cat(",");
  FixedString<48> state{};
  (void)savepos_link_state(state);
  csv_text(clean, state.view());
  s.cat(clean.view(), ",", type, ",");
  if (hash) {
    s.cat("0x", Hex{hash, 8, false});
  }
  s.cat(",");
  if (hash)
    s.cat(field_name(hash));
  s.cat(",", old_value, ",", new_value, ",", note);
  if (!extra.empty()) {
    s.cat(",", extra);
  }
  s.cat("\n");
  append(out, s.view());
  ++out.rows;
  return out.open;
}

// The start of a recording in a file: what's watched.
void add_start_row(Sink& out) noexcept {
  std::array<char, 200> note{};
  const auto* build = app::runtime_state().build;
  const std::string_view version = build ? build->version : std::string_view{};
  std::snprintf(note.data(), note.size(),
                "sloperinaGZ %s on game %.*s: watching %d fields (Bool %d; Int %d; Enum %d; Float %d; "
                "String %d)",
                PACKAGE_VERSION, static_cast<int>(version.size()), version.data(),
                static_cast<int>(g.fields.size() + g.strings.size()),
                g.n_by_kind[kind_index(game::GdKind::Bool)], g.n_by_kind[kind_index(game::GdKind::Int)],
                g.n_by_kind[kind_index(game::GdKind::Enum)], g.n_by_kind[kind_index(game::GdKind::Float)],
                static_cast<int>(g.strings.size()));
  FixedString<200> clean{};
  csv_text(clean, note.data());
  (void)add_row(out, false, "start", 0, "", "", clean.view());
}

// A "bulk" or "reload" row, to every open file.
void add_marker_row(bool by_module, std::string_view type, std::string_view note) noexcept {
  (void)add_row(g.flags, by_module, type, 0, "", "", note);
  (void)add_row(g.status, by_module, type, 0, "", "", note);
  (void)add_row(g.story, by_module, type, 0, "", "", note);
}

// A flag change for the log menu's "event flags" list, and the log.
void keep_flag_line(u32 hash, std::string_view old_text, std::string_view new_text,
                    bool by_module) noexcept {
  const auto name = field_name(hash);
  if (name.empty())
    return;
  const char* brief = local_time().brief.data();
  const char* mark = by_module ? " (sloperinaGZ)" : "";
  std::snprintf(g.lines[g.line_head].data(), kLineLen, "%s%s%.*s %.*s -> %.*s%s", brief,
                brief[0] ? " " : "", static_cast<int>(name.size()), name.data(),
                static_cast<int>(old_text.size()), old_text.data(), static_cast<int>(new_text.size()),
                new_text.data(), mark);
  g.line_head = (g.line_head + 1) % FlagLogFeature::kLines;
  if (g.line_count < FlagLogFeature::kLines)
    ++g.line_count;
  platform::log_printf("event flag: %.*s %.*s -> %.*s%s", static_cast<int>(name.size()), name.data(),
                       static_cast<int>(old_text.size()), old_text.data(),
                       static_cast<int>(new_text.size()), new_text.data(), mark);
}

// The NPC an event belongs to: "Npc_Kokiri_Mido_Child_C1_N" -> "Npc_Kokiri_Mido_Child" (cut at the
// first part after the second with capitals but no small letters; digits count as neither).
// Empty if not an NPC's.
std::string_view npc_of_event(std::string_view event) noexcept {
  if (!event.starts_with("Npc_"))
    return {};
  usize end = 0, i = 0;
  int part = 0;
  while (i < event.size()) {
    bool lower = false, code = false;
    while (i < event.size() && event[i] != '_') {
      if (event[i] >= 'a' && event[i] <= 'z')
        lower = true;
      else if (event[i] >= 'A' && event[i] <= 'Z')
        code = true;
      ++i;
    }
    if (part >= 2 && code && !lower)
      break;
    end = i;
    ++part;
    if (i < event.size())
      ++i;
  }
  return sv_slice(event, 0, end);
}

// A quest stage the game changed, to StoryEvents.csv, with what most likely caused it.
void add_story_row(u32 hash, std::string_view old_text, std::string_view new_text) noexcept {
  FixedString<48> state{};
  (void)savepos_link_state(state);
  const bool in_event = state.view().starts_with("Evt");
  const int event_ago = g.recent_event.empty() ? -1 : seconds_since(g.recent_event_tick);
  const int area_ago = g.recent_area.empty() ? -1 : seconds_since(g.recent_area_tick);
  std::string_view npc{};
  if (event_ago >= 0 && event_ago <= kNpcSeconds)
    npc = npc_of_event(g.recent_event.view());
  std::array<char, 400> cause{};
  const auto ev = g.recent_event.view();
  if (in_event && event_ago >= 0 && event_ago <= kNpcSeconds) {
    const auto who = npc.empty() ? ev : npc;
    std::snprintf(cause.data(), cause.size(), "%s %.*s (%.*s)",
                  state.size() > 3 && state.view()[3] == 'T' ? "talking:" : "event:",
                  static_cast<int>(who.size()), who.data(), static_cast<int>(ev.size()), ev.data());
  } else if (in_event) {
    std::snprintf(cause.data(), cause.size(), "an event (%s)", state.c_str());
  } else if (area_ago >= 0 && area_ago <= kRecentSeconds) {
    std::snprintf(cause.data(), cause.size(), "entering %s%s%s", g.recent_area.c_str(),
                  g.recent_arrival.empty() ? "" : " - arrival event ", g.recent_arrival.c_str());
  } else if (event_ago >= 0 && event_ago <= kRecentSeconds) {
    std::snprintf(cause.data(), cause.size(), "after the event %s", g.recent_event.c_str());
  } else {
    std::snprintf(cause.data(), cause.size(), "unknown: no event or map change just before");
  }
  std::array<char, 1024> extra{};
  StringSink e(extra);
  FixedString<400> clean{};
  auto column = [&](std::string_view text, bool comma = true) noexcept {
    csv_text(clean, text);
    e.cat(clean.view());
    if (comma)
      e.cat(",");
  };
  column(cause.data());
  column(ev);
  if (event_ago >= 0)
    e.cat(event_ago);
  e.cat(",");
  column(npc);
  column(g.recent_area.view());
  if (area_ago >= 0)
    e.cat(area_ago);
  e.cat(",");
  column(g.recent_entrance.view());
  column(g.recent_arrival.view());
  FixedString<64> target{};
  if (const auto gd = game::active_gamedata())
    target = gd->get_str(kUiMessageTarget).value_or(FixedString<64>{});
  column(target.view(), false);
  (void)add_row(g.story, false, "Enum", hash, old_text, new_text, "", e.view());
  const auto name = field_name(hash);
  platform::log_printf("story event: %.*s %.*s -> %.*s (%s)", static_cast<int>(name.size()),
                       name.data(), static_cast<int>(old_text.size()), old_text.data(),
                       static_cast<int>(new_text.size()), new_text.data(), cause.data());
}

// "Event flag written to CSV", at most once every kNoticeGap frames; the ones in between are
// counted into the next notice.
void notice_frame_end() noexcept {
  const u32 now = frame_now();
  if (!g.notice_pending || (g.notice_frame && now - g.notice_frame < kNoticeGap))
    return;
  if (g.notice_pending == 1)
    render::post_notice("Event flag written to CSV");
  else
    render::post_noticef("%d event flags written to CSV", g.notice_pending);
  g.notice_pending = 0;
  g.notice_frame = now ? now : 1;
}

// --- the copy -------------------------------------------------------------------------------------

u32 read_value(const game::GameEnv& env, const Tracked& f) noexcept {
  if (f.kind == game::GdKind::Bool)
    return env.mem->read<u8>(f.value).value_or(0);
  return env.mem->read<u32>(f.value).value_or(0);
}

// Every watched String64 field, and its text now.
void take_strings(const game::GameData& gd, const game::GameEnv& env) noexcept {
  g.strings.clear();
  g.reserved_spawn.clear();
  g.reserved_event.clear();
  g.reserved_starter.clear();
  const auto type = gd.read_type(game::GdKind::String64);
  g.string_place = type ? Place{type->objects, type->count} : Place{};
  if (!type)
    return;
  for (u32 slot = 0; slot < type->table_size && !g.strings.full(); ++slot) {
    const auto pair = env.mem->read<std::array<u32, 2>>(type->table + static_cast<usize>(slot) * 8u);
    if (!pair)
      continue;
    const u32 hash = (*pair)[0], index = (*pair)[1];
    bool status = false;
    if (!hash || index >= type->count || !watched(hash, status))
      continue;
    const auto text = gd.get_str_index(*type, index);
    if (!text)
      continue;
    TrackedStr& t = *g.strings.emplace_back();
    t = TrackedStr{};
    t.index = index;
    t.hash = hash;
    t.status = status;
    t.last = *text;
  }
}

// Takes the copy: every watched saved progress field of each kind. False if GameData isn't ready.
bool take_copy() noexcept {
  g.fields.clear();
  const auto env = game::active_env();
  const auto gd = game::active_gamedata();
  if (!env.valid() || !gd)
    return false;
  for (const game::GdKind kind : kKinds) {
    const auto type = gd->read_type(kind);
    const auto lay = game::GameData::layout(kind);
    if (!type || !env.mem->is_mapped(type->objects, static_cast<usize>(type->count) * lay.stride,
                                     platform::MemPerm::Read)) {
      g.fields.clear();
      return false;
    }
    // In the objects' order, as the game keeps them: each object's hash from the lookup table.
    auto scratch = game_scratch();
    const std::span<u32> hash_of = scratch.array<u32>(type->count);
    if (hash_of.size() != type->count) {
      g.fields.clear();
      return false;
    }
    for (u32 slot = 0; slot < type->table_size; ++slot) {
      const auto pair = env.mem->read<std::array<u32, 2>>(type->table + static_cast<usize>(slot) * 8u);
      if (pair && (*pair)[0] && (*pair)[1] < type->count)
        hash_of[(*pair)[1]] = (*pair)[0];
    }
    g.n_by_kind[kind_index(kind)] = 0;
    for (u32 index = 0; index < type->count; ++index) {
      const u32 hash = hash_of[index];
      bool status = false;
      if (!hash || g.fields.full() || !watched(hash, status))
        continue;
      const uptr object = type->objects + static_cast<usize>(index) * lay.stride;
      const u32 reset_bits = env.mem->read<u32>(object + kFieldResetBits).value_or(1);
      const i32 save_file = env.mem->read<i32>(object + kFieldSaveFile).value_or(-1);
      if (save_file != 0 || (reset_bits & 1u))
        continue;
      Tracked& f = *g.fields.emplace_back();
      f = Tracked{};
      f.value = object + lay.value_off;
      f.hash = hash;
      f.kind = kind;
      f.status = status;
      const auto name = field_name(hash);
      f.event = kind == game::GdKind::Bool &&
                (name.starts_with(kEventPrefix) || name.starts_with(kTalkedPrefix));
      for (int q = 0; q < data_n_quests && !f.story; ++q)
        f.story = data_quests[q].hash == hash;
      f.last = read_value(env, f);
      ++g.n_by_kind[kind_index(kind)];
    }
    g.places[kind_index(kind)] = {type->objects, type->count};
  }
  take_strings(*gd, env);
  return g.fields.size() > 0;
}

// The types' objects are where the copy found them.
bool places_same(const game::GameData& gd) noexcept {
  for (const game::GdKind kind : kKinds) {
    const auto type = gd.read_type(kind);
    const Place& p = g.places[kind_index(kind)];
    if (!type || type->objects != p.objects || type->count != p.count)
      return false;
  }
  const auto strings = gd.read_type(game::GdKind::String64);
  return strings && strings->objects == g.string_place.objects &&
         strings->count == g.string_place.count;
}

void stop() noexcept {
  close_sink(g.flags, "flags");
  close_sink(g.status, "player status");
  close_sink(g.story, "story events");
  g.recording = false;
  g.fields.clear();
}

// The copy, when a switch is on: false until GameData is ready.
bool start() noexcept {
  const auto gd = game::active_gamedata();
  if (!platform::sd_fs().is_mounted() || !gd || !gd->ready() || !take_copy())
    return false;
  g.recording = true;
  g.notice_pending = 0;
  g.recent_event.clear();
  g.recent_event_tick = 0;
  g.recent_area.clear();
  g.recent_entrance.clear();
  g.recent_arrival.clear();
  g.recent_area_tick = 0;
  g.start_tick = platform::monotonic_ticks();
  platform::log_printf("flag logging: watching %d fields", static_cast<int>(g.fields.size() + g.strings.size()));
  return true;
}

// Each file open while its switch is on (and it hasn't failed).
void sync_files(const FlagLogFeature& f) noexcept {
  if (f.enabled && !g.flags.open && !g.flags.failed && open_sink(g.flags, true, {}, kCsvHeader)) {
    add_start_row(g.flags);
    platform::log_printf("flag logging: recording flag changes to %s", g.flags.path.c_str());
  }
  if (f.log_player_status && !g.status.open && !g.status.failed &&
      open_sink(g.status, false, kStatusFile, kCsvHeader)) {
    add_start_row(g.status);
    platform::log_printf("flag logging: recording player status to %s", g.status.path.c_str());
  }
  if (f.log_story && !g.story.open && !g.story.failed &&
      open_sink(g.story, false, kStoryFile, kStoryHeader)) {
    add_start_row(g.story);
    platform::log_printf("flag logging: recording story events to %s", g.story.path.c_str());
  }
}

// Quick changes in a row, and whether that's enough to mute.
bool count_quick(u32& last_frame, u8& burst, u32 now) noexcept {
  const bool quick = last_frame && now - last_frame < kMuteGap;
  burst = quick ? static_cast<u8>(burst < 255 ? burst + 1 : 255) : 0;
  last_frame = now ? now : 1;
  return burst >= kMuteBurst;
}

void compare(const game::GameEnv& env, bool by_module) noexcept {
  const u32 now = frame_now();
  int n_changed = 0;
  for (usize i = 0; i < g.fields.size(); ++i) {
    Tracked& f = g.fields[i];
    const u32 value = read_value(env, f);
    if (value == f.last)
      continue;
    if (n_changed < kBulkLimit) {
      g.changed[static_cast<usize>(n_changed)] = static_cast<u16>(i);
      g.changed_old[static_cast<usize>(n_changed)] = f.last;
    }
    ++n_changed;
    f.last = value;
  }
  if (n_changed > kBulkLimit) {
    std::array<char, 96> note{};
    std::snprintf(note.data(), note.size(),
                  "%d fields changed at once (a save loaded or a reset); not listed", n_changed);
    add_marker_row(by_module, "bulk", note.data());
    return;
  }
  // First what happened (events going on), so a stage changed in the same frame is put down to it.
  for (int c = 0; c < n_changed; ++c) {
    const Tracked& f = g.fields[g.changed[static_cast<usize>(c)]];
    if (f.event && (f.last & 0xFFu) && !(g.changed_old[static_cast<usize>(c)] & 0xFFu)) {
      auto name = field_name(f.hash);
      name.remove_prefix(name.starts_with(kEventPrefix) ? kEventPrefix.size() : kTalkedPrefix.size());
      g.recent_event.assign(name);
      g.recent_event_tick = platform::monotonic_ticks();
    }
  }
  for (int c = 0; c < n_changed; ++c) {
    Tracked& f = g.fields[g.changed[static_cast<usize>(c)]];
    const u32 old = g.changed_old[static_cast<usize>(c)];
    Sink& out = f.status ? g.status : g.flags;
    std::array<char, 24> old_buf{}, new_buf{};
    StringSink old_text(old_buf), new_text(new_buf);
    format_value(old_text, f.kind, f.hash, old);
    format_value(new_text, f.kind, f.hash, f.last);
    if (f.story && !by_module && g.story.open)
      add_story_row(f.hash, old_text.view(), new_text.view());
    const bool mute = count_quick(f.last_frame, f.burst, now);
    if (f.muted || !out.open)
      continue;
    if (mute) {
      f.muted = true;
      ++out.muted;
      (void)add_row(out, by_module, "muted", f.hash, old_text.view(), new_text.view(),
                    "keeps changing (a timer or a held value?): not logged any more in this file");
      continue;
    }
    if (add_row(out, by_module, kind_name(f.kind), f.hash, old_text.view(), new_text.view(), "") &&
        !f.status) {
      keep_flag_line(f.hash, old_text.view(), new_text.view(), by_module);
      ++g.notice_pending;
    }
  }
}

void compare_strings(const game::GameData& gd, bool by_module) noexcept {
  const u32 now = frame_now();
  const auto type = gd.read_type(game::GdKind::String64);
  if (!type)
    return;
  for (usize i = 0; i < g.strings.size(); ++i) {
    TrackedStr& t = g.strings[i];
    const auto text = gd.get_str_index(*type, t.index);
    if (!text || text->view() == t.last.view())
      continue;
    FixedString<64> old_text{}, new_text{};
    csv_text(old_text, t.last.view());
    csv_text(new_text, text->view());
    t.last = *text;
    if (!text->empty()) {
      if (t.hash == kStrSpawn)
        g.reserved_spawn = *text;
      else if (t.hash == kStrEvent)
        g.reserved_event = *text;
      else if (t.hash == kStrStarter)
        g.reserved_starter = *text;
    }
    Sink& out = t.status ? g.status : g.flags;
    if (t.hash == kStrMap) {
      std::array<char, 256> note{};
      std::snprintf(note.data(), note.size(), "entrance %s; arrival event %s; starter %s",
                    g.reserved_spawn.empty() ? "-" : g.reserved_spawn.c_str(),
                    g.reserved_event.empty() ? "-" : g.reserved_event.c_str(),
                    g.reserved_starter.empty() ? "-" : g.reserved_starter.c_str());
      FixedString<256> clean{};
      csv_text(clean, note.data());
      (void)add_row(out, by_module, "area", t.hash, old_text.view(), new_text.view(), clean.view());
      g.recent_area.assign(old_text.empty() ? std::string_view{"-"} : old_text.view());
      g.recent_area.cat(" -> ", new_text.view());
      g.recent_entrance = g.reserved_spawn;
      g.recent_arrival = g.reserved_event;
      g.recent_area_tick = platform::monotonic_ticks();
      g.reserved_spawn.clear();
      g.reserved_event.clear();
      g.reserved_starter.clear();
      continue;
    }
    const bool mute = count_quick(t.last_frame, t.burst, now);
    if (t.muted || !out.open)
      continue;
    if (mute) {
      t.muted = true;
      ++out.muted;
      (void)add_row(out, by_module, "muted", t.hash, old_text.view(), new_text.view(),
                    "keeps changing: not logged any more in this file");
      continue;
    }
    (void)add_row(out, by_module, "String", t.hash, old_text.view(), new_text.view(), "");
  }
}

// "flags: flags-003.csv, 412 rows" (or off, waiting, ...).
void sink_text(const Sink& out, bool on, std::string_view what, StringSink& s) noexcept {
  const FixedString<32> name(app::tr(what));
  if (!on) {
    app::trf(s, "%s: off", name.c_str());
  } else if (!platform::sd_fs().is_mounted()) {
    app::trf(s, "%s: no SD card access", name.c_str());
  } else if (out.failed) {
    app::trf(s, "%s: couldn't write the file (see the log)", name.c_str());
  } else if (out.open) {
    auto file = out.path.view();
    if (file.size() > kFlagLogDir.size() + 1)
      file.remove_prefix(kFlagLogDir.size() + 1);
    app::trf(s, "%s: %s, %u rows", name.c_str(), FixedString<64>(file).c_str(),
             static_cast<unsigned>(out.rows));
  } else {
    app::trf(s, "%s: waiting for the game's fields", name.c_str());
  }
}

}  // namespace

constinit FlagLogFeature g_flaglog{};

std::string_view FlagLogFeature::line(usize i) const noexcept {
  if (i >= g.line_count)
    return {};
  return g.lines[(g.line_head + kLines - 1 - i) % kLines].data();
}

void FlagLogFeature::frame(bool end_of_frame) noexcept {
  if (!enabled) {
    close_sink(g.flags, "flags");
    g.flags.failed = false;
  }
  if (!log_player_status) {
    close_sink(g.status, "player status");
    g.status.failed = false;
  }
  if (!log_story) {
    close_sink(g.story, "story events");
    g.story.failed = false;
  }
  if (!enabled && !log_player_status && !log_story) {
    if (g.recording)
      stop();
    return;
  }
  if (!g.recording && (end_of_frame || !start()))
    return;
  if (!end_of_frame)
    sync_files(*this);
  const auto env = game::active_env();
  const auto gd = game::active_gamedata();
  if (!env.valid() || !gd || !gd->ready())
    return;  // loading: the values may be half made
  if (!places_same(*gd)) {
    if (take_copy()) {
      add_marker_row(end_of_frame, "reload",
                     "the game's fields moved (a reset?): copied again; not listed");
    } else {
      flush_all();
      g.recording = false;  // start() takes a new copy once the fields are back; the files stay open
    }
    return;
  }
  compare_strings(*gd, end_of_frame);
  compare(env, end_of_frame);
  if (end_of_frame)
    notice_frame_end();
  if (end_of_frame &&
      (++g.frames_since_write >= kWriteGap || g.flags.len > kBufSize / 2 ||
       g.status.len > kBufSize / 2 || g.story.len > kBufSize / 2))
    flush_all();
}

void FlagLogFeature::on_frame(bool /*menu_open*/) noexcept { frame(false); }

void FlagLogFeature::on_frame_end() noexcept { frame(true); }

void FlagLogFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("flag logging", [this](app::MenuBuilder& m) {
      m.setting_toggle("record flag changes", enabled)
          .hint("named flag changes, added to the newest flaglog/flags-NNN.csv")
          .log_label("flag logging:")
          .setting_toggle("record player status", log_player_status)
          .hint("health, magic, rupees, equipment, bottles to flaglog/PlayerStatusChanges.csv")
          .log_label("player status log:")
          .setting_toggle("record story events", log_story)
          .hint("quest stages the game changes, and why, to flaglog/StoryEvents.csv")
          .log_label("story events log:")
          .back("return")
          .dynamic_value("", [this](StringSink& out) noexcept {
            sink_text(g.flags, enabled, "flags", out);
          })
          .dynamic_value("", [this](StringSink& out) noexcept {
            sink_text(g.status, log_player_status, "player status", out);
          })
          .dynamic_value("", [this](StringSink& out) noexcept {
            sink_text(g.story, log_story, "story events", out);
          })
          .footer_rows(3);
    });
  });
}

void FlagLogFeature::on_settings(app::SettingsVisitor& s) noexcept {
  s.visit("flag_log", enabled);
  s.visit("flag_log_player_status", log_player_status);
  s.visit("flag_log_story", log_story);
}

bool FlagLogFeature::remote_flaglog(std::string_view args, StringSink& out) noexcept {
  (void)app::remote_toggle_flag("flaglog", args, enabled, out);
  return true;
}

std::span<const app::FeatureVerb> FlagLogFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("flaglog", &FlagLogFeature::remote_flaglog)};
  return kVerbs;
}

}  // namespace gz::features
