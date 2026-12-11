#include <cassert>
#include <cstdio>
#include <utility>

#include "app/binds.hpp"

using namespace gz;
using namespace gz::app;

int main() {
  BindManager bm;
  // Default MenuOpen matches master: R + rs-down.
  assert(bm.mask(Command::MenuOpen) == (btn::R | btn::RsDown));
  assert(format_bind(bm.bind(Command::MenuOpen)).view() == "R + rs-down");
  assert(format_bind(bm.bind(Command::MenuReturn)).view() == "R + d-left");
  assert(format_bind(bm.bind(Command::MenuBack)).view() == "B");
  assert(format_bind(bm.bind(Command::MenuSelect)).view() == "L");

  // Round-trip bind name parsing & legacy hex mask parsing.
  auto parsed = parse_bind("R + rs-down");
  assert(parsed.has_value() && *parsed == bm.bind(Command::MenuOpen));
  auto unbound = parse_bind("unbound");
  assert(unbound.has_value() && *unbound == kBindNone);

  // Holding only R arms the chord but does not fire.
  bm.update(btn::R);
  assert(!bm.triggered(Command::MenuOpen));

  // Adding RsDown fires on the edge.
  bm.update(btn::R | btn::RsDown);
  assert(bm.triggered(Command::MenuOpen));

  // Holding both stays quiet (no triggered edge).
  bm.update(btn::R | btn::RsDown);
  assert(!bm.triggered(Command::MenuOpen));

  // Releasing RsDown while keeping R re-arms; pressing RsDown again fires again.
  bm.update(btn::R);
  assert(!bm.triggered(Command::MenuOpen));
  bm.update(btn::R | btn::RsDown);
  assert(bm.triggered(Command::MenuOpen));

  // Subset suppression: R + d-left (MenuReturn) suppresses d-left (MenuLeft).
  bm.update(0);
  bm.update(btn::R);
  bm.update(btn::R | btn::DLeft);
  assert(bm.triggered(Command::MenuReturn));
  assert(!bm.triggered(Command::MenuLeft));

  // Rebind MenuOpen to Plus.
  bm.set_mask(Command::MenuOpen, btn::Plus);
  bm.update(0);
  bm.update(btn::Plus);
  assert(bm.triggered(Command::MenuOpen));

  // The settings file's keys and the commands' order are master's.
  auto key = [](Command c) { return kCommandMeta[std::to_underlying(c)].key; };
  assert(key(Command::MenuOpen) == "bind_menu" && key(Command::MenuUp) == "bind_menu_up");
  assert(key(Command::MenuDown) == "bind_menu_down" && key(Command::MenuLeft) == "bind_menu_left");
  assert(key(Command::MenuRight) == "bind_menu_right" && key(Command::SavePos) == "bind_savepos");
  assert(key(Command::LoadPos) == "bind_loadpos" && key(Command::ResetJs) == "bind_reset_jump");
  assert(key(Command::FrameAdvance) == "bind_advance" && key(Command::Freecam) == "bind_freecam");

  // Names and parsing.
  BindManager b;
  assert(format_bind(b.bind(Command::Timer)).view() == "R + A + d-left");
  assert(parse_bind("r + RS-DOWN") == b.bind(Command::MenuOpen));
  assert(parse_bind("plus").has_value() && bind_to_mask(*parse_bind("plus")) == btn::Plus);
  const auto three = parse_bind("ZL + minus + d-up");
  assert(three && bind_to_mask(*three) == (btn::ZL | btn::Minus | btn::DUp) && bind_length(*three) == 3);
  assert(!parse_bind("R + Q").has_value());
  assert(!parse_bind("A + B + X + Y + L").has_value());  // five
  assert(!parse_bind("+A").has_value());

  // In order: R then right stick down opens the menu, the other way round doesn't; both in one
  // frame do.
  b.update(0);
  b.update(btn::RsDown);
  b.update(btn::RsDown | btn::R);
  assert(!b.active(Command::MenuOpen));
  b.update(0);
  b.update(btn::R | btn::RsDown);
  assert(b.triggered(Command::MenuOpen));
  b.update(0);

  // Repeats: the 13th frame held, then every 3.
  b.update(btn::DLeft);
  assert(b.triggered(Command::MenuLeft) && b.repeated(Command::MenuLeft));
  for (int i = 0; i < 11; ++i) {
    b.update(btn::DLeft);
    assert(!b.repeated(Command::MenuLeft));
  }
  b.update(btn::DLeft);
  assert(b.repeated(Command::MenuLeft));
  b.update(btn::DLeft);
  b.update(btn::DLeft);
  assert(!b.repeated(Command::MenuLeft));
  b.update(btn::DLeft);
  assert(b.repeated(Command::MenuLeft));
  b.update(0);

  // R + A + d-right: reset jump height, not show/hide watches (R + d-right).
  b.update(btn::R);
  b.update(btn::R | btn::A);
  b.update(btn::R | btn::A | btn::DRight);
  assert(b.triggered(Command::ResetJs) && !b.active(Command::Watches));
  b.update(0);

  // Run again in either order; L3 then L: L (select, advance) gives way to it.
  b.update(btn::L3);
  b.update(btn::L3 | btn::L);
  assert(b.triggered(Command::FrameRun) && !b.active(Command::MenuSelect) &&
         !b.active(Command::FrameAdvance));
  b.update(0);

  // Steady controls: any order.
  b.update(btn::X);
  assert(b.held(Command::Rise, btn::X));
  b.update(0);

  // fire (remote control): pressed this frame without its buttons, held for the frames asked, even
  // while the command doesn't apply; the controller's own press of it still works.
  b.update(0);
  b.fire(Command::SavePos, 0);
  assert(b.triggered(Command::SavePos) && b.repeated(Command::SavePos) && b.active(Command::SavePos));
  b.update(0);
  assert(!b.triggered(Command::SavePos) && !b.active(Command::SavePos) && !b.held(Command::SavePos, 0));
  b.set_enabled(Command::Rise, false);
  b.fire(Command::Rise, 2);
  assert(b.triggered(Command::Rise) && b.held(Command::Rise, 0));
  b.update(0);
  assert(!b.triggered(Command::Rise) && b.held(Command::Rise, 0) && b.active(Command::Rise));
  b.update(0);
  assert(b.held(Command::Rise, 0));
  b.update(0);
  assert(!b.held(Command::Rise, 0) && !b.active(Command::Rise));
  b.set_enabled(Command::Rise, true);
  b.fire(Command::Count, 0);  // not a command: nothing
  b.update(btn::R);
  b.update(btn::R | btn::DUp);
  assert(b.triggered(Command::SavePos));
  b.update(0);

  // Menu text: {bind_<key>} is the command's buttons.
  FixedString<64> text;
  auto sink = text.sink();
  b.expand("save position ({bind_savepos})", sink);
  assert(text.view() == "save position (R + d-up)");

  std::printf("test_binds: all checks passed\n");
  return 0;
}
