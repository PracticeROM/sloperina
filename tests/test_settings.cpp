#include <cassert>
#include <cstdio>
#include <cstring>
#include <optional>
#include <string>

#include "app/binds.hpp"
#include "app/job_queue.hpp"
#include "app/lang.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "fakes/fake_fs.hpp"
#include "features/debug/flaglog.hpp"
#include "features/debug/placer.hpp"
#include "features/link/cheats.hpp"
#include "features/link/hsstore.hpp"
#include "features/link/levitate.hpp"
#include "features/saves/savebackup.hpp"
#include "features/scene/warp.hpp"
#include "features/views/airwall.hpp"
#include "features/views/enemyhp.hpp"
#include "features/views/hitview.hpp"
#include "features/views/interactview.hpp"
#include "features/views/markers.hpp"
#include "features/views/savepos.hpp"
#include "features/views/voidmap.hpp"
#include "features/views/watches.hpp"
#include "render/cpu_ui.hpp"
#include "render/nvn_types.hpp"

using namespace gz;
using namespace gz::app;

namespace {

// A settings.ini as a player's own file has it.
constexpr std::string_view kOldIni =
    "settings_version=2\ncheats=5119\nwatch_list=0:0:0,1:0:0,6:0:0,2:0:0,3:0:0,5:0:0,14:0:1,17:0:0\n"
    "watches_shown=1\nwatches_header=1\nwatch_position=2\nwatch_x=30\nwatch_y=600\nopacity=100\n"
    "arrival_cutscenes=0\nlevitate=1\nlevitate_speed=12\nlevitate_move_speed=12\n"
    "levitate_through_walls=1\nairwalls_shown=0\nairwalls_push=1\nairwalls_block=1\nairwalls_all=0\n"
    "savepos_shown=0\nsavepos_load=1\nenemy_health=0\nlanguage=en\nframe_advance=0\n"
    "frame_advance_in_pause=1\npause_display=1\nmenu_size=0\ninput_display=0\n"
    "input_display_background=1\ninput_display_parts=7\ninput_display_style=1\n"
    "input_display_size=0\ninput_display_position=2\ninput_display_x=30\ninput_display_y=800\n"
    "menu_style=0\nhide_in_game_menus=1\nhide_over_item_wheel=0\nsave_backups=0\n"
    "save_backup_location=0\nsave_backup_kinds=2\nflag_log=0\nflag_log_player_status=0\n"
    "flag_log_story=0\nhookshot_hook_shown=0\nvoids_shown=0\nvoids_ground=0\nvoids_deadly=1\n"
    "voids_ring=1\nvoids_shift=1\nvoids_xray=0\nvoids_areas=1\nvoids_bounds=1\n"
    "input_display_attach=0\narchive_folder=\nsystem_keyboard=1\nsave_backup_hard_numbered=1\n"
    "hide_world_over_item_wheel=1\nexplorer_take_link=1\nwatches_while_exploring=0\n"
    "input_display_while_exploring=0\nbind_menu=R + rs-down\nbind_return=R + d-left\nbind_back=B\n"
    "bind_menu_up=d-up\nbind_menu_down=d-down\nbind_menu_left=d-left\nbind_menu_right=d-right\n"
    "bind_select=L\nbind_advance=unbound\nbind_run=unbound\nbind_savepos=unbound\n"
    "bind_loadpos=unbound\nbind_levitate=L3\nbind_rise=X\nbind_sink=B\nbind_hover=R3\n"
    "bind_reload_map=unbound\nbind_end_cutscene=unbound\nbind_memfile_save=unbound\n"
    "bind_memfile_load=unbound\nbind_memfile_next=unbound\nbind_memfile_prev=unbound\n"
    "bind_watches=unbound\nbind_timer=unbound\nbind_reset_timer=unbound\nbind_reset_lag=unbound\n"
    "bind_reset_jump=unbound\nbind_title=unbound\nbind_freecam=R + rs-up\nbind_ragdoll=unbound\n"
    "remote_control=1\n";

void put(test::FakeFileSystem& fs, std::string_view path, std::string_view text) {
  assert(fs.write_file(path, {reinterpret_cast<const u8*>(text.data()), text.size()}).has_value());
}

// The value of `key=` in an ini text (the last line wins), or nullopt.
std::optional<std::string> value_of(std::string_view text, std::string_view key) {
  std::optional<std::string> found;
  usize i = 0;
  while (i < text.size()) {
    usize end = text.find('\n', i);
    if (end == std::string_view::npos)
      end = text.size();
    const std::string_view line = text.substr(i, end - i);
    if (line.size() > key.size() && line.starts_with(key) && line[key.size()] == '=')
      found = std::string(line.substr(key.size() + 1));
    i = end + 1;
  }
  return found;
}

bool binds_mean(std::string_view text, std::string_view key, Command cmd) {
  const auto v = value_of(text, key);
  return v && parse_bind(*v) == binds().bind(cmd);
}

void run_frames(test::FakeFileSystem& fs, int n, bool menu_open) {
  for (int i = 0; i < n; ++i)
    settings_frame(fs, menu_open);
}

void test_old_file() {
  auto& cs = core_settings();
  auto& w = features::watches_feature();
  test::FakeFileSystem fs;
  put(fs, kSettingsPath, kOldIni);
  // set away from the file's values first, so each value is seen to arrive
  cs.frame_advance = true;
  cs.frame_advance_in_pause = false;
  cs.remote_control = false;
  cs.menu_scale = 48;
  cs.menu_opacity = 30;
  features::levitate_feature().enabled = false;
  features::levitate_feature().speed = 4;
  features::airwall_feature().show_push = false;
  features::voidmap_feature().show_deadly = false;
  features::savebackup_feature().backup_kinds = 0;
  features::savebackup_feature().hard_numbered = false;
  features::placer_feature().take_link = false;
  features::markers_feature().show_beams = false;
  binds().set_bind(Command::Levitate, kBindNone);
  binds().set_bind(Command::Freecam, kBindNone);
  w.input_display_bg = false;
  w.input_display_lstick = false;
  w.input_display_style = 0;
  w.watches_y = 5;

  assert(load_settings(fs).has_value());
  for (usize i = 0; i < features::kCheatCount; ++i)
    assert(features::cheats_feature().enabled(static_cast<features::Cheat>(i)) ==
           (((5119u >> i) & 1u) != 0));
  using features::BuiltinWatch;
  for (const auto id : {BuiltinWatch::X, BuiltinWatch::Y, BuiltinWatch::YSpeed, BuiltinWatch::Z,
                        BuiltinWatch::Facing, BuiltinWatch::Speed, BuiltinWatch::JsHeight})
    assert(w.builtin_enabled(id));
  for (usize i = 0; i < w.count(); ++i)  // 14:0:1: listed, hidden
    if (w.entry(i)->id == static_cast<i16>(BuiltinWatch::Frame))
      assert(w.entry(i)->hidden);
  assert(w.builtin_enabled(BuiltinWatch::Frame));
  assert(!w.builtin_enabled(BuiltinWatch::Lag) && !w.builtin_enabled(BuiltinWatch::Map));
  assert(w.show_hud && cs.watch_box_header);
  assert(w.watches_corner == 2);  // bottom-left
  assert(w.watches_x == 30 && w.watches_y == 600);
  assert(cs.menu_opacity == 100 && cs.menu_scale == 0 && cs.lang_index == 0);
  assert(!features::warp_feature().arrival_cutscenes);
  const auto& lev = features::levitate_feature();
  assert(lev.enabled && lev.speed == 12 && lev.move_speed == 12 && lev.no_collision);
  const auto& aw = features::airwall_feature();
  assert(!aw.shown && aw.show_push && aw.show_block && !aw.show_all);
  assert(!features::savepos_feature().shown && features::savepos_feature().load);
  assert(!features::enemyhp_feature().shown);
  assert(!cs.frame_advance && cs.frame_advance_in_pause && cs.pause_display);
  assert(!w.input_display_show && w.input_display_bg);
  assert(w.input_display_lstick && w.input_display_rstick && w.input_display_buttons);
  assert(w.input_display_style == 1);  // a controller
  assert(w.input_display_size == 0);  // small
  assert(w.input_display_corner == 2);
  assert(w.input_display_x == 30 && w.input_display_y == 800);
  assert(cs.hide_in_game_menus && !cs.hide_over_item_wheel && cs.hide_world_over_item_wheel);
  const auto& sb = features::savebackup_feature();
  assert(!sb.auto_backup && !sb.backup_location && sb.backup_kinds == 2 && sb.hard_numbered);
  assert(sb.archive_folder().empty());
  const auto& fl = features::flaglog_feature();
  assert(!fl.enabled && !fl.log_player_status && !fl.log_story);
  assert(!features::hsstore_feature().show_overlay);
  const auto& vm = features::voidmap_feature();
  assert(!vm.shown && !vm.show_ground && vm.show_deadly && vm.show_ring && vm.show_shift && !vm.xray &&
         vm.show_areas && vm.show_bounds);
  assert(w.input_display_attach == 0);  // off
  assert(cs.system_keyboard && features::placer_feature().take_link);
  assert(!cs.watches_while_exploring && !cs.input_display_while_exploring);
  assert(cs.remote_control);
  // every bind whose key the file names, as the file says
  for (const CommandMeta& meta : kCommandMeta) {
    if (value_of(kOldIni, meta.key))
      assert(binds_mean(kOldIni, meta.key, meta.id));
  }
  assert(binds().bind(Command::Levitate) == *parse_bind("L3"));
  assert(binds().bind(Command::Freecam) == *parse_bind("R + rs-up"));
  assert(bind_length(binds().bind(Command::Ragdoll)) == 0);
  assert(bind_length(binds().bind(Command::FrameAdvance)) == 0);

  // Written back: every value the same, in the file's order, nothing else changed or saved early.
  run_frames(fs, 119, false);
  assert(fs.read_text(kSettingsPath) == kOldIni);
  features::warp_feature().arrival_cutscenes = true;
  run_frames(fs, 1, false);
  const std::string out = fs.read_text(kSettingsPath);
  assert(out.starts_with("settings_version=2\ncheats=5119\n"
                         "watch_list=0:0:0,1:0:0,6:0:0,2:0:0,3:0:0,5:0:0,14:0:1,17:0:0\n"
                         "watches_shown=1\nwatches_header=1\nwatch_position=2\nwatch_x=30\n"
                         "watch_y=600\nopacity=100\narrival_cutscenes=1\nlevitate=1\n"));
  usize lines = 0;
  for (usize i = 0; i < kOldIni.size();) {
    const usize end = kOldIni.find('\n', i);
    const std::string_view line = kOldIni.substr(i, end - i);
    i = end + 1;
    const std::string_view key = line.substr(0, line.find('='));
    if (key.starts_with("bind_") || key == "arrival_cutscenes")
      continue;
    assert(value_of(out, key) == std::string(line.substr(key.size() + 1)));
    ++lines;
  }
  assert(lines == 60);
  for (const CommandMeta& meta : kCommandMeta)
    assert(binds_mean(out, meta.key, meta.id));
  assert(out.find("bind_menu=R + rs-down\n") < out.find("bind_freecam=") &&
         out.find("markers_shown=1\n") < out.find("bind_menu="));
  // settings that aren't kept are not written; ones outside the file's order go last
  for (const auto key : {"hitboxes", "guard_vision", "interaction_ranges", "airwalls_xray",
                         "enemy_health_xray", "lank", "no_void_outs", "hs_force", "memfile_session"})
    assert(!value_of(out, key));
  assert(!value_of(out, "fa_buffer_input"));

  // A change with the menu open waits for it to close; a changed bind doesn't.
  features::warp_feature().arrival_cutscenes = false;
  run_frames(fs, 300, true);
  assert(value_of(fs.read_text(kSettingsPath), "arrival_cutscenes") == "1");
  binds().set_bind(Command::Ragdoll, *parse_bind("R3"));
  run_frames(fs, 120, true);
  assert(value_of(fs.read_text(kSettingsPath), "arrival_cutscenes") == "0");
  assert(value_of(fs.read_text(kSettingsPath), "bind_ragdoll") == "R3");
  binds().set_bind(Command::Ragdoll, kBindNone);
}

void test_old_values() {
  auto& cs = core_settings();
  auto& w = features::watches_feature();
  test::FakeFileSystem fs;
  // a file from before settings versions, with frame advance on R, values parsed as numbers up to the first non-digit
  put(fs, kSettingsPath,
      "frame_advance=1\r\nframe_advance_button=1\nlevitate_speed=20.5\nlevitate_move_speed=0\n"
      "opacity=55\nmenu_size=2\nlevitate=2\nbind_menu=\nbind_freecam=unbound\nbind_return=nonsense\n"
      "watches=131079\nwatch_label_1=height\nwatch_position=6\nwatch_x=500\nwatch_y=1001\n"
      "input_display_position=4\ninput_display_style=7\nsave_backup_kinds=3\nhitbox_styles=201\n"
      "hitbox_collectables=5\ninteraction_range_parts=10\n levitate_through_walls=0\n"
      "language=es\narchive_folder= Any% run/Forest \nunknown_key=1\n");
  binds().reset_defaults();
  auto& lev = features::levitate_feature();
  lev.move_speed = 6;
  lev.no_collision = true;
  w.input_display_corner = 1;  // top-right
  w.input_display_style = 1;
  features::savebackup_feature().backup_kinds = 1;
  assert(load_settings(fs).has_value());
  assert(!cs.frame_advance);  // version 0: frame advance off, once
  assert(binds().bind(Command::FrameAdvance) == *parse_bind("R"));
  assert(binds().bind(Command::FrameRun) == *parse_bind("R + L3"));
  assert(binds().bind(Command::MenuOpen) == kCommandMeta[0].default_bind);  // needed: its default
  assert(binds().bind(Command::MenuReturn) == kCommandMeta[1].default_bind);
  assert(binds().bind(Command::Freecam) == *parse_bind("R + rs-up"));       // version 2
  assert(lev.speed == 20 && lev.move_speed == 6 && lev.enabled);
  assert(lev.no_collision);  // " levitate_through_walls" isn't the key
  assert(cs.menu_opacity == 50 && cs.menu_scale == 40);
  assert(cs.lang_index == 0);  // no es.json
  using features::BuiltinWatch;
  assert(w.builtin_enabled(BuiltinWatch::X) && w.builtin_enabled(BuiltinWatch::Y) &&
         w.builtin_enabled(BuiltinWatch::Z) && w.builtin_enabled(BuiltinWatch::JsHeight));
  assert(!w.builtin_enabled(BuiltinWatch::Facing) && !w.builtin_enabled(BuiltinWatch::Speed));
  bool labelled = false;
  for (usize i = 0; i < w.count(); ++i)
    if (w.entry(i)->id == static_cast<i16>(BuiltinWatch::Y))
      labelled = w.entry(i)->label.view() == "height";
  assert(labelled);
  assert(w.watches_corner == 6);  // custom
  assert(w.watches_x == 30 && w.watches_y == 600);  // y out of range: neither taken
  assert(w.input_display_corner == 4);  // top-centre
  assert(w.input_display_style == 0);  // 7: out of range, a row
  assert(features::savebackup_feature().backup_kinds == 1);
  const auto& hv = features::hitview_feature();
  // 201 = 0b11'00'10'01: attack outline, bump fill, invincible off, hurt 3 -> fill
  assert(hv.style[features::kHitAttack] == features::kHitOutline);
  assert(hv.style[features::kHitBump] == features::kHitFill);
  assert(hv.style[features::kHitInvincible] == features::kHitOff);
  assert(hv.style[features::kHitHurt] == features::kHitFill);
  assert(hv.style[features::kHitPickup] == features::kHitFill);
  const auto& iv = features::interactview_feature();
  assert(!iv.parts[0] && iv.parts[1] && !iv.parts[2] && iv.parts[3]);
  assert(features::savebackup_feature().archive_folder() == " Any% run/Forest ");

  // Updated from version 0: written with the version at the first chance, the old keys gone.
  run_frames(fs, 120, false);
  const std::string out = fs.read_text(kSettingsPath);
  assert(value_of(out, "settings_version") == "2" && value_of(out, "frame_advance") == "0");
  assert(value_of(out, "bind_advance") == "R" && value_of(out, "bind_run") == "R + L3");
  assert(value_of(out, "watch_list") == "0:0:0,1:0:0,2:0:0,17:0:0");
  assert(value_of(out, "watch_label_1") == "height");
  assert(value_of(out, "watch_position") == "6" && value_of(out, "menu_size") == "2");
  assert(value_of(out, "language") == "en");
  assert(!value_of(out, "unknown_key") && !value_of(out, "frame_advance_button") &&
         !value_of(out, "watches"));

  // A language whose file is there is offered under its own name.
  put(fs, "ootgz:/sloperinaGZ/lang/es.json", "{\"language\": \"Espa\xC3\xB1ol\", \"strings\": {}}");
  put(fs, kSettingsPath, "settings_version=2\nlanguage=es\n");
  assert(load_settings(fs).has_value());
  assert(kLangCodes[static_cast<usize>(cs.lang_index)] == "es");
  assert(lang_names()[static_cast<usize>(cs.lang_index)] == "Espanol" && lang_names()[0] == "english");
  assert(lang_found(1) && !lang_found(2));
  cs.lang_index = 0;
  run_frames(fs, 120, false);
  assert(value_of(fs.read_text(kSettingsPath), "language") == "en");
}

}  // namespace

