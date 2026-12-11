// Host tests for levitation's step and frame logic with a simulated physics record; no game process.
// Ported from the C suite (tests/levitate.c).
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "features/link/levitate.hpp"
#include "platform/input.hpp"

using namespace gz;
using namespace gz::features;

namespace {

constexpr f64 kPhysY = LevitateFeature::kPhysY;

f64 physics[11];   // the physics record
f64 physics2[11];  // a second record, for relocation
uptr motion_record = 0;
alignas(8) unsigned char actor_memory[1024];
Vec3 drawn_pos{};
u32 held = 0, pressed = 0;
i32 stick_x = 0;
bool mapped = true;
bool controller_active = false, controller_available = true;
int controller_moves = 0, controller_restores = 0;
int velocity_resets = 0, distance_resets = 0;
bool on_ground = false;

LevitateFeature& lev = g_levitate;

uptr rec(f64* r) { return reinterpret_cast<uptr>(r); }

bool within(uptr a, usize n, const f64* r) {
  return a >= rec(const_cast<f64*>(r)) && a + n <= rec(const_cast<f64*>(r + 11));
}

// The commands as bound by default: levitate L3, up X, down B, hold the height R3.
u32 cmd_mask(app::Command c) {
  switch (c) {
    case app::Command::Levitate:
      return app::btn::L3;
    case app::Command::Rise:
      return app::btn::X;
    case app::Command::Sink:
      return app::btn::B;
    case app::Command::Hover:
      return app::btn::R3;
    default:
      return 0;
  }
}

const LevitateTestOps kOps{
    .cct_motion_record = []() noexcept { return mapped ? motion_record : uptr{0}; },
    .cct_noclip_begin = []() noexcept { return controller_active = controller_available; },
    .cct_noclip_active = []() noexcept { return controller_active; },
    .cct_noclip_move = [](Vec3) noexcept {
      ++controller_moves;
      return controller_available;
    },
    .cct_noclip_end = []() noexcept {
      if (controller_active)
        ++controller_restores;
      controller_active = false;
    },
    .cct_reset_vertical_velocity = [](uptr) noexcept {
      ++velocity_resets;
      return controller_available;
    },
    .cct_clear_fall_distance = [](uptr) noexcept {
      ++distance_resets;
      return controller_available;
    },
    .cct_on_ground = [](uptr) noexcept {
      return controller_available ? std::optional<bool>(on_ground) : std::nullopt;
    },
    .link_actor = []() noexcept { return reinterpret_cast<uptr>(actor_memory); },
    .link_drawn_pos = []() noexcept { return std::optional<Vec3>(drawn_pos); },
    .link_facing = []() noexcept { return std::optional<Vec2>(Vec2{0.0f, 1.0f}); },
    // camera forward -z, right +x
    .camera_forward = []() noexcept {
      return mapped ? std::optional<Vec2>(Vec2{0.0f, -1.0f}) : std::nullopt;
    },
    .is_mapped = [](uptr a, usize n) noexcept { return mapped && (within(a, n, physics) || within(a, n, physics2)); },
    .cmd_held = [](app::Command c) noexcept {
      const u32 m = cmd_mask(c);
      return m != 0 && (held & m) == m;
    },
    .cmd_pressed = [](app::Command c) noexcept {
      return c == app::Command::Levitate && (pressed & app::btn::L3) != 0;
    },
    .sticks = [](i32& lx, i32& ly) noexcept {
      lx = stick_x;
      ly = 0;
    },
    .tick_now = []() noexcept { return u64{100}; },
    .tick_freq = []() noexcept { return u64{1000}; },
};

void frame() { lev.on_frame(false); }

// Buttons levitation hides from the game after this frame.
u32 hidden() {
  platform::InputArbitrator arb{};
  lev.on_input(arb);
  return arb.hide_from_game;
}

void sync_drawn() {
  drawn_pos = Vec3{static_cast<f32>(physics[0]), static_cast<f32>(physics[1] - kPhysY), static_cast<f32>(physics[2])};
}

void start(bool walls) {
  std::memset(physics, 0, sizeof(physics));
  physics[1] = 100;
  lev.reset_for_test();
  mapped = lev.enabled = lev.active = true;
  controller_active = false;
  controller_available = true;
  controller_moves = controller_restores = 0;
  velocity_resets = distance_resets = 0;
  on_ground = false;
  lev.no_collision = walls;
  lev.speed = 4;
  lev.move_speed = 6;
  held = app::btn::R3;
  pressed = 0;
  stick_x = 0;
  motion_record = rec(physics);
  sync_drawn();
  lev.start_float_for_test(rec(physics), false);
}

void step() {
  sync_drawn();
  lev.step_float_for_test(1.0 / 30.0, false);
}

void test_hover_and_floor() {
  start(true);
  lev.speed = 0;
  held = 0;  // no R3: zero rise must hover by itself
  for (int i = 0; i < 60; ++i) {
    physics[1] -= 0.1;  // simulated gravity
    step();
    assert(physics[1] == 100 && physics[0] == 0 && physics[2] == 0 && lev.vel_y_for_test() == 0);
  }
  stick_x = 32767;
  for (int i = 0; i < 30; ++i) {
    physics[0] -= 0.2;  // wall push-back still bypassed at zero rise
    physics[1] -= 0.1;
    step();
  }
  assert(physics[0] > 5 && physics[1] == 100);
  start(true);
  held = app::btn::X;
  step();
  assert(lev.vel_y_for_test() > 0);
  const f64 rising_height = physics[1];
  lev.speed = 0;
  held = 0;
  step();
  assert(lev.vel_y_for_test() == 0 && physics[1] == rising_height);
  lev.speed = 4;
  held = app::btn::X;
  step();
  assert(lev.vel_y_for_test() > 0 && physics[1] > rising_height);

  for (int walls = 0; walls <= 1; ++walls) {
    start(walls != 0);
    physics[1] += 0.4;  // the game lifts Link out of a floor
    step();
    assert(std::fabs(physics[1] - 100.4) < 1e-9);
    physics[1] -= 0.6;  // gravity between module frames must not sink the hover
    step();
    assert(std::fabs(physics[1] - 100.4) < 1e-9);
    for (int i = 0; i < 30; ++i) {
      physics[1] += 0.05;  // a rising platform / repeated upward floor corrections
      step();
    }
    assert(std::fabs(physics[1] - 101.9) < 1e-9);
  }

  start(true);
  stick_x = 32767;
  for (int i = 0; i < 30; ++i) {
    physics[0] -= 0.2;  // a horizontal wall pushes back
    physics[1] = i % 2 ? lev.pos_y_for_test() - 0.1 : lev.pos_y_for_test() + 0.05;
    step();
  }
  assert(physics[0] > 5 && std::fabs(physics[1] - 100.75) < 1e-9);

  start(false);
  stick_x = 32767;
  lev.set_heading_state_for_test(1, 2, 6, 6);
  physics[0] = -0.2;
  physics[1] = 100.4;
  step();
  assert(std::fabs(physics[0] + 0.2) < 1e-6 && std::fabs(physics[1] - 100.4) < 1e-9);

  start(true);
  held = app::btn::X;  // rise still works above a corrected floor
  physics[1] = 100.4;
  step();
  assert(physics[1] > 100.4);
  const f64 height = physics[1];
  lev.step_float_for_test(1.0 / 30.0, true);
  assert(physics[1] == height);  // the menu stops intentional movement
  lev.drop();
  physics[1] -= 0.5;
  sync_drawn();
  frame();
  assert(physics[1] == height - 0.5);  // stopping levitation restores normal falling

  start(true);
  mapped = false;
  frame();
  assert(!lev.active && !lev.moving_link_for_test() && !lev.record_for_test() && physics[1] == 100);
  start(true);  // a new record/scene starts from its own height, not an old floor
  physics[1] = 20;
  sync_drawn();
  lev.start_float_for_test(rec(physics), false);
  step();
  assert(physics[1] == 20);
  std::puts("PASS: hover, push-back bypass, upward floor corrections, walls only when enabled, rise/hold/menu/drop");
}

void test_release() {
  for (int disable = 0; disable <= 1; ++disable) {
    start(true);
    lev.set_record_for_test(rec(physics), true);
    f32 motion[12];
    for (int i = 0; i < 12; ++i)
      motion[i] = static_cast<f32>(i + 1);
    motion[(0x2C - 24) / 4] = motion[(0x44 - 24) / 4] = -80;
    std::memcpy(reinterpret_cast<char*>(physics) + 24, motion, sizeof(motion));
    unsigned char expected[sizeof(physics)];
    std::memcpy(expected, physics, sizeof(expected));
    std::memset(expected + 0x2C, 0, 4);
    std::memset(expected + 0x44, 0, 4);
    if (disable)
      lev.enabled = false;
    else
      pressed = app::btn::L3;
    frame();
    assert(!lev.active && !lev.moving_link_for_test());
    assert(velocity_resets == 1 && lev.landing_actor_for_test() == kOps.link_actor());
    assert(!std::memcmp(physics, expected, sizeof(expected)));  // no position or horizontal writes
    pressed = 0;
    motion[(0x2C - 24) / 4] = motion[(0x44 - 24) / 4] = -1;
    std::memcpy(reinterpret_cast<char*>(physics) + 24, motion, sizeof(motion));
    physics[1] -= 0.1;  // the next game frame applies gravity
    sync_drawn();
    std::memcpy(expected, physics, sizeof(expected));
    frame();
    assert(!std::memcmp(physics, expected, sizeof(expected)));  // no continued velocity clamp
    assert(velocity_resets == 1);
    for (int i = 0; i < 300; ++i)
      frame();
    assert(lev.landing_actor_for_test() == kOps.link_actor());  // long drops outlast no timer
    on_ground = true;
    for (int i = 0; i < 6; ++i)
      frame();
    assert(!lev.landing_actor_for_test() && velocity_resets == 1);
    const int saved_resets = distance_resets;
    frame();
    assert(distance_resets == saved_resets);  // later ordinary falls are unchanged
  }
  for (int invalid = 0; invalid < 4; ++invalid) {
    start(true);
    lev.set_record_for_test(rec(physics), true);
    if (invalid == 0)
      mapped = false;
    if (invalid == 1)
      drawn_pos.x += 100;  // a stale record after relocation
    if (invalid == 2)
      lev.set_record_for_test(rec(physics), false);
    if (invalid == 3) {  // implausible motion
      const u32 nan = 0x7FC00000;
      std::memcpy(reinterpret_cast<char*>(physics) + 24, &nan, sizeof(nan));
    }
    unsigned char before[sizeof(physics)];
    std::memcpy(before, physics, sizeof(before));
    pressed = app::btn::L3;
    frame();
    assert(!lev.active && !lev.moving_link_for_test() && !std::memcmp(before, physics, sizeof(before)));
  }
  std::puts("PASS: L3 controller reset once, long-drop landing protection, no later clamp; invalid records untouched");
}

void test_vertical_controls() {
  for (int speed = 0; speed <= 4; speed += 4) {
    start(true);
    lev.speed = speed;
    held = app::btn::X;
    step();
    assert(lev.vel_y_for_test() > 0 && physics[1] > 100);
    held = 0;
    f64 height = physics[1];
    step();
    assert(lev.vel_y_for_test() == 0 && physics[1] == height);
    held = app::btn::B;
    stick_x = 32767;
    for (int i = 0; i < 30; ++i) {
      physics[1] = 101;   // the floor keeps trying to push Link up
      physics[0] -= 0.2;  // a simultaneous wall push-back
      step();
    }
    assert(physics[1] < 97 && physics[0] > 5 && lev.vel_y_for_test() < 0);
    held = 0;
    height = physics[1];
    step();
    assert(physics[1] == height && lev.vel_y_for_test() == 0);
    physics[1] += 0.5;  // floor support resumes after releasing B
    step();
    assert(physics[1] == height + 0.5);

    held = app::btn::X;
    step();
    assert(lev.vel_y_for_test() > 0);
    held = app::btn::B;
    step();
    assert(lev.vel_y_for_test() < 0);  // no upward momentum left on reversal
    held = app::btn::X;
    step();
    assert(lev.vel_y_for_test() > 0);
    height = physics[1];
    held = app::btn::X | app::btn::B;
    step();
    assert(lev.vel_y_for_test() == 0 && physics[1] == height);
    held = app::btn::B | app::btn::R3;
    step();
    assert(lev.vel_y_for_test() == 0 && physics[1] == height);
    held = app::btn::B;
    lev.step_float_for_test(1.0 / 30.0, true);
    assert(lev.vel_y_for_test() == 0 && physics[1] == height);
  }
  start(false);
  held = app::btn::B;
  physics[1] = 101;
  step();
  assert(physics[1] > 100.9);  // with collision the floor correction is kept

  start(true);
  lev.set_floating_for_test(false, false);
  held = app::btn::X;
  pressed = app::btn::L3;
  frame();
  assert(lev.active && hidden() == (app::btn::L3 | app::btn::R3 | app::btn::X | app::btn::B));
  frame();  // a second L3 press turns it off
  assert(!lev.active && hidden() == app::btn::L3);
  lev.enabled = false;
  frame();
  assert(hidden() == 0);
  start(true);
  mapped = false;
  frame();
  assert(!lev.active && hidden() == app::btn::L3);
  std::puts("PASS: X/B ascent/descent, hover, reversal, both/hold/menu, floor bypass and button masking");
}

void test_controller_path() {
  start(true);
  held = app::btn::X;
  frame();
  assert(controller_active && controller_moves == 1);
  const f64 height = physics[1];
  physics[1] += 0.5;  // leftover collision corrections are ignored while the controller moves him
  held = 0;
  frame();
  assert(physics[1] == height);
  pressed = app::btn::L3;
  frame();
  assert(!controller_active && controller_restores == 1 && !lev.active);

  start(true);
  frame();
  lev.no_collision = false;
  frame();
  assert(!controller_active && controller_restores == 1);
  start(true);
  controller_available = false;
  frame();
  assert(!lev.active && !controller_active && controller_moves == 0 && physics[1] == 100);
  start(true);
  frame();
  mapped = false;
  frame();
  assert(!lev.active && !controller_active && controller_restores == 1);
  std::puts("PASS: controller move/restore, mode change, invalid controller and record loss");
}

void test_direct_record() {
  start(true);
  lev.set_floating_for_test(false, false);
  lev.set_record_for_test(0, false);
  pressed = 0;
  assert(lev.record_status() == LinkRecordStatus::Ready && lev.record_for_test() == rec(physics) &&
         lev.record_has_motion_for_test());

  lev.set_record_for_test(0, false);
  pressed = app::btn::L3;
  frame();
  assert(lev.active && lev.moving_link_for_test() && lev.record_for_test() == rec(physics) &&
         lev.state_text() == "floating");

  pressed = 0;
  std::memcpy(physics2, physics, sizeof(physics2));
  f64 before[11];
  std::memcpy(before, physics, sizeof(before));
  motion_record = rec(physics2);
  frame();
  assert(!lev.active && !lev.moving_link_for_test() && !controller_active && lev.record_for_test() == rec(physics2));
  assert(!std::memcmp(before, physics, sizeof(before)));

  motion_record = 0;
  assert(lev.record_status() == LinkRecordStatus::None && !lev.record_move(0, 100, 0, 0, 0, 1) &&
         !lev.record_turn(0.1));
  std::puts("PASS: direct record resolution, L3 start without a scan, live relocation, missing record");
}

}  // namespace

int main() {
  lev.set_test_ops(&kOps);
  test_hover_and_floor();
  test_release();
  test_vertical_controls();
  test_controller_path();
  test_direct_record();
  lev.set_test_ops(nullptr);
  std::printf("test_levitate: all checks passed\n");
  return 0;
}
