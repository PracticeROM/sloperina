#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "app/binds.hpp"
#include "app/remote_game.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "platform/fs.hpp"

namespace gz::platform {
struct InputArbitrator;
}

namespace gz::app {

// Direct protocol: every line of remote_cmd.txt runs, results overwrite remote_out.txt.
inline constexpr std::string_view kRemoteCmdPath = platform::sd_path<"remote_cmd.txt">();
inline constexpr std::string_view kRemoteOutPath = platform::sd_path<"remote_out.txt">();
// tools/remote.py protocol: "id <tag>" then lines; results are appended to out.txt as
// "<frame> <tag> <line> ok|err <text>" with "<frame> <tag> end" once the script is done.
inline constexpr std::string_view kToolRemoteDir = platform::sd_path<"remote">();
inline constexpr std::string_view kToolCmdPath = platform::sd_path<"remote/cmd.txt">();
inline constexpr std::string_view kToolOutPath = platform::sd_path<"remote/out.txt">();

// The new state for an on/off feature verb: "on"/"1" -> true, "off"/"0" -> false, "" -> toggled;
// nullopt for anything else.
constexpr std::optional<bool> remote_toggle(std::string_view args, bool current) noexcept {
  args = trim_ascii(args);
  if (args.empty())
    return !current;
  if (iequals(args, "on") || args == "1")
    return true;
  if (iequals(args, "off") || args == "0")
    return false;
  return std::nullopt;
}

// Applies remote_toggle() to `flag` and reports "<name>=on|off" (or a usage error). Returns
// whether `flag` changed.
bool remote_toggle_flag(std::string_view name, std::string_view args, bool& flag,
                        StringSink& out) noexcept;

// File-driven remote control script runner with per-feature command routing.
//
// A script is kept between frames: "wait <frames>", "wait until <condition>", "talk", "choose",
// "pause", "step" and "run" leave the rest of the script for later frames, and "repeat <n>" /
// "repeat until <condition>" ... "end" blocks loop. At most kLinesPerTick lines run per call so a
// long script never stalls the game. While frame advance holds the game, tick() is called with
// `held` set: only "step" and "run" let frames through.
class RemoteController {
 public:
  static constexpr usize kScriptMax = 8192;
  static constexpr usize kRepeatDepth = 4;
  static constexpr usize kLinesPerTick = 64;

  constexpr RemoteController() noexcept = default;

  // Execute a single command line and append output to `out`. Returns true if handled.
  bool dispatch_line(std::string_view line, StringSink& out) noexcept;
  template <usize N>
  bool dispatch_line(std::string_view line, FixedString<N>& out) noexcept {
    auto sink = out.sink();
    return dispatch_line(line, sink);
  }

  // Runs the current script (or polls for a new one). Without `held` this is one game frame:
  // waits count down, "input ... for <n>" expires and talk / trace advance.
  void tick(platform::IFileSystem& fs, platform::InputArbitrator& arb, bool held = false) noexcept;

  bool running() const noexcept { return running_; }

  // Frame advance's side: a script's "pause" wanting the game held, "step" letting the next frame
  // through, and "run" letting the game go. Each returns true once per request.
  bool take_pause() noexcept;
  bool take_step() noexcept;
  bool take_run() noexcept;
  // A camera tool has the world stopped instead of the game being held: "pause" is done.
  void paused_by_tool() noexcept;

 private:
  struct RepeatFrame {
    u32 cursor = 0;
    u32 line_no = 0;
    i32 left = 0;     // repeat: rounds still to go; repeat until: the most rounds
    i32 rounds = 0;   // repeat until: rounds so far
    bool until = false;
  };

  // talk: A through the message windows; choose: the cursor to option `choose`, then A.
  struct Talk {
    bool active = false;
    bool past_choice = false;  // a choice that was up when talk started is still up
    bool choosing = false;     // choose rather than plain talk
    i32 choose = 0;
    i32 left = 0, frames = 0, gap = 0, quiet = 0, messages = 0;
    FixedString<96> msg{};
  };

