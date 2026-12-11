#include <cassert>
#include <cstdio>
#include <string>

#include "app/binds.hpp"
#include "app/remote.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "fakes/fake_fs.hpp"
#include "features/link/cheats.hpp"
#include "platform/input.hpp"

using namespace gz;
using namespace gz::app;

namespace {

// The fake SD card, with a cmd.txt that can be made impossible to delete, and files impossible to read.
class LockableFs final : public platform::IFileSystem {
 public:
  test::FakeFileSystem fs;
  bool cmd_locked = false;
  bool unreadable = false;

  bool mount() noexcept override { return fs.mount(); }
  bool is_mounted() const noexcept override { return fs.is_mounted(); }
  Result<void, platform::FsError> create_dir(std::string_view p) noexcept override {
    return fs.create_dir(p);
  }
  Result<usize, platform::FsError> read_file(std::string_view p, std::span<u8> o) noexcept override {
    return fs.read_file(p, o);
  }
  Result<void, platform::FsError> write_file(std::string_view p,
                                             std::span<const u8> d) noexcept override {
    return fs.write_file(p, d);
  }
  Result<void, platform::FsError> delete_file(std::string_view p) noexcept override {
    if (cmd_locked && p == kToolCmdPath)
      return Err(platform::FsError::IoError);
    return fs.delete_file(p);
  }
  Result<void, platform::FsError> create_file(std::string_view p, i64 s) noexcept override {
    return fs.create_file(p, s);
  }
  Result<platform::FsFileHandle, platform::FsError> open_file(
      std::string_view p, platform::OpenModes m) noexcept override {
    return fs.open_file(p, m);
  }
  Result<i64, platform::FsError> file_size(platform::FsFileHandle h) noexcept override {
    return fs.file_size(h);
  }
  Result<usize, platform::FsError> read_at(platform::FsFileHandle h, i64 o,
                                           std::span<u8> out) noexcept override {
    if (unreadable)
      return Err(platform::FsError::IoError);
    return fs.read_at(h, o, out);
  }
  Result<void, platform::FsError> write_at(platform::FsFileHandle h, i64 o, std::span<const u8> d,
                                           bool f) noexcept override {
    return fs.write_at(h, o, d, f);
  }
  void close_file(platform::FsFileHandle h) noexcept override { fs.close_file(h); }
  Result<platform::FsDirHandle, platform::FsError> open_dir(
      std::string_view p, platform::OpenDirMode m) noexcept override {
    return fs.open_dir(p, m);
  }
  Result<usize, platform::FsError> read_dir(platform::FsDirHandle h,
                                            std::span<platform::DirEntry> o) noexcept override {
    return fs.read_dir(h, o);
  }
  void close_dir(platform::FsDirHandle h) noexcept override { fs.close_dir(h); }
  Result<void, platform::FsError> delete_tree(std::string_view p) noexcept override {
    return fs.delete_tree(p);
  }
  bool can_delete_tree() const noexcept override { return fs.can_delete_tree(); }
};

LockableFs g_fs;
platform::InputArbitrator g_arb;
std::string g_out;  // out.txt since the last clear_out()

bool magic = false;
i32 speed = 1, rupees = 10, reloads = 0, steps_value = 5;
constexpr std::array<std::string_view, 3> kSpeeds = {"slow", "normal", "fast"};

// root > cheats (a checkbox, an option, a number, two actions of one name, names with a "/", one
// that opens something to type in, a value row that steps), a value, a heading, a line of text and
// a command's bind.
void build_menu() {
  auto& ms = menu_system();
  ms.reset();
  MenuBuilder root(ms, ms.root_page());
  root.submenu("cheats", [](MenuBuilder& c) {
    c.toggle("infinite magic", magic)
        .choice("speed", speed, kSpeeds)
        .int_range("rupees", rupees, 0, 999)
        .action("reload map", []() noexcept { reloads += 1; })
        .action("reload map", []() noexcept { reloads += 10; })
        .action("start/stop timer", []() noexcept { reloads += 100; })
        .action("start", []() noexcept { reloads += 1000; })
        .action("name it",
                []() noexcept {
                  menu_system().start_edit([](u32, u32, u32) noexcept { return true; }, "type");
                })
        .dynamic_value("steps", [](StringSink& o) noexcept { o.cat(steps_value, " / 9"); })
        .on_change([](int delta) noexcept { steps_value += delta; });
  });
  root.dynamic_value("", [](StringSink& o) noexcept { o.cat("\x01 Link  at  12.5"); });
  root.heading("notes").label("Practice ROM").bind_item(Command::SavePos);
  root.submenu("many", [](MenuBuilder& m) {  // more rows than 4096 bytes of reply
    for (int i = 0; i < 150; ++i)
      m.action("a row with a long name to fill the reply quickly", []() noexcept {});
  });
  root.back("close");
  ms.finalize_pages();
}

bool cmd_there() {
  u8 tmp[4]{};
  auto r = g_fs.fs.read_file(kToolCmdPath, tmp);
  return r.has_value() || r.error() == platform::FsError::BufferTooSmall;
}

void send(std::string_view text) {
  assert(g_fs.fs.write_file(kToolCmdPath, {reinterpret_cast<const u8*>(text.data()), text.size()}));
}

void clear_out() {
  (void)g_fs.fs.delete_file(kToolOutPath);
  g_out.clear();
}

void read_out() { g_out = g_fs.fs.read_text(kToolOutPath); }

// One frame of the game: the controller's read (nothing held), then the script.
void frame() {
  binds().update(0);
  remote_controller().tick(g_fs, g_arb);
  read_out();
}

// A call while frame advance holds the game.
void held_frame() {
  remote_controller().tick(g_fs, g_arb, true);
  read_out();
}

// Frames until the script is taken and done (not past a wait it is still in).
void run_script(std::string_view text) {
  clear_out();
  send(text);
  for (u32 i = 0;
       i < 4 * RemoteController::kPollCalls && (cmd_there() || remote_controller().running()); ++i)
    frame();
}

void out_has(std::string_view want) {
  if (g_out.find(want) == std::string::npos) {
    std::fprintf(stderr, "out.txt has no \"%.*s\":\n%s", static_cast<int>(want.size()), want.data(),
                g_out.c_str());
    assert(false);
  }
}

bool out_lacks(std::string_view what) { return g_out.find(what) == std::string::npos; }

usize count(std::string_view what) {
  usize n = 0;
  for (usize at = g_out.find(what); at != std::string::npos; at = g_out.find(what, at + 1))
    ++n;
  return n;
}

}  // namespace

