#pragma once

#include <string_view>

#include "core/math.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "game/actors.hpp"

// Game state read by remote scripts: the conditions of "wait until" / "repeat until" / "while" and
// the per-frame "trace" line.
namespace gz::app::remote {

enum class Until : u8 {
  None,
  Control,
  Dialog,
  NoDialog,
  Choice,
  Event,
  NoEvent,
  Paused,
  Unpaused,
  Map,
  Actor,
  Moved,
  Zr,
  Still,
  Value,
  Wheel,
  Link,
};

// One of Link's own numbers, compared with a number (the readings status shows).
enum class LinkField : u8 {
  X, Y, Z, Facing, Vy, Hs, Hand, Zr, Lock, Ground, Act, Wpn, Frame, Count
};
inline constexpr usize kLinkFieldCount = std::to_underlying(LinkField::Count);
// Eq first so Condition's default op is zero and RemoteController stays in .bss.
enum class Compare : u8 { Eq, Lt, Le, Gt, Ge };

struct Condition {
  Until kind = Until::None;
  FixedString<96> arg{};   // map, actor: the name; value: the menu path
  FixedString<48> want{};  // value: the value wanted
  f32 metres = 0.0f;       // actor: search radius; moved: distance
  Vec3 from{};             // moved: Link's position when the condition was parsed
  i32 still_for = 0;       // still: frames in a row with control and Link at rest
  i32 zr = 0;              // zr: the item wanted on ZR
  LinkField field = LinkField::X;  // Link: which of Link's readings
  Compare op = Compare::Eq;        // Link: how it's compared
  f64 value = 0.0;                 // Link: what it's compared with
};

inline constexpr i32 kUntilDefaultFrames = 1800;
inline constexpr i32 kUntilDefaultRounds = 100;

// "<condition> [within <metres>] [max <n>]"; `max` is set only when given. False if not a condition.
bool parse_condition(std::string_view args, Condition& c, i32& max) noexcept;
// Evaluated once per game frame while waited on (still counts frames).
bool condition_met(Condition& c) noexcept;
// The condition list for a usage error, ending "then max <`max_what`>".
void condition_usage(StringSink& out, std::string_view max_what) noexcept;

// In a map and playing: no menu or load screen, Link's main action not 0.
bool in_play() noexcept;
// Playing with no event, no message window and the game not paused.
bool has_control() noexcept;
bool game_paused() noexcept;

// "t y= vy= hs= x= z= hand= zr= paused= lock= ground= act= wpn=" for this frame. With `full`,
// floating-point readings are in full (9 significant digits), as the game's f32 holds them.
void trace_text(StringSink& out, bool full = false) noexcept;

// "screen= wheel= dialog= msg= event= frame= map= link= x= y= z= facing= vy= hs= hand= zr= lock=
// ground= act= wpn= held= menu= game_paused= warp=", with `held` for held= and `full` as trace.
void status_text(StringSink& out, bool held, bool full = false) noexcept;

// place near / wait until actor / event's starter: how many of the nearest actors are looked
// through, within this many metres.
inline constexpr usize kNearSearch = 64;
inline constexpr f32 kNearRadius = 60.0f;

// The nearest running actor named exactly `name` within `radius` metres, into `out` if given.
bool nearest_named(std::string_view name, f32 radius, game::ActorNear* out = nullptr) noexcept;

}  // namespace gz::app::remote