  bool load_script(platform::IFileSystem& fs) noexcept;
  void run_lines(bool held) noexcept;
  // Whether the line last run is still waiting; emits its result when the wait is over.
  bool waiting(bool held) noexcept;
  void game_frame() noexcept;
  void stop_script() noexcept;
  // Handles "repeat" / "repeat until" / "end"; returns false for any other line.
  bool run_control_line(std::string_view line, StringSink& out, bool& ok) noexcept;
  // The script verbs that wait or change how the script runs; each returns whether it worked.
  bool verb_onerr(std::string_view args, StringSink& out) noexcept;
  bool verb_wait(std::string_view args, StringSink& out) noexcept;
  bool verb_pause(std::string_view args, StringSink& out) noexcept;
  bool verb_step(std::string_view args, StringSink& out) noexcept;
  bool verb_run(std::string_view args, StringSink& out) noexcept;
  bool verb_talk(std::string_view args, StringSink& out) noexcept;
  bool verb_choose(std::string_view args, StringSink& out) noexcept;
  bool verb_trace(std::string_view args, StringSink& out) noexcept;
  bool verb_fire(std::string_view args, StringSink& out) noexcept;
  bool run_input(std::string_view args, StringSink& out) noexcept;
  void press(u32 mask) noexcept;
  void talk_frame() noexcept;
  void choose_frame(i32 state, i32 cursor) noexcept;
  void trace_line() noexcept;
  // Emits a result for the current line; with "onerr stop" a failure ends the script.
  void result(bool ok, std::string_view text) noexcept;
  // Returns whether the result was ok (false if `ok` is or the text starts "err:").
  bool emit_result(u32 line_no, bool ok, std::string_view resp) noexcept;
  // "<frame> <tag> <line_no>", or "<frame> <tag> end" for line_no 0.
  void append_tool_prefix(u32 line_no) noexcept;
  void flush(platform::IFileSystem& fs, bool trace_only) noexcept;

  std::array<char, kScriptMax> script_{};
  u32 script_len_ = 0;
  u32 cursor_ = 0;
  u32 line_no_ = 0;
  bool running_ = false;
  bool tool_mode_ = false;
  bool stop_on_error_ = false;
  bool stop_now_ = false;
  bool deferred_ = false;  // the line just run gives its result later
  FixedString<24> tag_{};
  std::array<RepeatFrame, kRepeatDepth> repeats_{};
  std::array<remote::Condition, kRepeatDepth> repeat_conds_{};
  u32 repeat_depth_ = 0;

  u32 wait_frames_ = 0;
  remote::Condition until_{};
  i32 until_left_ = 0;
  i32 until_waited_ = 0;

  bool pause_wanted_ = false;   // pause: for frame advance to take
  bool pause_waiting_ = false;  // ... and until it holds the game
  i32 steps_left_ = 0;          // step: frames still to let through
  bool stepping_ = false;       // ... and until the game is held again after them
  bool script_held_ = false;    // the game is held by this script's pause or step
  bool run_wanted_ = false;
  bool run_waiting_ = false;
  u32 tool_paused_at_ = 0;  // 1 + the last frame a camera tool had the world stopped, 0 for never

  Talk talk_{};
  i32 trace_left_ = 0;
  std::array<u16, kCommandCount> fire_pending_{};  // fire while held: 1 + frames, on the next frame

  u32 poll_countdown_ = 0;
  u32 input_frames_ = 0;  // > 0: frames the scripted input still lasts; 0: until changed
  bool held_ = false;     // this tick runs while frame advance holds the game
  platform::InputArbitrator* arb_ = nullptr;
  platform::IFileSystem* fs_ = nullptr;

  FixedString<8192> out_{};
};

RemoteController& remote_controller() noexcept;

}  // namespace gz::app
