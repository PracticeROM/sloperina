#include <cassert>
#include <cstdio>
#include <utility>

#include "app/binds.hpp"
#include "app/settings.hpp"
#include "render/cpu_ui.hpp"

using namespace gz;
using namespace gz::app;

namespace {
u32 held = 0, pressed = 0;
}  // namespace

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
  assert(!parse_bind("0x000000A0").has_value());  // names only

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

  // Frame advance's tap and its cancels: L alone, let go; L then L3 is run, and L was cancelled.
  BindManager f;
  f.update(0);
  f.update(btn::L);
  assert(f.triggered(Command::FrameAdvance));
  f.update(0);
  assert(!f.active(Command::FrameAdvance) && !f.cancelled(Command::FrameAdvance));
  f.update(btn::L);
  f.update(btn::L | btn::L3);
  assert(f.triggered(Command::FrameRun) && f.cancelled(Command::FrameAdvance) &&
         !f.active(Command::FrameAdvance));
  assert(!f.active(Command::Levitate));  // L3 inside L + L3
  f.update(0);
  // Run again in either order; L3 then L: L (select, with the menu open) gives way to it.
  f.update(btn::L3);
  f.update(btn::L3 | btn::L);
  assert(f.triggered(Command::FrameRun) && !f.active(Command::MenuSelect) &&
         !f.active(Command::FrameAdvance));
  f.update(btn::L3 | btn::L);
  assert(f.active(Command::FrameRun) && !f.triggered(Command::FrameRun));
  f.update(0);
  // An active bind stays so when another button is pressed (only a bind holding it ends it).
  f.update(btn::L);
  f.update(btn::L | btn::A);
  assert(f.active(Command::FrameAdvance) && !f.cancelled(Command::FrameAdvance));
  f.update(0);
  // One in progress: another button cancels it; a stick doesn't.
  f.update(btn::R);
  f.update(btn::R | btn::LsLeft);
  f.update(btn::R | btn::LsLeft | btn::RsDown);
  assert(f.triggered(Command::MenuOpen));
  f.update(0);
  f.update(btn::R);
  f.update(btn::R | btn::A);
  assert(f.cancelled(Command::MenuOpen));
  f.update(btn::R | btn::A | btn::RsDown);
  assert(!f.active(Command::MenuOpen));
  f.update(0);
  // A command that doesn't apply: L + L3 off, so L3 toggles levitate.
  f.set_enabled(Command::FrameRun, false);
  f.update(btn::L);
  f.update(btn::L | btn::L3);
  assert(f.triggered(Command::Levitate) && !f.active(Command::FrameRun) &&
         !f.held(Command::FrameRun, btn::L | btn::L3));
  f.set_enabled(Command::FrameRun, true);
  f.update(0);
  // Steady controls: any order.
  f.update(btn::X);
  assert(f.held(Command::Rise, btn::X));
  f.update(btn::X | btn::R3);
  assert(f.held(Command::Rise, btn::X | btn::R3) && f.held(Command::Hover, btn::X | btn::R3));
  f.update(0);

  // Menu text: {key} (master's keys, or the settings key), and the menu's words only once they're
  // rebound.
  auto expands = [](const BindManager& m, std::string_view in, std::string_view want) {
    FixedString<256> text;
    auto sink = text.sink();
    m.expand(in, sink);
    if (text.view() != want) {
      std::printf("expand \"%.*s\": \"%s\", wanted \"%.*s\"\n", static_cast<int>(in.size()), in.data(),
                  text.c_str(), static_cast<int>(want.size()), want.data());
      assert(false);
    }
  };
  BindManager e;
  expands(e, "save position ({savepos})", "save position (R + d-up)");
  expands(e, "save position ({bind_savepos})", "save position (R + d-up)");
  expands(e, "{advance} a frame, {run} to run", "L a frame, L + L3 to run");
  expands(e, "L: fill   d-left/right: change", "L: fill   d-left/right: change");
  e.set_mask(Command::MenuSelect, btn::A);
  e.set_mask(Command::MenuLeft, btn::Y);
  expands(e, "L: fill   d-left/right: change (L held: by 10)", "A: fill   Y/d-right: change (A held: by 10)");
  expands(e, "L/R and L3 and (L", "L/R and L3 and (A");
  e.set_bind(Command::MenuReturn, *parse_bind("ZL + B"));
  expands(e, "R + d-left: return", "ZL + B: return");
  e.reset_defaults();
  expands(e, "no change", "no change");

  // Recording: let go, then ZL, d-up, let go.
  BindManager r;
  u32 before = 0;
  auto frame = [&](u32 now) {
    r.update(now);
    held = now;
    pressed = now & ~before;
    before = now;
  };
  auto rec = [&]() { return r.record_frame(held, pressed); };
  frame(0);
  frame(btn::L);  // the row chosen with L
  r.start_record(Command::SavePos);
  assert(rec());
  frame(0);
  assert(rec());
  frame(btn::ZL);
  assert(rec());
  frame(btn::ZL | btn::DUp);
  assert(rec());
  assert(!r.active(Command::MenuUp));  // nothing is a command meanwhile
  frame(0);
  assert(rec());  // recorded: asking
  assert(r.record_text().view() == "ZL + d-up");
  assert(format_bind(r.bind(Command::SavePos)).view() == "R + d-up");  // not yet
  frame(btn::A);  // neither keep nor cancel: still asking
  assert(rec());
  frame(0);
  assert(rec());
  core_settings().dirty = false;
  const u32 notices = render::notice_count();
  frame(btn::L);  // select: keep
  assert(!rec());
  assert(format_bind(r.bind(Command::SavePos)).view() == "ZL + d-up");
  assert(!r.is_recording() && core_settings().dirty && render::notice_count() == notices + 1);
  frame(btn::L);
  assert(!r.triggered(Command::MenuSelect));  // the L that kept it doesn't select as well
  frame(0);
  // Cancelled with back: no change.
  frame(btn::L);
  r.start_record(Command::SavePos);
  frame(0);
  rec();
  frame(btn::Y);
  rec();
  frame(0);
  assert(rec());
  frame(btn::B);
  assert(!rec());
  assert(format_bind(r.bind(Command::SavePos)).view() == "ZL + d-up");
  frame(0);
  // Rebinding select itself: confirmed with the old select.
  frame(btn::L);
  r.start_record(Command::MenuSelect);
  frame(0);
  rec();
  frame(btn::A);
  rec();
  frame(0);
  rec();
  frame(btn::L);
  assert(!rec());
  assert(format_bind(r.bind(Command::MenuSelect)).view() == "A");
  r.set_bind(Command::MenuSelect, kCommandMeta[std::to_underlying(Command::MenuSelect)].default_bind);
  frame(0);
  // Holding the chooser unbinds; a needed one stays.
  frame(btn::L);
  r.start_record(Command::Ragdoll);
  for (int i = 0; i < 30 - 1; ++i) {
    frame(btn::L);
    assert(rec());
  }
  frame(btn::L);
  assert(!rec());
  assert(format_bind(r.bind(Command::Ragdoll)).view() == "unbound");
  frame(btn::L);
  r.start_record(Command::MenuSelect);
  for (int i = 0; i < 30; ++i) {
    frame(btn::L);
    rec();
  }
  assert(!r.is_recording() && format_bind(r.bind(Command::MenuSelect)).view() == "L");
  frame(0);
  // Nothing pressed for 6 seconds: given up, kept.
  r.start_record(Command::LoadPos);
  for (int i = 0; i <= 6 * 60 + 1 && rec(); ++i)
    frame(0);
  assert(format_bind(r.bind(Command::LoadPos)).view() == "R + d-down");
  assert(!r.is_recording());

  // Reload map and end cutscene have no buttons of their own: unbound, so nothing pressed is ever
  // them, until they're given some.
  BindManager u;
  assert(format_bind(u.bind(Command::ReloadMap)).view() == "unbound");
  assert(format_bind(u.bind(Command::EndCutscene)).view() == "unbound");
  u.update(0);
  u.update(0xFFFF);  // every button at once
  assert(!u.triggered(Command::ReloadMap) && !u.active(Command::EndCutscene) &&
         !u.held(Command::ReloadMap, 0xFFFF));
  u.update(0);
  u.set_bind(Command::ReloadMap, *parse_bind("ZL + d-left"));
  u.set_bind(Command::EndCutscene, *parse_bind("ZL + d-right"));
  u.update(btn::ZL);
  u.update(btn::ZL | btn::DLeft);
  assert(u.triggered(Command::ReloadMap) && !u.triggered(Command::EndCutscene));
  u.update(0);  // d-left cancelled end cutscene's ZL: it starts again
  u.update(btn::ZL);
  u.update(btn::ZL | btn::DRight);
  assert(u.triggered(Command::EndCutscene) && !u.active(Command::ReloadMap));
  u.update(0);
  expands(u, "{reload_map} / {end_cutscene}", "ZL + d-left / ZL + d-right");

  std::printf("test_binds: all checks passed\n");
  return 0;
}