int main() {
  assert(g_fs.mount());  // remote control needs the SD card
  build_menu();
  auto& rc = remote_controller();

  // Off: the file is left alone.
  core_settings().remote_control = false;
  send("echo no\n");
  for (int i = 0; i < 20; ++i)
    frame();
  assert(cmd_there() && g_out.empty());
  core_settings().remote_control = true;

  // A script is taken (deleted) on the poll's sixth call, its lines run in order, each with a
  // result, then "end". Every line counts, the id line, blanks and comments too.
  clear_out();
  send("# a comment\n\nid t1\necho hello  there \r\nnonsense 1\n");
  for (u32 i = 0; i + 1 < RemoteController::kPollCalls; ++i)
    frame();
  assert(cmd_there());
  frame();
  assert(!cmd_there() && !rc.running());
  out_has(" t1 4 ok hello  there\n");
  out_has(" t1 5 err not a command: nonsense\n");
  out_has(" t1 end\n");
  assert(g_out.starts_with("0 t1 4 ok"));  // the game's frame counter (none on the host)

  // fire: the command reads as pressed that frame, as held for the frames asked, then not.
  clear_out();
  send("fire savepos\nwait 2\nfire rise 3\n");
  for (u32 i = 0; i + 1 < RemoteController::kPollCalls; ++i)
    frame();
  assert(!binds().triggered(Command::SavePos));
  frame();
  assert(binds().triggered(Command::SavePos) && rc.running() && !cmd_there());
  frame();
  assert(!binds().triggered(Command::SavePos) && !binds().active(Command::SavePos) &&
         !binds().triggered(Command::Rise));
  frame();  // the wait's second frame: the next line runs
  assert(binds().triggered(Command::Rise) && binds().held(Command::Rise, 0) && !rc.running());
  for (int i = 0; i < 3; ++i) {
    frame();
    assert(!binds().triggered(Command::Rise) && binds().held(Command::Rise, 0));
  }
  frame();
  assert(!binds().held(Command::Rise, 0));
  out_has(" 1 ok fire savepos\n");
  out_has(" 3 ok fire rise\n");
  run_script("fire nothing\nfire rise x\nfire bind_menu\nfire MENU_UP\n");
  out_has(" 1 err fire: not a command (settings.ini's bind_<key> names: savepos, loadpos, ragdoll...)\n");
  out_has(" 2 err fire: a number of frames to hold it\n");
  out_has(" 3 err fire: not a command");
  out_has(" 4 ok fire menu_up\n");

  // Menu items by name: any case and spacing, a label's bind left out, #n and @n.
  run_script("set cheats/infinite magic = on\nget CHEATS / Infinite Magic\ndo cheats/infinite magic\n");
  out_has(" 1 ok check = on\n");
  out_has(" 2 ok check = on\n");
  out_has(" 3 ok check = off\n");
  assert(!magic);
  run_script("set cheats/speed = fast\nget cheats/speed\nset cheats/speed = 0\ndo cheats/speed\nset cheats/speed = warp\n");
  out_has(" 1 ok option = 2 (fast)\n");
  out_has(" 3 ok option = 0 (slow)\n");
  out_has(" 4 ok option = 1 (normal)\n");
  out_has(" 5 err set: not one of its choices");
  assert(speed == 1);
  run_script("set cheats/rupees = 250\nset cheats/rupees = 1000\nset cheats/rupees = lots\nget cheats/@2\nset cheats/rupees = 0x10\n");
  out_has(" 1 ok number = 250\n");
  out_has(" 2 err set: out of its range\n");
  out_has(" 3 err set: a number\n");
  out_has(" 4 ok number = 250\n");
  out_has(" 5 ok number = 16\n");
  rupees = 250;
  run_script("get cheats/steps\nset cheats/steps = 8\n");
  out_has(" 1 ok number = 5\n");
  out_has(" 2 ok number = 8\n");
  assert(steps_value == 8);
  run_script("do cheats/reload map\ndo cheats/reload map#2\ndo cheats/reload map#3\n");
  assert(reloads == 11);
  out_has(" 1 ok action\n");
  out_has(" 3 err do: no \"reload map#3\" in cheats\n");
  run_script("do cheats\ndo cheats/speed/slow\ndo nowhere/x\nget @1\ndo cheats/name it\nset cheats/rupees\n");
  out_has(" 1 err do: a menu");
  out_has(" 2 err do: \"speed\" isn't a menu\n");
  out_has(" 3 err do: no \"nowhere/x\" in ");
  out_has(" 4 ok text = link at 12.5\n");
  out_has(" 5 err do: it opened something to type or pick in");
  out_has(" 6 err set: <menu path> = <value>\n");
  assert(!menu_system().editing() && !menu_system().is_open());
  // Names with a "/" in them: the longest that fits, with or without spaces round the path's "/".
  reloads = 0;
  run_script("do cheats/start/stop timer\ndo cheats / start\ndo cheats/start/stop\ndo cheats/@3\ndo cheats/@30\n");
  assert(reloads == 1101);
  out_has(" 3 err do: \"start\" isn't a menu\n");
  out_has(" 5 err do: no \"@30\" in cheats\n");
  // A list: its rows, then how many.
  run_script("list\nlist cheats\nlist cheats/speed\nget practice rom\n");
  out_has(" 1 | @0 menu cheats\n");
  out_has(" 1 | @1 text  = link at 12.5\n");
  out_has(" 1 | @2 text notes = notes\n");
  out_has(" 1 | @3 text  = practice rom\n");
  out_has(" 1 | @4 action save position = < r + d-up >\n");
  out_has(" 1 | @5 menu many\n");
  out_has(" 1 ok 7 items in ");
  assert(g_out.find(" 1 | @0") < g_out.find(" 1 ok 7 items"));
  out_has(" 2 | @1 option speed = 1 (normal)\n");
  out_has(" 2 | @3 action reload map\n");
  out_has(" 2 | @8 number steps = 8\n");
  out_has(" 3 err list: not a menu\n");
  out_has(" 4 err get: no \"practice rom\" in sloperinaGZ\n");

  // status: every field, here with no game to read.
  run_script("status\n");
  out_has(" 1 ok screen=- wheel=- dialog=? msg=- event=- frame=0 map=? link=no x=0.000 y=0.000 "
          "z=0.000 facing=0.0 vy=- hs=- hand=-1 zr=-1 lock=-1 ground=-1 act=-1 wpn=-1 held=0 "
          "menu=0 game_paused=0 warp=none\n");

  // pause, step and run, as frame advance takes them, with input and a fire for the frames let
  // through.
  clear_out();
  send("pause\ninput A+ZL ls 100 -200 for 2\nfire loadpos\nwait 1\nstep 3\nstatus\nrun\necho after\n");
  for (u32 i = 0; i < RemoteController::kPollCalls; ++i)
    frame();
  assert(rc.take_pause() && !rc.take_pause() && rc.running());
  frame();
  assert(out_lacks("paused") && !g_arb.remote_active);  // not held yet: the pause waits
  held_frame();                                          // held: on to the lines after it
  out_has(" 1 ok paused\n");
  out_has(" 2 ok input 0x101 for 2\n");
  out_has(" 4 err wait: the game is held");
  assert(g_arb.remote_active && g_arb.remote_buttons == (btn::A | btn::ZL) &&
         g_arb.remote_sticks.left && !g_arb.remote_sticks.right &&
         g_arb.remote_sticks.values.lx == 100 && g_arb.remote_sticks.values.ly == -200);
  assert(!binds().triggered(Command::LoadPos));  // fired while held: on the first frame let through
  assert(out_lacks("status") && !rc.take_run());
  assert(rc.take_step());
  frame();
  assert(binds().triggered(Command::LoadPos) && g_arb.remote_active);
  assert(rc.take_step());
  frame();
  assert(!binds().triggered(Command::LoadPos) && !g_arb.remote_active);  // its two frames are over
  assert(rc.take_step() && !rc.take_step());
  frame();
  assert(out_lacks("stepped"));  // the third frame ran; held again before the step is done
  held_frame();
  out_has(" 5 ok stepped\n");
  out_has(" 6 ok screen=- wheel=- dialog=? msg=- event=- frame=0 map=? link=no ");
  out_has(" held=1 menu=0 game_paused=0 warp=none\n");
  assert(rc.take_run() && !rc.take_run() && rc.running());
  held_frame();
  assert(out_lacks("after"));  // run waits until the game runs
  frame();
  out_has(" 7 ok running\n");
  out_has(" 8 ok after\n");
  assert(!rc.running());
  run_script("step\n");  // a step with the game running pauses first
  assert(rc.take_pause() && rc.take_step() && !rc.take_step() && rc.running());
  held_frame();
  out_has(" 1 ok stepped\n");

  // input: its forms and errors; "for 0" lasts until the next input.
  run_script("input off\ninput 0x3 for 0\ninput A+Q\ninput A ls 1\ninput - rs 0 40000\ninput\ninput - for 0x2\n");
  out_has(" 1 ok input 0x0 for 0\n");
  out_has(" 2 ok input 0x3 for 0\n");
  out_has(" 3 err input: buttons: names with + between (A+ZL, at most four), a number (0x41) or -\n");
  out_has(" 4 err input: a stick: ls or rs, then x and y from -32767 to 32767\n");
  out_has(" 5 err input: a stick");
  out_has(" 6 ok input 0x0 for 1\n");
  out_has(" 7 ok input 0x0 for 2\n");
  run_script("input 0x3 for 0\n");
  for (int i = 0; i < 5; ++i)
    frame();
  assert(g_arb.remote_active && g_arb.remote_buttons == 3);
  run_script("input off\n");
  assert(!g_arb.remote_active);
  // Turning remote control off lets go of a script's input, "for 0" and "for n" alike...
  run_script("input A for 0\n");
  assert(g_arb.remote_active);
  core_settings().remote_control = false;
  frame();
  assert(!g_arb.remote_active && !g_arb.remote_buttons);
  core_settings().remote_control = true;
  run_script("input B for 50\n");
  assert(g_arb.remote_active);
  core_settings().remote_control = false;
  frame();
  assert(!g_arb.remote_active);
  core_settings().remote_control = true;
  // ... and the script itself goes on when it is on again.
  clear_out();
  send("wait 3\necho after\n");
  for (u32 i = 0; i < RemoteController::kPollCalls; ++i)
    frame();
  assert(rc.running());
  core_settings().remote_control = false;
  for (int i = 0; i < 10; ++i)
    frame();
  assert(rc.running() && out_lacks("after"));
  core_settings().remote_control = true;
  for (int i = 0; i < 3; ++i)
    frame();
  out_has(" 2 ok after\n");
  assert(!rc.running());

  // trace: a line a frame from the next frame on, without holding the script up.
  clear_out();
  send("trace 3\necho now\nwait 5\necho later\n");
  for (u32 i = 0; i < RemoteController::kPollCalls; ++i)
    frame();
  out_has(" 1 ok trace 3\n");
  out_has(" 2 ok now\n");
  assert(out_lacks(" t y="));
  for (int i = 0; i < 6; ++i)
    frame();
  out_has(" 4 ok later\n");
  assert(count(" 3 t y=0.000 vy=- hs=- x=0.000 z=0.000 hand=-1 zr=-1 paused=0 lock=-1 ground=-1 "
               "act=-1 wpn=-1\n") == 3);
  run_script("trace 100\ntrace off\nwait 2\ntrace x\n");
  assert(out_lacks(" t y="));
  out_has(" 2 ok trace 0\n");
  out_has(" 4 err trace: a number of frames, or off\n");

  // actors, spawn and place, with no game to find them in.
  run_script("actors\nactors 3\nactors far\n");
  out_has(" 1 ok 0 actors within 6 m\n");
  out_has(" 2 ok 0 actors within 3 m\n");
  out_has(" 3 err actors: a distance in metres\n");
  run_script("spawn Enemy_Nope\nspawn\nspawn Enemy_Wolfos x\nspawn enemy_wolfos\n");
  out_has(" 1 err spawn: Enemy_Nope isn't one of the ");
  out_has(" 2 err spawn: an actor's name (as debug > actors lists it), then metres in front of Link (2 unless said)\n");
  out_has(" 3 err spawn: an actor's name");
  out_has(" 4 err spawn: Link not found\n");
  run_script("place 1 2\nplace 1 2 x\nplace 1 2 3 4 5\nplace 1 2 3\nplace near\nplace near Npc_Kokiri\n");
  out_has(" 1 err place: x y z, then the way to face in degrees (0 = +z) if not as now\n");
  out_has(" 2 err place: x y z");
  out_has(" 3 err place: x y z");
  out_has(" 4 err place: Link not found\n");
  out_has(" 5 err place near: an actor's name (as actors lists it), then metres from it (1.2 unless said)\n");
  out_has(" 6 err place near: Link not found\n");

  // wait until: met at once, never met (max), and wrong lines.
  run_script("wait until noevent\nwait until choice max 5\necho after\n");
  out_has(" 1 ok until met after 0 frames\n");
  out_has(" 2 err until: not met after 5 frames\n");
  out_has(" 3 ok after\n");
  run_script("wait until\nwait until map\nwait until actor X within\nwait until dialog max 0\n"
             "wait untilx\nwait x\nwait -1\nwait UNTIL dialog\n");
  out_has(" 1 err wait until: control, dialog");
  out_has(" 2 err wait until:");
  out_has(" 3 err wait until:");
  out_has(" 4 err wait until:");
  out_has(" 5 err wait: a number of frames, or until ...\n");
  out_has(" 6 err wait: a number of frames\n");
  out_has(" 7 err wait: a number of frames\n");
  out_has(" 8 err wait: a number of frames\n");
  run_script("wait 0x3\n");
  out_has(" 1 ok wait 3\n");

  // value: a menu item's value (its number, or its name in brackets); repeat until: rounds.
  run_script("set cheats/rupees = 250\nwait until value cheats/rupees = 250 max 3\n"
             "wait until value cheats/rupees = 9 max 3\nwait until value cheats/rupees max 3\n");
  out_has(" 2 ok until met after 0 frames\n");
  out_has(" 3 err until: not met after 3 frames\n");
  out_has(" 4 err wait until: control");
  run_script("set cheats/speed = fast\nwait until value cheats/speed = fast max 2\n"
             "wait until value cheats/speed = Fast max 2\n");
  out_has(" 2 ok until met after 0 frames\n");
  out_has(" 3 ok until met after 0 frames\n");
  run_script("set cheats/rupees = 1\nrepeat until value cheats/rupees = 4 max 10\nset cheats/rupees = 2\n"
             "set cheats/rupees = 4\nend\necho after\nrepeat until value cheats/rupees = 7 max 3\n"
             "echo round\nend\nrepeat until nonsense\n");
  out_has(" 5 ok until met after 1 rounds\n");
  out_has(" 6 ok after\n");
  out_has(" 9 err until: not met after 3 rounds\n");
  out_has(" 10 err repeat until: control");

  // event, flag, str: wrong forms, and refused with no game.
  run_script("event Some_Event\nevent\n");
  out_has(" 1 err event: not known for this game version\n");
  out_has(" 2 err event: an event's name\n");
  run_script("event E actor\nevent E at 1 2\nevent E there\nevent E at 1 2 3\n");
  out_has(" 1 err event: actor <name>\n");
  out_has(" 2 err event: at <x> <y> <z> [facing]\n");
  out_has(" 3 err event: <name> [here | actor <name> | at <x> <y> <z> [facing]]\n");
  out_has(" 4 err event: a starter isn't known for this game version\n");
  run_script("flag\nflag Market_A\nstr\nstr X\n");
  out_has(" 1 err flag: a field name or 0x hash, then optionally a value\n");
  out_has(" 2 err flag: the game's fields aren't ready\n");
  out_has(" 3 err str: a field name or 0x hash, then optionally a value (- for empty)\n");
  out_has(" 4 err str: the game's fields aren't ready\n");

  // Held by a hand (frame advance's buttons): a wait until just pauses, and goes on when the game
  // does; held by the script's own pause: nothing would let the game go, so it ends with an error.
  clear_out();
  send("wait until choice max 100\necho after\n");
  for (u32 i = 0; i < RemoteController::kPollCalls + 3; ++i)
    frame();
  for (int i = 0; i < 200; ++i)
    held_frame();  // more than its max: held frames don't count
  assert(rc.running() && out_lacks(" 1 "));
  for (int i = 0; i < 100; ++i)
    frame();
  out_has(" 1 err until: not met after 100 frames\n");
  out_has(" 2 ok after\n");
  clear_out();
  send("pause\nwait until choice max 100\necho after\n");
  for (u32 i = 0; i < RemoteController::kPollCalls + 3 && !rc.take_pause(); ++i)
    frame();
  held_frame();
  out_has(" 1 ok paused\n");
  out_has(" 2 err until: the script holds the game (step or run lets it go)\n");
  out_has(" 3 ok after\n");
  frame();  // the game runs again
  clear_out();
  send("pause\ntalk max 50\n");
  for (u32 i = 0; i < RemoteController::kPollCalls + 3 && !rc.take_pause(); ++i)
    frame();
  held_frame();
  out_has(" 2 err talk: the script holds the game (step or run lets it go)\n");
  frame();
  run_script("talk max\nchoose x\nchoose 1\n");
  out_has(" 1 err talk: max <frames> (1800 unless said)\n");
  out_has(" 2 err choose: the option, 0 for the first\n");
  out_has(" 3 err choose: no choice is up (dialog ?)\n");

  // menu: closed, or where the menu on screen is.
  run_script("menu\nopen cheats\nmenu whatever\n");
  out_has(" 1 ok menu closed\n");
  out_has(" 2 ok open cheats\n");
  out_has(" 3 ok menu open path=[cheats] cursor=@0 kind=check editing=0 line=[\x01\x03infinite magic]\n");
  run_script("open cheats/speed\nmenu\nopen cheats/rupees\nmenu\nopen\nmenu\n");
  out_has(" 2 ok menu open path=[cheats] cursor=@1 kind=option editing=0 line=[speed  < fast >]\n");
  out_has(" 4 ok menu open path=[cheats] cursor=@2 kind=number editing=0 line=[rupees  < 4 > / 999]\n");
  out_has(" 6 ok menu open path=[] cursor=@0 kind=menu editing=0 line=[cheats >]\n");
  menu_system().set_open(false);

  // onerr stop: the first failing line ends the script (and what it waits for); onerr go: on.
  run_script("onerr STOP\necho a\nwait until\necho b\n");
  out_has(" 1 ok onerr STOP\n");
  out_has(" 3 err wait until:");
  out_has(" - end (onerr stop)\n");
  assert(out_lacks(" ok b\n"));
  clear_out();
  send("onerr stop\nwait until choice max 3\necho b\n");
  for (u32 i = 0; i < RemoteController::kPollCalls + 10 && (cmd_there() || rc.running()); ++i)
    frame();
  out_has(" 2 err until: not met after 3 frames\n");
  out_has("end (onerr stop)\n");
  assert(out_lacks(" ok b\n"));
  run_script("wait until\necho c\nonerr x\n");  // a new script starts with onerr go
  out_has(" 2 ok c\n");
  out_has(" 3 err onerr: stop (end the script at a line that fails) or go\n");

  // title: refused at once with the reason.
  run_script("title\ntitle now\necho next\n");
  out_has(" 1 err title: return to title screen: not known for this game version\n");
  out_has(" 2 err title: nothing goes after it\n");
  out_has(" 3 ok next\n");

  // repeat ... end: the lines between again and again, inside one another, with waits.
  run_script("repeat 3\necho a  b\nrepeat 2\necho c\nend\nend\necho d\nend\nrepeat x\n"
             "repeat until x\nrepeat UNTIL\n");
  assert(count(" 2 ok a  b\n") == 3 && count(" 4 ok c\n") == 6);
  out_has(" 7 ok d\n");
  out_has(" 8 err end: no repeat to end\n");
  out_has(" 9 err repeat: how many times\n");
  out_has(" 10 err repeat until: control");
  out_has(" 11 err repeat: how many times\n");
  run_script("repeat 1\nrepeat 1\nrepeat 1\nrepeat 1\nrepeat 1\n");
  out_has(" 5 err repeat: more than 4 inside one another\n");
  clear_out();
  send("repeat 3\ninput A for 1\nwait 2\nend\necho done\n");
  for (u32 i = 0; i < RemoteController::kPollCalls; ++i)
    frame();
  int on = 0;
  for (int i = 0; i < 8 && rc.running(); ++i) {
    on += g_arb.remote_active ? 1 : 0;
    frame();
  }
  assert(on == 3 && !rc.running());  // A on one frame of every two, three times
  out_has(" 5 ok done\n");

  // Odd replies: echo says what it's given; debugging verbs with nothing to show.
  run_script("echo err: not one\necho | nor this\npeek 0\npeek xyz\nfindref 0\nhitlist\nguardbits\npoke\n");
  out_has(" 1 ok err: not one\n");
  out_has(" 2 ok | nor this\n");
  out_has(" 3 err peek: 0 isn't readable\n");
  out_has(" 4 err peek: a hex address, then how many bytes (up to 256)\n");
  out_has(" 5 err findref: a hex value, with Link there\n");
  out_has(" 6 ok hitlist: 0\n");
  out_has(" 7 ok guardbits: 0\n");
  out_has(" 8 err not a command: poke\n");

  // An empty cmd.txt is taken and ends at once; one too long isn't run; one that can't be deleted
  // isn't run, and is said once.
  run_script("");
  out_has("0 - end\n");
  clear_out();
  send(std::string(RemoteController::kScriptMax, 'x'));
  for (u32 i = 0; i < 2 * RemoteController::kPollCalls; ++i)
    frame();
  assert(!cmd_there() && !rc.running());
  out_has(" - 0 err cmd.txt is over 65535 bytes: not run\n");
  clear_out();
  g_fs.cmd_locked = true;
  send("echo twice\n");
  for (u32 i = 0; i < 5 * RemoteController::kPollCalls; ++i)
    frame();
  out_has(" - 0 err cmd.txt can't be deleted: not run\n");
  assert(count("err") == 1 && out_lacks("twice"));
  g_fs.cmd_locked = false;
  (void)g_fs.fs.delete_file(kToolCmdPath);  // the sender takes it away: the next is run again
  for (u32 i = 0; i < 2 * RemoteController::kPollCalls; ++i)
    frame();
  // one that can't be read is taken away and not run (not run as an empty script)
  clear_out();
  g_fs.unreadable = true;
  send("echo unread\n");
  for (u32 i = 0; i < 2 * RemoteController::kPollCalls; ++i)
    frame();
  g_fs.unreadable = false;
  assert(!cmd_there() && !rc.running());
  out_has(" - 0 err cmd.txt can't be read: not run\n");
  assert(out_lacks("unread") && out_lacks(" end\n"));

  // A long script: at most kLinesPerTick lines a frame, all of them in the end.
  std::string many;
  for (int i = 0; i < 200; ++i)
    many += "echo line " + std::to_string(i) + "\n";
  clear_out();
  send(many);
  for (u32 i = 0; i < RemoteController::kPollCalls; ++i)
    frame();
  assert(rc.running() && count(" ok line ") == RemoteController::kLinesPerTick);
  for (int i = 0; i < 4; ++i)
    frame();
  out_has(" 200 ok line 199\n");
  out_has(" - end\n");

  // A line is read up to 511 characters, and a line of out.txt is at most 479.
  run_script("echo " + std::string(600, 'y') + "\n");
  out_has("0 - 1 ok " + std::string(469, 'y') + "\n");

  // The direct protocol: remote_cmd.txt's results overwrite remote_out.txt once it's done.
  const std::string_view direct = "cheat energy on\necho hello\n";
  assert(g_fs.fs.write_file(kRemoteCmdPath,
                            {reinterpret_cast<const u8*>(direct.data()), direct.size()}));
  for (u32 i = 0; i < 2 * RemoteController::kPollCalls; ++i)
    frame();
  assert(features::cheats_feature().inf_energy);
  const std::string direct_out = g_fs.fs.read_text(kRemoteOutPath);
  assert(direct_out.find("1 ok cheat energy=on\n") != std::string::npos);
  assert(direct_out.find("2 ok hello\n") != std::string::npos);

  // A reply of any length: every row, then the count (not cut at 4096 bytes).
  run_script("list many\n");
  out_has(" 1 | @149 action a row with a long name to fill the reply quickly\n");
  out_has(" 1 ok 151 items in many\n");

  // do on a bind row: with the menu closed it needs the menu (nothing left recording); with the
  // menu open the recording starts, as L on it.
  run_script("do save position\n");
  out_has(" 1 err do: it opened something to type or pick in: that needs the menu\n");
  assert(!binds().is_recording() && !menu_system().is_open());
  run_script("open\ndo save position\n");
  out_has(" 2 ok action");
  assert(binds().is_recording(Command::SavePos));
  binds().cancel_record();
  menu_system().set_open(false);

  // equip: only the shield.
  run_script("equip weapon Weapon_Sword_Kokiri\nequip shield\n");
  out_has(" 1 err equip: shield <actor name> (Weapon_Shield_Deku, _Hylian, _Mirror), Link's gear found\n");
  out_has(" 2 err equip: shield <actor name>");

  // No SD card: remote control is off.
  g_fs.fs.unmount_for_test();
  send("echo nothing\n");
  for (u32 i = 0; i < 2 * RemoteController::kPollCalls; ++i)
    frame();
  assert(cmd_there() && !rc.running());
  (void)g_fs.fs.mount();
  (void)g_fs.fs.delete_file(kToolCmdPath);

  // A remote_cmd.txt too long to run is deleted, not read again at every poll.
  const std::string huge(RemoteController::kScriptMax + 10, 'x');
  assert(g_fs.fs.write_file(kRemoteCmdPath, {reinterpret_cast<const u8*>(huge.data()), huge.size()}));
  for (u32 i = 0; i < 2 * RemoteController::kPollCalls; ++i)
    frame();
  {
    u8 tmp[4]{};
    const auto r = g_fs.fs.read_file(kRemoteCmdPath, tmp);
    assert(!r.has_value() && r.error() == platform::FsError::NotFound && !rc.running());
  }

  // remote_toggle parsing shared by feature verbs.
  static_assert(remote_toggle("", false) == true && remote_toggle("off", true) == false);
  static_assert(remote_toggle("1", false) == true && !remote_toggle("maybe", false).has_value());

  std::printf("test_remote: all checks passed\n");
  return 0;
}