int main() {
  // 1. Settings round-trip via FakeFileSystem.
  test::FakeFileSystem fs;
  assert(load_settings(fs).has_value());  // none yet
  core_settings().menu_scale = 48;
  core_settings().frame_advance = true;
  binds().set_mask(Command::MenuOpen, btn::L | btn::R);

  assert(save_settings(fs).has_value());
  const auto saved = fs.read_text(kSettingsPath);
  assert(saved.find("menu_size=3\n") != std::string::npos);
  assert(saved.find("frame_advance=1\n") != std::string::npos);

  // Reset and reload.
  core_settings().menu_scale = 32;
  core_settings().frame_advance = false;
  binds().reset_defaults();
  assert(load_settings(fs).has_value());
  assert(core_settings().menu_scale == 48);
  assert(core_settings().frame_advance == true);
  assert(binds().mask(Command::MenuOpen) == (btn::L | btn::R));
  binds().reset_defaults();

  test_old_file();
  test_old_values();

  // 2. Declarative MenuBuilder + navigation + CPU rasterizer across NVN formats.
  auto& ms = menu_system();
  ms.reset();
  bool flag = false;
  i32 num = 2;
  MenuBuilder root(ms, ms.root_page());
  root.toggle("test toggle", flag).int_range("scale", num, 1, 3, 1);

  ms.set_open(true);
  const auto press = [&ms](Command c) {
    auto& bm = binds();
    bm.update(0);
    bm.fire(c);
    ms.handle_binds(bm, 0, 0);
    bm.cancel(c);
    bm.update(0);
  };
  press(Command::MenuSelect);  // toggle item 0
  assert(flag == true);
  press(Command::MenuDown);
  press(Command::MenuRight);
  assert(num == 3);

  render::TextPanel panel{};
  ms.render(panel, 2);
  assert(panel.visible && panel.cols > 0 && panel.rows > 0);

  std::vector<u8> pixels(1024 * 1024 * 8, 0);
  for (int fmt : {render::kNvnFmtRgba8, render::kNvnFmtRgba8Srgb, render::kNvnFmtRgb10A2, render::kNvnFmtRgba16F}) {
    auto sz = render::rasterize_panel(panel, fmt, pixels.data(), pixels.size());
    assert(sz.w > 0 && sz.h > 0);
  }
  // Unsupported format rejected cleanly.
  auto bad = render::rasterize_panel(panel, 999, pixels.data(), pixels.size());
  assert(bad.w == 0 && bad.h == 0);

  // 3. Keyed JobQueue deduplication, multi-step execution & cancellation.
  JobQueue jq;
  const JobKey k1 = make_job_key(1, 0x42);
  const JobKey k2 = make_job_key(1, 0x99);
  static int ran_arg = 0;
  ran_arg = 0;
  auto step_fn = [](JobState& st) noexcept -> JobStatus {
    ran_arg = static_cast<int>(st.args[0]);
    return st.step >= 1 ? JobStatus::Done : JobStatus::Continue;
  };
  assert(jq.submit(k1, step_fn, {10, 0, 0, 0}));
  assert(jq.submit(k1, step_fn, {20, 0, 0, 0}));  // replaces k1
  assert(jq.size() == 1 && jq.is_pending(k1));
  assert(jq.submit(k2, step_fn, {30, 0, 0, 0}));
  assert(jq.cancel(k2) && !jq.is_pending(k2));
  jq.tick();
  assert(ran_arg == 20 && jq.is_pending(k1));
  jq.tick();
  assert(jq.empty());
  // A job re-submitting its own key restarts from step 0 with the new args; one cancelling
  // itself is gone, and neither disturbs the job queued behind it.
  static JobQueue* self_jq = nullptr;
  self_jq = &jq;
  auto resubmit_fn = [](JobState& st) noexcept -> JobStatus {
    ran_arg = static_cast<int>(st.args[0]);
    if (st.args[0] == 1)
      (void)self_jq->submit(make_job_key(1, 0x42), +[](JobState& s) noexcept -> JobStatus {
        ran_arg = static_cast<int>(s.args[0] + s.step);
        return s.step >= 1 ? JobStatus::Done : JobStatus::Continue;
      }, {100, 0, 0, 0});
    else
      (void)self_jq->cancel(make_job_key(1, 0x99));
    return JobStatus::Done;
  };
  assert(jq.submit(k1, resubmit_fn, {1, 0, 0, 0}));
  assert(jq.submit(k2, resubmit_fn, {2, 0, 0, 0}));
  jq.tick();  // k1 replaced itself: not erased by its own Done
  assert(ran_arg == 1 && jq.is_pending(k1) && jq.is_pending(k2));
  jq.tick();
  assert(ran_arg == 100 && jq.is_pending(k1));
  jq.tick();
  assert(ran_arg == 101 && !jq.is_pending(k1) && jq.is_pending(k2));
  jq.tick();  // k2 cancels itself: the queue is left empty rather than erasing another job
  assert(ran_arg == 2 && jq.empty());

  // 4. LangTable JSON loading, Latin-1 folding & format-specifier safety.
  static LangTable lt;  // 48 KiB slot table: keep it off the stack, as the real one is in .bss
  char flat[] = R"({"hello":"caf\u00e9","fmt %d":"val %d","bad %d":"val %s","wide %s":"w %ls",)"
                R"("wide %c":"w %lc","pos %s %d":"%1$s %2$d","long %ld":"l %ld"})";
  assert(lt.load_json(flat));
  assert(lt.translate("hello") == "cafe");
  assert(lt.translate_fmt("fmt %d") == "val %d");
  assert(lt.translate_fmt("bad %d") == "bad %d");  // rejected unsafe format mismatch
  // a wide string or character, or numbered arguments: rejected though the letters match
  assert(lt.translate_fmt("wide %s") == "wide %s" && lt.translate_fmt("wide %c") == "wide %c");
  assert(lt.translate_fmt("pos %s %d") == "pos %s %d");
  assert(lt.translate_fmt("long %ld") == "l %ld");
  assert(!format_specs_compatible("%ls", "%ls") && format_specs_compatible("%5.2f%%", "%5.2f%%"));
  // lang/template.json layout: nested "strings" object, untranslated "" entries, UTF-8 & escapes.
  char nested[] =
      "{\n  \"language\": \"fran\xC3\xA7\x61is\",\n  \"strings\": {\n"
      "    \"untranslated\": \"\",\n"
      "    \"tab\": \"a\\tb\\rc\",\n"
      "    \"euro\": \"\xE2\x82\xAC" "5\",\n"
      "    \"quote\": \"say \\\"hi\\\"\"\n  }\n}\n";
  assert(lt.load_json(nested));
  assert(lt.language_name() == "francais");
  assert(lt.count() == 3);
  assert(lt.translate("untranslated") == "untranslated");
  assert(lt.translate("tab") == "a brc");  // a \r escape is kept as r
  assert(lt.translate("euro") == "?5");
  assert(lt.translate("quote") == "say \"hi\"");
  assert(lt.translate("missing") == "missing");

  // 5. Legacy settings.ini migration from sd:/ootgz/settings.ini: read, then saved in the new folder.
  test::FakeFileSystem fs2;
  put(fs2, kLegacySettingsPath, "settings_version=2\nmenu_size=3\n");
  core_settings().menu_scale = 32;
  assert(load_settings(fs2).has_value());
  assert(core_settings().menu_scale == 48);
  run_frames(fs2, 120, false);
  assert(value_of(fs2.read_text(kSettingsPath), "menu_size") == "3");

  // 6. BindManager::expand & OskState cursor insert/erase.
  FixedString<64> expanded;
  auto exp_sink = expanded.sink();
  binds().reset_defaults();
  binds().expand("press {bind_menu} to open", exp_sink);
  assert(expanded.view().find("press ") == 0 && expanded.view().find('{') == std::string_view::npos);

  ui::OskState osk;
  osk.open("name", "ab", 16);
  assert(osk.cursor() == 2);
  const auto osk_press = [&osk](Command c) {
    auto& bm = binds();
    bm.update(0);
    bm.fire(c);
    (void)osk.update_binds(bm);
    bm.cancel(c);
    bm.update(0);
  };
  osk_press(Command::MenuLeft);  // on the text line: cursor -> 1
  assert(osk.cursor() == 1);
  for (int i = 0; i < 5; ++i)  // down to the commands
    osk_press(Command::MenuDown);
  osk_press(Command::MenuRight);
  osk_press(Command::MenuRight);  // "back"
  osk_press(Command::MenuSelect);  // erase 'a' -> "b", cursor -> 0
  assert(osk.text() == "b" && osk.cursor() == 0);
  // gz's keyboard is a page of the menu: it goes away with the menu and comes back with it
  {
    auto& k = ui::osk();
    auto& m = menu_system();
    m.set_open(true);
    k.open("name", "x", 8, {});
    m.set_open(false);
    assert(!k.active());
    m.set_open(true);
    assert(k.active() && k.text() == "x");
    m.goto_page(m.root_page());  // somewhere else: it's gone
    assert(!k.active());
    m.set_open(false);
  }

  std::printf("test_settings: all checks passed\n");
  return 0;
}
