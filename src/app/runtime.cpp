#include <algorithm>
#include <array>
#include <span>

#include "app/runtime.hpp"

#include "app/binds.hpp"
#include "app/feature.hpp"
#include "app/job_queue.hpp"
#include "app/lang.hpp"
#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "build_info.hpp"
#include "game/builds.hpp"
#include "game/camera.hpp"
#include "game/env.hpp"
#include "game/game_patch.hpp"
#include "game/gamedata.hpp"
#include "game/nav_state.hpp"
#include "game/pause_mgr.hpp"
#include "game/patch_abi.hpp"
#include "platform/fs.hpp"
#include "platform/input.hpp"
#include "platform/log.hpp"
#include "platform/memory.hpp"
#include "platform/nn_sdk.hpp"
#include "platform/svc.hpp"
#include "render/cpu_ui.hpp"
#include "render/game_font.hpp"
#include "render/game_image.hpp"
#include "render/nvn_hook.hpp"
#include "render/overlay3d.hpp"
#include "render/scene_depth.hpp"
#include "render/ui_shader.hpp"

namespace gz::app {

constinit RuntimeState g_runtime{};

namespace {

constexpr u32 kMod0Magic = 0x30444F4Du;
constexpr u32 kA64BOpcode = 0x14000000u;
constexpr u32 kA64BImm26Mask = 0x3FFFFFFu;

u32 encode_branch(uptr from, uptr to) noexcept {
  return kA64BOpcode | (static_cast<u32>((static_cast<isize>(to - from)) >> 2) & kA64BImm26Mask);
}

const game::BuildOffsets* detect_build(uptr nnmain_addr) noexcept {
  auto& mem = platform::safe_mem();
  for (const auto& build : game::kBuilds) {
    const uptr base = nnmain_addr - build.nnmain;
    auto mod0 = mem.read<u32>(base + 4u);
    if (!mod0.has_value() || *mod0 != build.mod0)
      continue;
    auto magic = mem.read<u32>(base + *mod0);
    if (magic.has_value() && *magic == kMod0Magic)
      return &build;
  }
  return nullptr;
}

const char* verify_patch(uptr main_base, const game::BuildOffsets& build) noexcept {
  auto& mem = platform::safe_mem();
  const uptr cave = main_base + build.cave_start;
  if (!mem.is_mapped(cave, 16, platform::MemPerm::Read))
    return "patch marker is not mapped";

  const auto* cave_bytes = reinterpret_cast<const u8*>(cave);
  for (usize i = 0; i < 8; ++i) {
    if (cave_bytes[i] != static_cast<u8>(game::kPatchMarker[i]))
      return "no ootgz patch in main: install the .ips next to subsdk9";
  }

  auto patch_ver = mem.read<u32>(cave + 8u);
  auto game_rev = mem.read<u32>(cave + 12u);
  if (!patch_ver.has_value() || *patch_ver != game::kPatchVersion || !game_rev.has_value() ||
      *game_rev != build.revision) {
    return "patch version or game revision mismatch: install the matching .ips";
  }

  const uptr site_addr = main_base + build.frame_site;
  const uptr stub_addr = main_base + build.cave_start + game::kStubOffset;
  auto site_insn = mem.read<u32>(site_addr);
  if (!site_insn.has_value() || *site_insn != encode_branch(site_addr, stub_addr))
    return "frame site not patched";

  const uptr slot = main_base + build.hook_slot;
  auto slot_val = mem.read<uptr>(slot);
  if (!mem.is_mapped(slot, sizeof(uptr), platform::MemPerm::ReadWrite) ||
      !slot_val.has_value() || *slot_val != 0) {
    return "hook slot in main's bss is unavailable";
  }
  return nullptr;
}

void log_hook(const char* err, const char* what) noexcept {
  platform::log_printf("%s %s", what, err ? "failed" : "installed");
  if (err)
    platform::log_raw(err);
}

void reset_binds() noexcept {
  binds().reset_defaults();
  core_settings().dirty = true;
  platform::log_raw("binds reset to defaults");
}

void reload_language() noexcept {
  render::set_notice_translator({
      .text = [](std::string_view en) noexcept { return lang_table().translate(en); },
      .fmt = [](std::string_view en) noexcept { return lang_table().translate_fmt(en); },
  });
  const i32 idx = core_settings().lang_index;
  const std::string_view code =
      (idx >= 0 && static_cast<usize>(idx) < kLangCodes.size()) ? kLangCodes[idx] : "en";
  if (!lang_table().load_from_fs(platform::sd_fs(), code))
    platform::log_printf("language %.*s: no lang file, using english", static_cast<int>(code.size()),
                         code.data());
}

constinit FixedString<64> g_about_heading{};
constinit FixedString<64> g_about_date{};

constexpr std::array<std::string_view, 4> kSizeOptions = {
    "auto", "small (2x)", "medium (2.5x)", "large (3x)",
};
constexpr std::array<i32, 4> kSizeValues = {0, 32, 40, 48};

constexpr std::array<std::string_view, 11> kOpacityOptions = {
    "0%", "10%", "20%", "30%", "40%", "50%", "60%", "70%", "80%", "90%", "100%",
};

// A top menu category and the submenus registered under it before the features add theirs.
struct RootCategory {
  std::string_view name;
  std::span<const std::string_view> pages;
};

constexpr std::array<std::string_view, 6> kLinkPages = {
    "status", "scene interaction", "position", "actions", "equips", "lank / lonk mode (beta)",
};
constexpr std::array<std::string_view, 2> kSavePages = {"save management", "memfiles"};
constexpr std::array<std::string_view, 5> kSettingsPages = {
    "menu settings", "input display", "levitate", "frame advance", "rebind commands",
};

// The root categories in display order.
constexpr std::array<RootCategory, 10> kRootCategories = {{
    {"link", kLinkPages},
    {"warps", {}},
    {"scene", {}},
    {"cheats", {}},
    {"inventory", {}},
    {"watches", {}},
    {"save / memfile management", kSavePages},
    {"debug", {}},
    {"settings", kSettingsPages},
    {"about", {}},
}};

void register_root_categories(MenuBuilder& root) noexcept {
  constexpr auto noop = [](MenuBuilder&) noexcept {};
  for (const RootCategory& c : kRootCategories) {
    root.submenu(c.name, [&c, noop](MenuBuilder& cat) noexcept {
      for (const std::string_view page : c.pages)
        cat.submenu(page, noop);
    });
  }
}

void build_menu_settings(MenuBuilder& ms_sub) noexcept {
  auto& cs = core_settings();
  ms_sub.setting_choice("language", cs.lang_index, kLangCodes, reload_language)
      .hint("files in sd:/sloperinaGZ/lang (see lang/template.json)")
      .choice(
          "size",
          []() noexcept -> i32 {
            const i32 sc = core_settings().menu_scale;
            return (sc == 32 || sc == 2) ? 1 : sc == 40 ? 2 : (sc == 48 || sc == 3) ? 3 : 0;
          },
          [](i32 i) noexcept { core_settings().menu_scale = kSizeValues[static_cast<usize>(i)]; },
          kSizeOptions, []() noexcept { core_settings().dirty = true; })
      .hint("text size of the menu, watches and log (auto: for the screen)")
      .choice(
          "background opacity",
          []() noexcept { return std::clamp(core_settings().menu_opacity / 10, 0, 10); },
          [](i32 i) noexcept { core_settings().menu_opacity = i * 10; }, kOpacityOptions,
          []() noexcept { core_settings().dirty = true; })
      .hint("the backdrop's opacity")
      .setting_toggle("hide in game menus", cs.hide_in_game_menus)
      .hint("no watches, input display or log over the game's pause screen and map")
      .setting_toggle("hide over item wheel", cs.hide_over_item_wheel)
      .hint("no watches, input display or log while the game's item wheel is up")
      .setting_toggle("hide world overlays over item wheel", cs.hide_world_over_item_wheel)
      .hint("air walls, void out, save positions and hook fade out while the item wheel is up (off: they stay as they were when it opened)")
      .setting_toggle("watches while exploring", cs.watches_while_exploring)
      .hint("keep the watches on screen in the explorer, browsing actors, placing and the free camera")
      .setting_toggle("input display while exploring", cs.input_display_while_exploring)
      .hint("keep the input display on screen in the explorer, browsing actors, placing and the free camera")
      .setting_toggle("switch keyboard", cs.system_keyboard)
      .hint("name things with the Switch's own keyboard (stick, L/R cursor, B delete, + done; the game waits meanwhile); off: sloperinaGZ's")
      .setting_toggle("watch box header", cs.watch_box_header)
      .hint("a small \"watches\" header over the watches box, underlined");
}

void build_frame_advance_settings(MenuBuilder& fa) noexcept {
  auto& cs = core_settings();
  fa.heading("frame advance options")
      .setting_toggle("enabled", cs.frame_advance)
      .hint("in game, tap {bind_advance}: pause; tap: a frame; hold: frames; {bind_run}: run (settings > rebind commands)")
      .setting_toggle("in pause screen", cs.frame_advance_in_pause)
      .hint("lets {bind_advance} start frame advance in the game's pause screen (off: the game gets it)")
      .setting_toggle("buffer input", cs.fa_buffer_input)
      .hint("buttons pressed while paused reach the game on the next frame")
      .setting_toggle("pause icon", cs.pause_display)
      .hint("gz's pause display at the top left while paused")
      .end_group();
}

void build_rebind_commands(MenuBuilder& rb) noexcept {
  for (usize g = 0; g < kCommandGroupCount; ++g) {
    rb.heading(kCommandGroupNames[g]);
    for (const CommandMeta& meta : kCommandMeta) {
      if (std::to_underlying(meta.group) == g)
        rb.bind_item(meta.id);
    }
  }
  rb.end_group()
      .action("restore defaults", reset_binds)
      .hint("L: every command back to its default (gz's buttons)");
}

void build_settings(MenuBuilder& sub) noexcept {
  auto& cs = core_settings();
  sub.submenu("menu settings", build_menu_settings)
      .submenu("frame advance", build_frame_advance_settings)
      .submenu("rebind commands", build_rebind_commands);
  sub.setting_toggle("remote control", cs.remote_control)
      .hint("run the scripts a tool writes to sloperinaGZ/remote/cmd.txt on the SD card (tools/remote.py)");
}

void build_about(MenuBuilder& about) noexcept {
  about.heading(g_about_heading.view())
      .label(g_about_date.view())
      .indent(0)
      .end_group()
      .blank()
      .label("practicerom.com/oothd")
      .blank();
}

void build_menu_tree() noexcept {
  g_about_heading.assign("sloperinaGZ - ");
  g_about_heading.cat(kBuildVersion);
  g_about_date.assign("Build Date: ");
  g_about_date.cat(kBuildWhen);

  auto& ms = menu_system();
  ms.reset();
  MenuBuilder root(ms, ms.root_page());
  register_root_categories(root);
  for_each_feature([&](Feature& f) { f.on_menu(root); });
  root.submenu("settings", build_settings).submenu("about", build_about);
  root.back("close");
  ms.finalize_pages();
}

void first_frame() noexcept {
  platform::log_printf("running C++23 MVP (%s) on game %.*s (patch v%u, main 0x%llx)",
                       kBuildVersion, static_cast<int>(g_runtime.build->version.size()),
                       g_runtime.build->version.data(), game::kPatchVersion,
                       static_cast<unsigned long long>(g_runtime.main_base));

  (void)load_settings(platform::sd_fs());
  reload_language();
  (void)render::ui_shader_load();
  (void)render::game_font_load();
  for_each_feature([](Feature& f) { f.on_init(); });
  build_menu_tree();
}

// Menu-group binds work only while the menu (or the on-screen keyboard) has the input, all others
// only while it doesn't; frame advance additionally needs its setting.
void sync_bind_enables(BindManager& bm, bool menu_open) noexcept {
  for (const CommandMeta& meta : kCommandMeta) {
    const bool is_menu_cmd = meta.group == CommandGroup::Menu;
    bm.set_enabled(meta.id, is_menu_cmd ? menu_open : !menu_open);
  }
  bm.set_enabled(Command::MenuOpen, true);
  const bool fa = core_settings().frame_advance && !menu_open;
  bm.set_enabled(Command::FrameAdvance, fa);
  bm.set_enabled(Command::FrameRun, fa);
}

bool menu_has_input(MenuSystem& ms) noexcept { return ms.is_open() || ui::osk().active(); }

// --- Frame advance ---------------------------------------------------------------------------
//
// A tap of FrameAdvance (menu closed) holds the game thread in this hook; each further tap lets
// exactly one frame through, FrameRun lets the game run again. While held, the menu, remote
// scripts and on_pause_tick() keep running. Unless "in pause screen" is set, the game's own pause
// screen keeps the button and FA can't start. With "buffer input", buttons pressed and stick
// directions held while paused are forced into the frame let through. A camera
// tool (Feature::wants_world_freeze) needs frames drawn, so while one is active the game runs with
// its world stopped by the PauseMgr instead of being held.

struct FrameAdvanceState {
  bool paused = false;
  bool by_remote = false;  // held by a script's pause or step, frame advance's setting aside
  bool tool_frozen = false;
  u32 buffered_buttons = 0;
  platform::StickOverride buffered_sticks{};
};

constinit FrameAdvanceState g_fa{};

constexpr i32 kFaStickDeadzone = 6000;
constexpr u32 kFaButtonBits = 0xFFFFu;  // the buttons, not the stick-direction bits above them

bool camera_tool_active() noexcept {
  return any_feature([](const Feature& f) { return f.wants_world_freeze(); });
}

void fa_buffer_input(const platform::NpadInput& inp, const BindManager& bm) noexcept {
  const u32 held = inp.held();
  u32 for_game = held & ~bm.mask(Command::FrameAdvance) & kFaButtonBits;
  if (bm.held(Command::FrameRun, held))
    for_game &= ~bm.mask(Command::FrameRun);
  g_fa.buffered_buttons |= for_game;

  auto deflected = [](i32 x, i32 y) noexcept {
    return x > kFaStickDeadzone || x < -kFaStickDeadzone || y > kFaStickDeadzone ||
           y < -kFaStickDeadzone;
  };
  const auto st = inp.sticks();
  auto& buf = g_fa.buffered_sticks;
  if (deflected(st.lx, st.ly)) {
    buf.left = true;
    buf.values.lx = st.lx;
    buf.values.ly = st.ly;
  }
  if (deflected(st.rx, st.ry)) {
    buf.right = true;
    buf.values.rx = st.rx;
    buf.values.ry = st.ry;
  }
}

void fa_release_buffered_input(platform::InputArbitrator& arb) noexcept {
  arb.force_buttons = g_fa.buffered_buttons;
  arb.force_sticks = g_fa.buffered_sticks;
  arb.force_active = g_fa.buffered_buttons != 0 || g_fa.buffered_sticks.left ||
                     g_fa.buffered_sticks.right;
}

bool game_paused() noexcept {
  const auto gd = game::active_gamedata();
  return gd.has_value() && gd->game_paused();
}

// Decides whether frame advance pauses / runs this frame, and stops or restarts the world for a
// camera tool. Returns true if the game thread should be held.
bool fa_update(const BindManager& bm, bool menu_open) noexcept {
  const auto& cs = core_settings();
  auto& remote = remote_controller();
  // A script's run lets the world go when a camera tool has it stopped.
  if (g_fa.paused && remote.take_run())
    g_fa.paused = false;
  // A script's pause: this frame goes through, the game is held from the next.
  if (remote.take_pause() && !g_fa.paused) {
    g_fa.paused = true;
    g_fa.by_remote = true;
    return false;
  }
  if (!g_fa.paused)
    g_fa.by_remote = false;
  if (!cs.frame_advance && !g_fa.by_remote) {
    g_fa.paused = false;
  } else if (!menu_open && cs.frame_advance) {
    if (bm.triggered(Command::FrameRun))
      g_fa.paused = false;
    else if (bm.triggered(Command::FrameAdvance) && (g_fa.paused || cs.frame_advance_in_pause ||
                                                     !game_paused()))
      g_fa.paused = true;
  }

  const bool tool_wanted = g_fa.paused && camera_tool_active();
  if (tool_wanted && !g_fa.tool_frozen && game::pause_freeze(true)) {
    g_fa.tool_frozen = true;
    platform::log_raw("frame advance: camera tool, world stopped");
  } else if (!tool_wanted && g_fa.tool_frozen) {
    (void)game::pause_freeze(false);
    g_fa.tool_frozen = false;
  }
  if (g_fa.tool_frozen)
    remote.paused_by_tool();
  render::nvn_freeze(g_fa.paused);  // paused: the picture of each frame let through is kept
  return g_fa.paused && !g_fa.tool_frozen;
}

void fa_hold_game(platform::NpadInput& inp, BindManager& bm, MenuSystem& ms) noexcept {
  auto& arb = inp.arbitrator();
  // The frame let through has played: its buffered input is done with.
  arb.clear_force();
  g_fa.buffered_buttons = 0;
  g_fa.buffered_sticks = {};
  auto& remote = remote_controller();
  if (remote.take_step())  // a script's step of several frames: the next goes straight through
    return;

  while (g_fa.paused && (core_settings().frame_advance || g_fa.by_remote)) {
    platform::svc::sleep_ns(8'000'000);
    platform::safe_mem().begin_frame();
    inp.update();
    sync_bind_enables(bm, ms.is_open());
    bm.update(inp.held());
    // A script's lines run while the game is held too: its step lets a frame through, with its own
    // input; its run, or remote control turned off while it holds the game, lets the game go on.
    remote.tick(platform::sd_fs(), arb, true);
    if (remote.take_run() ||
        (g_fa.by_remote && !core_settings().frame_advance && !core_settings().remote_control)) {
      g_fa.paused = false;
      break;
    }
    if (remote.take_step())
      break;
    if (!bm.is_recording() && bm.triggered(Command::MenuOpen))
      ms.toggle_open();
    inp.set_block_game(true);
    if (ms.is_open()) {
      ms.handle_binds(bm, inp.held(), inp.pressed());
    } else {
      if (bm.triggered(Command::FrameRun)) {
        g_fa.paused = false;
        break;
      }
      if (bm.triggered(Command::FrameAdvance)) {
        if (core_settings().fa_buffer_input)
          fa_release_buffered_input(arb);
        break;
      }
      if (core_settings().fa_buffer_input)
        fa_buffer_input(inp, bm);
    }
    // A camera tool switched on from the menu: let the game draw with its world stopped.
    if (camera_tool_active() && game::pause_freeze(true)) {
      g_fa.tool_frozen = true;
      break;
    }
    for_each_feature([](Feature& f) { f.on_pause_tick(); });
    auto& ui_buf = render::cpu_ui_channel().write_buf_carry();
    ui_buf.pause_icon.visible = core_settings().pause_display;
    ui_buf.pause_icon.stepping = false;
    ms.render(ui_buf.menu, core_settings().menu_scale);
    render::tick_notices(ui_buf.log_notices);
    render::cpu_ui_channel().publish();
    (void)render::nvn_present_held();  // the game presents nothing while held
  }
  render::nvn_freeze(g_fa.paused);
}

void publish_ui_frame(MenuSystem& ms, const BindManager& bm) noexcept {
  const auto& cs = core_settings();
  const bool wheel_open = game::wheel_phase() > 0;
  const bool game_menu_up = [&]() noexcept {
    if (auto gd = game::active_gamedata(); gd.has_value())
      return gd->game_menu_screen();
    return false;
  }();
  const bool hide_hud = (cs.hide_in_game_menus && game_menu_up) ||
                        (cs.hide_over_item_wheel && wheel_open);

  auto& ui_buf = render::cpu_ui_channel().write_buf();
  ui_buf.opacity = static_cast<f32>(cs.menu_opacity) / 100.0f;
  ui_buf.scale_units = cs.menu_scale;
  ui_buf.pause_icon.visible = g_fa.paused && cs.pause_display;
  ui_buf.pause_icon.stepping = false;
  ui_buf.watches.visible = false;
  ui_buf.watches.show_header = cs.watch_box_header;
  ui_buf.watches.count = 0;
  ui_buf.input_display.visible = false;
  ui_buf.guide.visible = false;
  ui_buf.splash.visible = false;
  if (ui::osk().active())
    ui::osk().render(ui_buf.menu);
  else
    ms.render(ui_buf.menu, cs.menu_scale);
  ui_buf.notice.clear();
  if (!hide_hud)
    for_each_feature([&](Feature& f) { f.on_ui_frame(ui_buf); });
  // Camera tools (free camera, placer) hide HUD panels unless asked otherwise; the menu always
  // shows them so they can be moved.
  if (!ms.is_open() && camera_tool_active()) {
    if (!cs.watches_while_exploring)
      ui_buf.watches.visible = false;
    if (!cs.input_display_while_exploring)
      ui_buf.input_display.visible = false;
  }
  render::tick_notices(ui_buf.log_notices);
  // Master startup splash: bottom-right, no background, 8s duration with 30-frame fade-out.
  constexpr u64 kSplashFrames = 8u * 60u;
  constexpr u64 kSplashFade = 30u;
  if (!ms.is_open() && !render::has_active_notices() && g_runtime.frames_run <= kSplashFrames) {
    ui_buf.splash.visible = true;
    const u64 rem = kSplashFrames - g_runtime.frames_run;
    ui_buf.splash.alpha =
        (rem < kSplashFade) ? (static_cast<f32>(rem) / static_cast<f32>(kSplashFade)) : 1.0f;
    FixedString<96> prompt(format_bind(bm.bind(Command::MenuOpen)).view());
    prompt.cat(": open the menu");
    copy_to_array(ui_buf.splash.title, g_about_heading.view());
    copy_to_array(ui_buf.splash.date, g_about_date.view());
    copy_to_array(ui_buf.splash.url, "practicerom.com/oothd");
    copy_to_array(ui_buf.splash.prompt, prompt.view());
  }
  render::cpu_ui_channel().publish();
}

// The game's pause screen or map is up, or its item wheel with "hide world overlays over item
// wheel".
bool world_overlays_hidden() noexcept {
  const auto gd = game::active_gamedata();
  if (!gd.has_value() || !gd->game_paused())
    return false;
  return gd->game_menu_screen() || core_settings().hide_world_over_item_wheel;
}

// While the game is paused the last overlay frame stays, with the scene depth it was drawn with.
// It fades out over kOverlayFadeFrames where the overlays are hidden and fades in again after; the
// hitboxes fade out while paused.
constexpr f32 kOverlayFadeFrames = 20.0f;
constinit f32 g_ov_fade = 1.0f;
constinit f32 g_ov_hit_fade = 1.0f;
constinit bool g_ov_started = false;
constinit bool g_ov_was_paused = false;
constinit bool g_ov_cleared = false;  // an empty overlay frame is published while paused

f32 fade_toward(f32 v, bool up) noexcept {
  constexpr f32 kStep = 1.0f / kOverlayFadeFrames;
  return up ? (v + kStep < 1.0f ? v + kStep : 1.0f) : (v > kStep ? v - kStep : 0.0f);
}

void publish_overlay3d() noexcept {
  auto& ch = render::overlay3d_channel();
  bool is_pause = false;
  i32 pause_requests = 0;
  const auto gd = game::active_gamedata();
  const bool paused = gd.has_value() && gd->game_paused(&is_pause, &pause_requests);
  if (paused != g_ov_was_paused) {
    if (paused) {
      constexpr u32 kMenuScreen = 0x578D41E1u;
      const auto screen = gd->get_enum(kMenuScreen);
      platform::log_printf(
          "overlays: game paused (IsPause %d, GamePauseRequestCount %d, menu screen %s%#x): %s",
          is_pause ? 1 : 0, pause_requests, screen.has_value() ? "" : "unread ",
          static_cast<unsigned>(screen.value_or(0)), world_overlays_hidden() ? "hidden" : "still shown");
    }
    else
      platform::log_raw("overlays: game unpaused");
    g_ov_was_paused = paused;
  }

  if (paused && g_ov_started) {
    g_ov_fade = fade_toward(g_ov_fade, !world_overlays_hidden());
    g_ov_hit_fade = fade_toward(g_ov_hit_fade, false);
    render::scene_depth_set_keep_last(g_ov_fade > 0.0f);
    if (g_ov_fade <= 0.0f) {
      if (g_ov_cleared)
        return;
      ch.write_buf().clear();
      g_ov_cleared = true;
      ch.publish();
      return;
    }
    auto& kept = ch.write_buf_carry();
    kept.fade = g_ov_fade;
    kept.hit_fade = g_ov_hit_fade;
    ch.publish();
    return;
  }

  render::scene_depth_set_keep_last(false);
  g_ov_cleared = false;
  g_ov_fade = g_ov_started ? fade_toward(g_ov_fade, true) : 1.0f;
  g_ov_hit_fade = g_ov_started ? fade_toward(g_ov_hit_fade, true) : 1.0f;
  g_ov_started = true;

  auto& ov_list = ch.write_buf();
  ov_list.clear();
  ov_list.fade = g_ov_fade;
  ov_list.hit_fade = g_ov_hit_fade;
  render::Overlay3D ov(ov_list);
  if (auto vp = game::camera_view_proj(); vp.has_value())
    ov.set_camera(*vp);
  for_each_feature([&](Feature& f) {
    ov.set_hit(false);
    f.on_overlay(ov);
  });
  ch.publish();
}

void on_frame() noexcept {
  if (!g_runtime.started) {
    g_runtime.started = true;
    first_frame();
  }
  ++g_runtime.frames_run;

  platform::safe_mem().begin_frame();
  auto& inp = platform::npad_input();
  inp.update();
  auto& arb = inp.arbitrator();
  if (!g_fa.paused)
    arb.clear_force();

  auto& ms = menu_system();
  auto& bm = binds();
  sync_bind_enables(bm, menu_has_input(ms));
  bm.update(inp.held());
  // A script's lines, as if pressed or chosen now: before the menu and the features see the frame.
  remote_controller().tick(platform::sd_fs(), arb);

  bool menu_toggled_this_frame = false;
  if (!bm.is_recording() && bm.triggered(Command::MenuOpen)) {
    ms.toggle_open();
    menu_toggled_this_frame = true;
  }

  arb.block_game = menu_has_input(ms);
  arb.hide_from_game = 0;
  // A one-button frame advance bind is never seen by the game while frame advance is on.
  if (core_settings().frame_advance && bind_length(bm.bind(Command::FrameAdvance)) == 1)
    arb.hide_from_game |= bm.mask(Command::FrameAdvance);
  for_each_feature([&](Feature& f) { f.on_input(arb); });

  if (ui::osk().active()) {
    (void)ui::osk().update_binds(bm);
  } else if (ms.is_open() && !menu_toggled_this_frame) {
    ms.handle_binds(bm, inp.held(), inp.pressed());
  } else if (!ms.is_open() && core_settings().dirty) {
    (void)save_settings(platform::sd_fs());
  }

  game::game_patch_frame();
  render::game_image_frame();
  settings_log_frame(platform::sd_fs());

  for_each_feature([&](Feature& f) { f.on_frame(ms.is_open()); });
  job_queue().tick();

  publish_ui_frame(ms, bm);
  publish_overlay3d();
  for_each_feature([](Feature& f) { f.on_frame_end(); });

  // Last: the frame's work is done before the game is held.
  if (fa_update(bm, ms.is_open())) {
    fa_hold_game(inp, bm, ms);
    arb.block_game = menu_has_input(ms);  // the frame let through gets the controller
  }
}

}  // namespace

const RuntimeState& runtime_state() noexcept { return g_runtime; }

}  // namespace gz::app

