#include <cassert>
#include <cstdio>

#include "app/remote.hpp"
#include "app/binds.hpp"
#include "app/settings.hpp"
#include "platform/input.hpp"
#include "app/ui/menu.hpp"
#include "fakes/fake_fs.hpp"
#include "features/link/cheats.hpp"

using namespace gz;
using namespace gz::app;

int main() {
  test::FakeFileSystem fs;
  core_settings().remote_control = true;
  menu_system().reset();

  // Write a multi-line remote script exercising core verbs + bolt-on feature routing.
  const std::string_view script =
      "status\n"
      "menu open\n"
      "cheat energy on\n"
      "cheat rupees on\n"
      "watch\n";
  assert(fs.write_file(kRemoteCmdPath,
                       {reinterpret_cast<const u8*>(script.data()), script.size()})
             .has_value());

  platform::InputArbitrator arb;
  remote_controller().tick(fs, arb);

  assert(menu_system().is_open());
  assert(features::cheats_feature().inf_energy);
  assert(features::cheats_feature().inf_rupees);

  const auto out = fs.read_text(kRemoteOutPath);
  assert(out.find("ok frames=") != std::string::npos);
  assert(out.find("menu open path=[] cursor=@") != std::string::npos);
  assert(out.find("cheat energy=on") != std::string::npos);
  assert(out.find("cheat rupees=on") != std::string::npos);
  assert(out.find("map=") != std::string::npos);

  // Command file should be consumed (deleted).
  u8 tmp[4]{};
  assert(!fs.read_file(kRemoteCmdPath, tmp).has_value());

  // Test new core verbs: echo, fire, texdump.
  FixedString<256> direct;
  assert(remote_controller().dispatch_line("echo hello hyrule", direct));
  assert(direct.view().find("hello hyrule\n") != std::string_view::npos);
  assert(remote_controller().dispatch_line("fire bind_menu", direct));
  assert(remote_controller().dispatch_line("texdump", direct));
  assert(direct.view().find("texdump queued\n") != std::string_view::npos);

  // tools/remote.py protocol: tagged lines appended to out.txt, wait yields across frames.
  auto write = [&](std::string_view path, std::string_view text) {
    assert(fs.write_file(path, {reinterpret_cast<const u8*>(text.data()), text.size()}));
  };
  auto run_ticks = [&](int n) {
    for (int i = 0; i < n; ++i)
      remote_controller().tick(fs, arb);
  };
  write(kToolOutPath, "earlier output\n");
  write(kToolCmdPath,
        "id abc\n"
        "echo one\n"
        "wait 3\n"
        "repeat 2\n"
        "echo loop\n"
        "end\n"
        "input A+ZL ls 100 -200 for 2\n"
        "bogus\n");
  run_ticks(5);  // poll countdown, then the first two lines; the rest waits
  std::string tool = fs.read_text(kToolOutPath);
  assert(tool.starts_with("earlier output\n"));  // appended, not overwritten
  assert(tool.find(" abc 1 ok one\n") != std::string::npos);
  assert(tool.find(" abc 2 ok wait ok\n") != std::string::npos);
  assert(tool.find("loop") == std::string::npos);
  assert(remote_controller().running());
  run_ticks(3);  // the wait expires and the script finishes
  tool = fs.read_text(kToolOutPath);
  usize loops = 0;
  for (usize at = tool.find("ok loop"); at != std::string::npos; at = tool.find("ok loop", at + 1))
    ++loops;
  assert(loops == 2);
  assert(tool.find(" ok input ok\n") != std::string::npos);
  assert(tool.find(" err err: unknown command 'bogus'") != std::string::npos);
  assert(tool.find(" abc end\n") != std::string::npos);
  assert(!remote_controller().running());
  assert(arb.remote_active && arb.remote_buttons == (btn::A | btn::ZL));
  assert(arb.remote_sticks.left && arb.remote_sticks.values.lx == 100 &&
         arb.remote_sticks.values.ly == -200);
  run_ticks(2);  // "for 2": the injected input expires
  assert(!arb.remote_active);

  // remote_toggle parsing shared by feature verbs.
  static_assert(remote_toggle("", false) == true && remote_toggle("off", true) == false);
  static_assert(remote_toggle("1", false) == true && !remote_toggle("maybe", false).has_value());

  std::printf("test_remote: all checks passed\n");
  return 0;
}
