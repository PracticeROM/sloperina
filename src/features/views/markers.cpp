#include "core/binary.hpp"
#include "features/views/markers.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <optional>
#include <span>

#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "features/debug/freecam.hpp"
#include "features/debug/placer.hpp"
#include "features/link/hsstore.hpp"
#include "features/link/position.hpp"
#include "game/actors.hpp"
#include "game/camera.hpp"
#include "game/gamedata.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"
#include "render/overlay3d.hpp"

namespace gz::features {

namespace {

// Kept outside MarkersFeature (which has a vptr, so lives in .data) so they stay in .bss.
constinit FixedVec<Marker, kMarkersMax> g_list{};
constinit FixedString<32> g_edit_title{};
// markers.txt is read and written through this (at most kMarkersMax lines of ~110 bytes).
constinit std::array<char, 4096> g_io{};

constexpr u32 kSaveGapFrames = 30;

constexpr u32 kColour = 0xFF00FFFFu;
constexpr u32 kRingSegs = 24;
constexpr f32 kRingRadius = 0.5f;
constexpr f32 kRingLift = 0.03f;
constexpr f32 kBeamHeight = 6.0f;
constexpr f32 kBeamWidth = 0.04f;
// The beam's three edges, at 0, 120 and 240 degrees round the marker.
constexpr std::array<Vec2, 3> kBeamEdges = {
    Vec2{0.0f, 1.0f}, Vec2{0.8660254f, -0.5f}, Vec2{-0.8660254f, -0.5f}};

// Row columns: the delete cross, the shown box, then name, x, y, z and map.
constexpr i32 kColShow = 2;
constexpr i32 kColName = 6;
constexpr i32 kNameMax = 12;
constexpr i32 kGapNum = 1;
constexpr i32 kGapText = 2;
constexpr i32 kLineMax = 60;

enum Part : i32 { kRemove, kShow, kName, kEdit, kParts };

constexpr std::array<std::string_view, kParts> kPartHints = {{
    "L: delete the marker (L again to be sure)",
    "L: show or hide it",
    "L: rename it",
    "L: edit its x, y, z, or take Link to it",
}};

constexpr std::array<std::string_view, 3> kSourceWords = {{"hook", "camera", "browser"}};

constexpr std::array<std::string_view, 4> kStepLabels = {{"0.01", "0.1", "1", "10"}};
constexpr std::array<f64, 4> kStepVals = {{0.01, 0.1, 1.0, 10.0}};

constexpr std::array<std::string_view, 3> kAxisLabels = {{"x", "y", "z"}};
constexpr std::array<std::string_view, 3> kAxisHints = {{
    "d-left/right: move the marker along x by the step (L held: ten steps)",
    "d-left/right: move the marker up or down by the step (L held: ten steps)",
    "d-left/right: move the marker along z by the step (L held: ten steps)",
}};

// Splits off the next comma-separated field of `rest` (trimmed); false once nothing is left.
bool split_csv_field(std::string_view& rest, std::string_view& field) noexcept {
  if (rest.empty())
    return false;
  const usize comma = rest.find(',');
  field = trim_ascii(sv_slice(rest, 0, comma));
  rest = comma == std::string_view::npos ? std::string_view{} : sv_slice(rest, comma + 1);
  return true;
}

f32 axis_of(const Vec3& v, usize axis) noexcept {
  return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

f32& axis_of(Vec3& v, usize axis) noexcept {
  return axis == 0 ? v.x : (axis == 1 ? v.y : v.z);
}

// Writes `text` into `line` from column `at`, cut to `width`.
void put_col(std::span<char> line, i32 at, i32 width, std::string_view text) noexcept {
  for (i32 i = 0; i < width && static_cast<usize>(i) < text.size(); ++i) {
    const usize at_i = static_cast<usize>(at + i);
    if (at_i < line.size())
      line[at_i] = text[static_cast<usize>(i)];
  }
}

std::string_view map_text(const Marker& m) noexcept {
  return m.map.empty() ? std::string_view{"?"} : m.map.view();
}

}  // namespace

constinit MarkersFeature g_markers{};

// --- the list -----------------------------------------------------------------------------------

void MarkersFeature::clear() noexcept {
  g_list.clear();
  changed();
}

bool MarkersFeature::add_marker(Vec3 pos, std::string_view map, std::string_view label,
                                bool shown) noexcept {
  if (g_list.full())
    return false;
  Marker m{};
  m.hidden = !shown;
  m.pos = pos;
  m.map.assign(sv_slice(map, 0, kMarkerMapMax));
  m.name.assign(sv_slice(label, 0, kMarkerNameMax));
  if (!g_list.push_back(m))
    return false;
  changed();
  return true;
}

bool MarkersFeature::mark(MarkSource source) noexcept {
  if (g_list.full()) {
    render::post_notice("the markers are full: delete one first");
    return false;
  }
  std::optional<Vec3> pos;
  FixedString<48> name{};
  switch (source) {
    case MarkSource::Hook:
      pos = hsstore_feature().hook_pos();
      if (!pos)
        render::post_notice("no hookshot hook to mark: fire the hookshot first");
      break;
    case MarkSource::Freecam:
      if (freecam_feature().enabled && placer_feature().mode == PlacerMode::Off) {
        if (const auto pose = game::CameraSteer::read_pose()) {
          pos = Vec3{static_cast<f32>(pose->eye[0]), static_cast<f32>(pose->eye[1]),
                     static_cast<f32>(pose->eye[2])};
        }
      }
      if (!pos)
        render::post_notice("turn the free camera on first");
      break;
    case MarkSource::Browser: {
      game::ActorInfo a{};
      if (const uptr actor = placer_feature().selected(); actor && game::actor_read(actor, a)) {
        pos = a.pos;
        name.assign(a.name.view());
      } else {
        pos = placer_feature().spot();
      }
      if (!pos)
        render::post_notice("open the actor browser first (debug > actors)");
      break;
    }
  }
  if (!pos)
    return false;
  if (name.empty()) {
    name.cat(kSourceWords[static_cast<usize>(source)], ' ', static_cast<i64>(g_list.size() + 1));
  }
  const auto map = game::current_map();
  if (!add_marker(*pos, map.view(), name.view()))
    return false;
  const Marker& m = g_list[g_list.size() - 1];
  platform::log_printf("markers: %s at %.2f %.2f %.2f in %s", m.name.c_str(),
                       static_cast<double>(m.pos.x), static_cast<double>(m.pos.y),
                       static_cast<double>(m.pos.z), map.empty() ? "?" : map.c_str());
  render::post_noticef("marked %s: %.2f %.2f %.2f", m.name.c_str(), static_cast<double>(m.pos.x),
                       static_cast<double>(m.pos.y), static_cast<double>(m.pos.z));
  return true;
}

void MarkersFeature::remove(usize i) noexcept {
  if (i >= g_list.size())
    return;
  g_list.remove_at(i);
  changed();
}

void MarkersFeature::set_shown(usize i, bool shown) noexcept {
  if (i >= g_list.size() || g_list[i].hidden == !shown)
    return;
  g_list[i].hidden = !shown;
  changed();
}

void MarkersFeature::rename(usize i, std::string_view name) noexcept {
  if (i >= g_list.size() || name.empty())
    return;
  g_list[i].name.assign(sv_slice(name, 0, kMarkerNameMax));
  changed();
}

void MarkersFeature::set_axis(usize i, usize axis, f32 value) noexcept {
  if (i >= g_list.size() || axis > 2 || axis_of(g_list[i].pos, axis) == value)
    return;
  axis_of(g_list[i].pos, axis) = value;
  changed();
}

bool MarkersFeature::goto_marker(usize i) noexcept {
  if (i >= g_list.size())
    return false;
  const Marker& m = g_list[i];
  if (!position_feature().goto_pos(m.pos.x, m.pos.y, m.pos.z)) {
    render::post_notice("can't move Link right now");
    return false;
  }
  const auto map = game::current_map();
  platform::log_printf("markers: go to %s at %.2f %.2f %.2f (marked in %.*s, now in %s)",
                       m.name.c_str(), static_cast<double>(m.pos.x), static_cast<double>(m.pos.y),
                       static_cast<double>(m.pos.z), static_cast<int>(map_text(m).size()),
                       map_text(m).data(), map.empty() ? "?" : map.c_str());
  render::post_noticef("go to marker %s", m.name.c_str());
  return true;
}

// --- the file -----------------------------------------------------------------------------------

bool MarkersFeature::save_file(platform::IFileSystem& fs) const noexcept {
  StringSink out(g_io);
  out.cat("# sloperinaGZ markers: shown, x, y, z, map, name\n");
  for (const Marker& m : g_list) {
    out.cat(m.hidden ? "0" : "1");
    for (const f32 v : {m.pos.x, m.pos.y, m.pos.z}) {
      out.cat(", ", Fixed{v, 2});
    }
    out.cat(", ", m.map.view(), ", ", m.name.view(), "\n");
  }
  (void)fs.create_dir(platform::kSdDir);
  return fs.write_file(kMarkersPath, bytes_of(std::as_const(g_io).data(), out.size()))
      .has_value();
}

bool MarkersFeature::load_file(platform::IFileSystem& fs) noexcept {
  auto n = fs.read_file(kMarkersPath, bytes_of(g_io.data(), g_io.size()));
  if (!n.has_value())
    return false;
  g_list.clear();

  std::string_view text(g_io.data(), *n);
  while (!text.empty()) {
    usize nl = 0;
    while (nl < text.size() && text[nl] != '\n')
      ++nl;
    std::string_view line = trim_ascii(sv_slice(text, 0, nl));
    text.remove_prefix(nl < text.size() ? nl + 1 : text.size());
    if (line.empty() || line.front() == '#')
      continue;

    std::string_view f_shown, f_x, f_y, f_z, f_map;
    if (!split_csv_field(line, f_shown) || !split_csv_field(line, f_x) ||
        !split_csv_field(line, f_y) || !split_csv_field(line, f_z) ||
        !split_csv_field(line, f_map)) {
      continue;
    }
    const std::string_view f_name = trim_ascii(line);
    if (f_shown != "0" && f_shown != "1")
      continue;
    const auto x = parse_f32(f_x), y = parse_f32(f_y), z = parse_f32(f_z);
    if (!x || !y || !z)
      continue;
    (void)add_marker({*x, *y, *z}, f_map, f_name, f_shown == "1");
  }
  saved_version_ = version_;
  return true;
}

bool MarkersFeature::reload() noexcept {
  if (!load_file(platform::sd_fs())) {
    render::post_notice("no markers file to read (sd:/sloperinaGZ/markers.txt)");
    return false;
  }
  platform::log_printf("markers: read %u from markers.txt", static_cast<unsigned>(g_list.size()));
  render::post_noticef("read %u markers", static_cast<unsigned>(g_list.size()));
  return true;
}

void MarkersFeature::on_init() noexcept {
  (void)load_file(platform::sd_fs());
  saved_version_ = version_;
}

void MarkersFeature::on_frame(bool /*menu_open*/) noexcept {
  if (version_ != saved_version_ && ++frames_since_change_ >= kSaveGapFrames) {
    if (save_file(platform::sd_fs()))
      platform::log_printf("markers: saved %u", static_cast<unsigned>(g_list.size()));
    else
      platform::log_printf("markers: couldn't write markers.txt");
    saved_version_ = version_;
  }
  if (built_version_ != version_)
    rebuild_list_page();
  if (app::menu_system().current_page() != list_page_id_)
    armed_ = -1;
}

// --- drawing ------------------------------------------------------------------------------------

void MarkersFeature::on_overlay(render::Overlay3D& ov) noexcept {
  if (!show_markers)
    return;
  for (const Marker& m : g_list) {
    if (m.hidden)
      continue;
    ov.ring({m.pos.x, m.pos.y + kRingLift, m.pos.z}, kRingRadius, kRingSegs, kColour, false);
    if (!show_beams)
      continue;
    for (const Vec2 e : kBeamEdges) {
      const Vec3 base{m.pos.x + e.x * kBeamWidth, m.pos.y, m.pos.z + e.y * kBeamWidth};
      ov.line(base, base + Vec3{0.0f, kBeamHeight, 0.0f}, kColour, false);
    }
  }
}

void MarkersFeature::on_settings(app::SettingsVisitor& v) noexcept {
  v.visit("markers_shown", show_markers);
  v.visit("markers_beam", show_beams);
}

// --- the menu -----------------------------------------------------------------------------------

// Each column as wide as its longest entry or its heading.
MarkersFeature::Columns MarkersFeature::columns() const noexcept {
  Columns c{};
  c.name = 4;  // "name"
  c.coord = {1, 1, 1};
  for (usize i = 0; i < g_list.size(); ++i) {
    const i32 n = armed_ == static_cast<i32>(i) ? 7 : static_cast<i32>(g_list[i].name.size());
    c.name = std::clamp(n, c.name, kNameMax);
    for (usize k = 0; k < 3; ++k) {
      std::array<char, 24> v{};
      const int w = std::snprintf(v.data(), v.size(), "%.2f",
                                  static_cast<double>(axis_of(g_list[i].pos, k)));
      if (w > c.coord[k])
        c.coord[k] = w;
    }
  }
  c.at[0] = kColName;
  c.at[1] = c.at[0] + c.name + kGapText;
  c.at[2] = c.at[1] + c.coord[0] + kGapNum;
  c.at[3] = c.at[2] + c.coord[1] + kGapNum;
  c.at[4] = c.at[3] + c.coord[2] + kGapText;
  c.map = std::clamp(kLineMax - c.at[4], 1, static_cast<i32>(kMarkerMapMax));
  return c;
}

// The column headings (i -1) or marker i's row.
void MarkersFeature::format_line(i32 i, StringSink& out) const noexcept {
  if (i >= static_cast<i32>(g_list.size())) {
    out.cat("-");
    return;
  }
  const Columns c = columns();
  std::array<char, 80> buf{};
  const i32 n = std::clamp(c.at[4] + c.map, 0, static_cast<i32>(buf.size()));
  std::span<char> line(buf.data(), static_cast<usize>(n));
  for (char& ch : line)
    ch = ' ';
  std::array<std::array<char, 24>, 3> v{};
  std::string_view name;
  std::string_view map;
  if (i < 0) {
    name = "name";
    map = "map";
    for (usize k = 0; k < 3; ++k)
      v[k][0] = "xyz"[k];
  } else {
    const Marker& m = g_list[static_cast<usize>(i)];
    put_col(line, 0, 1, "x");
    put_col(line, kColShow, 3, m.hidden ? "[ ]" : "[*]");
    name = armed_ == i ? std::string_view{"delete?"} : m.name.view();
    map = map_text(m);
    for (usize k = 0; k < 3; ++k)
      (void)std::snprintf(v[k].data(), v[k].size(), "%.2f",
                          static_cast<double>(axis_of(m.pos, k)));
  }
  put_col(line, c.at[0], c.name, name);
  for (usize k = 0; k < 3; ++k)
    put_col(line, c.at[1 + k], c.coord[k], v[k].data());
  put_col(line, c.at[4], c.map, map);
  usize len = line.size();
  while (len > 0 && line[len - 1] == ' ')
    --len;
  out.append({buf.data(), len});
}

i32 MarkersFeature::selected_marker() const noexcept {
  const auto* p = app::menu_system().page(list_page_id_);
  if (!p || p->cursor < first_row_)
    return -1;
  const usize i = p->cursor - first_row_;
  return i < g_list.size() ? static_cast<i32>(i) : -1;
}

bool MarkersFeature::marker_cursor(i16& start, i16& len) const noexcept {
  const i32 i = selected_marker();
  if (i < 0)
    return false;
  const Columns c = columns();
  switch (part_) {
    case kRemove:
      start = 0;
      len = 1;
      return true;
    case kShow:
      start = kColShow;
      len = 3;
      return true;
    case kEdit:
      start = static_cast<i16>(c.at[1]);
      len = static_cast<i16>(c.at[3] + c.coord[2] - c.at[1]);
      return true;
    default: {
      const i32 n = armed_ == i ? 7 : static_cast<i32>(g_list[static_cast<usize>(i)].name.size());
      start = kColName;
      len = static_cast<i16>(std::clamp(n, 1, c.name));
      return true;
    }
  }
}

void MarkersFeature::set_part(int dir) noexcept {
  const i32 next = part_ + (dir < 0 ? -1 : 1);
  part_ = std::clamp(next, 0, kParts - 1);
  armed_ = -1;
  auto* p = app::menu_system().page(list_page_id_);
  if (!p)
    return;
  for (usize k = first_row_; k < first_row_ + g_list.size() && k < p->items.size(); ++k)
    p->items[k].hint = kPartHints[static_cast<usize>(part_)];
}

void MarkersFeature::press(usize i) noexcept {
  if (i >= g_list.size())
    return;
  if (part_ != kRemove)
    armed_ = -1;
  switch (part_) {
    case kRemove:
      if (armed_ != static_cast<i32>(i)) {
        armed_ = static_cast<i32>(i);
        return;
      }
      armed_ = -1;
      platform::log_printf("deleted marker %s", g_list[i].name.c_str());
      remove(i);
      break;
    case kShow:
      set_shown(i, g_list[i].hidden);
      platform::log_printf("marker %s %s", g_list[i].name.c_str(),
                           g_list[i].hidden ? "hidden" : "shown");
      break;
    case kEdit:
      open_edit(i);
      break;
    default:
      app::ui::open_text_input(
          "marker name", g_list[i].name.view(), kMarkerNameMax,
          app::core_settings().system_keyboard, [this, i]() noexcept {
            const auto txt = app::ui::osk().text();
            if (i >= g_list.size() || txt.empty())
              return;
            platform::log_printf("renamed marker %s to %.*s", g_list[i].name.c_str(),
                                 static_cast<int>(txt.size()), txt.data());
            rename(i, txt);
          });
      break;
  }
}

void MarkersFeature::rebuild_list_page() noexcept {
  built_version_ = version_;
  if (list_page_id_ == app::MenuBuilder::kNoPage)
    return;
  app::menu_system().rebuild_page(list_page_id_, [this](app::MenuBuilder& b) noexcept {
    b.heading("mark")
        .action("hookshot hook", [this]() noexcept { (void)mark(MarkSource::Hook); })
        .hint("L: mark the hook out now, or where it got to on the last shot")
        .action("free camera", [this]() noexcept { (void)mark(MarkSource::Freecam); })
        .hint("L: mark where the free camera is (debug > free camera)")
        .action("actor browser", [this]() noexcept { (void)mark(MarkSource::Browser); })
        .hint("L: mark the actor the browser's beam is on, or the spot it looks at")
        .end_group()
        .setting_toggle("show markers", show_markers)
        .hint("draw the markers ticked below; off: none of them (each keeps its own tick)")
        .setting_toggle("show beam", show_beams)
        .hint("a magenta beam up from each marker's ring, to find it from afar")
        .indent(2)
        .heading("markers");
    if (!g_list.empty()) {
      b.dynamic_value("", [this](StringSink& out) noexcept { format_line(-1, out); })
          .grid(true, kColName);
    }
    if (const auto* p = app::menu_system().page(list_page_id_))
      first_row_ = p->items.size();
    for (usize i = 0; i < g_list.size(); ++i) {
      b.dynamic_value(
           "", [this, i](StringSink& out) noexcept { format_line(static_cast<i32>(i), out); },
           true, [this, i]() noexcept { press(i); }, [this](int dir) noexcept { set_part(dir); })
          .activate_on_press()
          .cursor([](i16& start, i16& len) noexcept {
            return markers_feature().marker_cursor(start, len);
          })
          .grid(true, kColName)
          .hint(kPartHints[static_cast<usize>(part_)]);
    }
    if (g_list.empty())
      b.label("none yet");
    b.end_group()
        .action("read the markers file again", [this]() noexcept { (void)reload(); })
        .hint("L: sd:/sloperinaGZ/markers.txt, after editing it by hand (its lines: shown, x, y, "
              "z, map, name)")
        .back("return");
  });
}

// --- a marker's own page ------------------------------------------------------------------------

void MarkersFeature::open_edit(usize i) noexcept {
  if (i >= g_list.size())
    return;
  auto& ms = app::menu_system();
  auto* p = ms.page(edit_page_id_);
  if (!p)
    return;
  editing_ = i;
  g_edit_title.assign(g_list[i].name.view());
  p->title = g_edit_title.view();
  p->cursor = 0;
  ms.goto_page(edit_page_id_);
}

void MarkersFeature::move_axis(usize axis, int steps) noexcept {
  if (editing_ >= g_list.size())
    return;
  const f64 delta = static_cast<f64>(steps) * kStepVals[static_cast<usize>(step_)];
  const f32 value = static_cast<f32>(static_cast<f64>(axis_of(g_list[editing_].pos, axis)) + delta);
  set_axis(editing_, axis, value);
  platform::log_printf("markers: %s %c %+.2f to %.2f", g_list[editing_].name.c_str(), "xyz"[axis],
                       delta, static_cast<double>(value));
}

void MarkersFeature::build_edit_page() noexcept {
  auto& ms = app::menu_system();
  const auto id = ms.create_page("marker");
  if (!id)
    return;
  edit_page_id_ = *id;
  app::MenuBuilder b(ms, edit_page_id_);
  for (usize axis = 0; axis < 3; ++axis) {
    b.dynamic_value(
         kAxisLabels[axis],
         [this, axis](StringSink& out) noexcept {
           if (editing_ >= g_list.size()) {
             out.cat("-");
             return;
           }
           std::array<char, 24> v{};
           const int n = std::snprintf(v.data(), v.size(), "%.2f",
                                       static_cast<double>(axis_of(g_list[editing_].pos, axis)));
           if (n > 0)
             out.append({v.data(), static_cast<usize>(n)});
         },
         true, {}, [this, axis](int steps) noexcept { move_axis(axis, steps); })
        .hint(kAxisHints[axis]);
  }
  b.choice("step (m)", step_, kStepLabels)
      .hint("how far each press of x, y or z moves the marker")
      .action("go to",
              [this]() noexcept {
                if (goto_marker(editing_))
                  app::menu_system().set_open(false);
              })
      .hint("L: take Link to the marker, in this map (as load position moves him)")
      .dynamic_value("",
                     [this](StringSink& out) noexcept {
                       out.cat("marked in ");
                       out.append(editing_ < g_list.size() ? map_text(g_list[editing_])
                                                           : std::string_view{"?"});
                     })
      .footer_rows(1);
}

void MarkersFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("mark coordinates", [this](app::MenuBuilder& m) {
      list_page_id_ = m.page_id();
      rebuild_list_page();
    });
    if (auto* p = app::menu_system().page(d.page_id())) {
      for (auto& it : p->items) {
        if (it.label == "mark coordinates")
          it.hint = "magenta markers at the hookshot's hook, the free camera or the actor "
                    "browser, kept on the SD card";
      }
    }
  });
  build_edit_page();
}

bool MarkersFeature::remote_markers(std::string_view args, StringSink& out) noexcept {
  if (args == "count") {
    out.cat(static_cast<i64>(g_list.size()));
    return true;
  }
  if (args == "clear") {
    clear();
    out.cat("ok");
    return true;
  }
  if (args == "save") {
    out.cat(save_file(platform::sd_fs()) ? "ok" : "err");
    return true;
  }
  if (args == "load") {
    out.cat(load_file(platform::sd_fs()) ? "ok" : "err");
    return true;
  }
  out.cat("usage: markers <count|clear|save|load>");
  return true;
}

std::span<const app::FeatureVerb> MarkersFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("markers", &MarkersFeature::remote_markers)};
  return kVerbs;
}

}  // namespace gz::features