extern "C" {

using GdUnlockFn = gz::u64 (*)(void*);

__attribute__((used)) gz::u64 ootgz_frame_entry(void* lock) {
  const auto& rt = gz::app::runtime_state();
  auto unlock = reinterpret_cast<GdUnlockFn>(rt.main_base + rt.build->gd_unlock);
  const gz::u64 result = unlock(lock);
  gz::app::on_frame();
  return result;
}

__attribute__((used)) void ootgz_module_init() {
  const auto nnmain_addr = reinterpret_cast<gz::uptr>(&nnMain);
  const auto* build = gz::app::detect_build(nnmain_addr);
  if (!build) {
    gz::platform::log_raw("unsupported Ocarina of Time build");
    return;
  }

  const gz::uptr main_base = nnmain_addr - build->nnmain;
  if (const char* err = gz::app::verify_patch(main_base, *build)) {
    gz::platform::log_raw(err);
    return;
  }

  gz::app::g_runtime.build = build;
  gz::app::g_runtime.main_base = main_base;
  gz::game::set_active_env({&gz::platform::safe_mem(), main_base, build});
  gz::platform::log_set_frame_counter(
      []() noexcept -> gz::u32 { return gz::app::runtime_state().frames_run; });

  *reinterpret_cast<volatile gz::uptr*>(main_base + build->hook_slot) =
      reinterpret_cast<gz::uptr>(&ootgz_frame_entry);
  gz::platform::log_raw(build->version);
  gz::platform::log_raw("frame hook installed (C++23)");

  gz::app::log_hook(gz::render::nvn_hook_game(main_base), "NVN hook");
  gz::app::log_hook(gz::platform::npad_input().hook_game(main_base), "input hook");

  gz::app::for_each_feature([main_base](gz::app::Feature& f) {
    if (const char* ferr = f.on_module_init(main_base))
      gz::platform::log_raw(ferr);
  });
  // Game file patches are registered by features above, before main's nn::fs imports are wrapped.
  gz::app::log_hook(gz::game::game_patch_hook_game(main_base), "game file hook");
}

}  // extern "C"
