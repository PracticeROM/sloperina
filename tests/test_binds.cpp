#include <cassert>
#include <cstdio>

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

  std::printf("test_binds: all checks passed\n");
  return 0;
}
