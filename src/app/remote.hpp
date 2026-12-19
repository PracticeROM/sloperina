#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>

#include "app/binds.hpp"
#include "app/remote_game.hpp"
#include "app/verb_doc.hpp"
#include "core/fn_ref.hpp"
#include "core/string.hpp"
#include "core/types.hpp"
#include "platform/fs.hpp"

namespace gz::platform {
struct InputArbitrator;
}

namespace gz::app {

// Direct protocol: every line of remote_cmd.txt runs, its results ("<line> ok|err <text>")
// overwrite remote_out.txt once the script is done (an answer longer than
// RemoteController::kDirectShortMax bytes may be written as it comes, the first part replacing
// remote_out.txt and the rest appended), and an answer that long is followed by a line "end". Lines
// that come after the script has ended (a trace going on) are added after the answer and a line "end"
// until the next remote_cmd.txt, run or refused, starts a new file, or a cmd.txt is taken and the
// later ones go to out.txt.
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

// A line that ends later (place, spawn, title): the verb hands this to RemoteController::wait_for
// and its result comes from `step`, called once a game frame before the script's lines run
// (`game_frame` true) and on every call while the line waits (false). `step` returns true once it
// has written the line's result to `out` and `ok`.
struct RemoteWait {
  bool (*step)(bool game_frame, StringSink& out, bool& ok) noexcept = nullptr;
  // Not empty: a hold by the script's own pause ends the line with "<name>: the script holds the
  // game (step or run lets it go)".
  std::string_view held_name{};
};

// A line of docs/REMOTE.md: a script line's name and its text.
struct VerbDocRow {
  std::string_view name;
  VerbDoc doc;
};

// File-driven remote control script runner with per-feature command routing.
//
// A script is kept between frames: "wait <frames>", "wait until <condition>", "talk", "choose",
// "pause", "step", "run" and the verbs that wait (place, spawn, title) leave the rest of the script
// for later frames, and "repeat <n>" / "repeat until <condition>" ... "end" blocks loop. At most
// kLinesPerTick lines run per call so a long script never stalls the game. While frame advance
// holds the game, tick() is called with `held` set: only "step" and "run" let frames through.
class RemoteController {
 public:
  static constexpr usize kScriptMax = 65536;
  static constexpr usize kLineMax = 512;
  static constexpr usize kRepeatDepth = 4;
  static constexpr usize kLinesPerTick = 64;
  static constexpr u32 kPollCalls = 6;  // look for cmd.txt every this many calls (10 times a second)
  // remote_cmd.txt is looked for on every this many looks that find no cmd.txt (once a second idle),
  // so the direct protocol adds one file open a second to cmd.txt's ten.
  static constexpr u32 kDirectPollEvery = 10;
  static constexpr usize kOutMax = 8192;  // the reply buffer
  // The longest direct answer written whole, with no line "end": a first part of a longer one is
  // written once the buffer holds more than this (the reply buffer less the longest line).
  static constexpr usize kDirectShortMax = 7712;

  constexpr RemoteController() noexcept = default;

  // Execute a single command line and append its reply to `out`. Returns whether it worked.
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
  // Whether the line being run was called while frame advance holds the game.
  bool held() const noexcept { return held_; }
  // The line being run ends later, through `w`.
  void wait_for(const RemoteWait& w) noexcept;
  // Frame advance lets the game go, as on "run" (for a line that needs the game running).
  void let_go() noexcept { run_wanted_ = true; }

  // Frame advance's side: a script's "pause" wanting the game held, "step" letting the next frame
  // through, and "run" letting the game go. Each returns true once per request.
  bool take_pause() noexcept;
  bool take_step() noexcept;
  bool take_run() noexcept;
  // A camera tool has the world stopped instead of the game being held: "pause" is done.
  void paused_by_tool() noexcept;

#ifdef GZ_REMOTE_DOCS
  // Every script line, in the order dispatch_line looks the verbs up, with the group it belongs
  // to: "flow", "game", "menu", "debug", or the name of the feature that answers it.
  static void for_each_verb_doc(FnRef<void(std::string_view group, const VerbDocRow&)> fn) noexcept;
#endif

 private:
  struct MemberVerb;
  static std::span<const MemberVerb> controller_verbs() noexcept;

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

  // Returns whether it took a file; what the last script left is written out or dropped first.
  bool poll(platform::IFileSystem& fs) noexcept;
  bool load_direct(platform::IFileSystem& fs) noexcept;
  // A cmd.txt that can't run: its error, then the script's end, under the script's tag.
  void refuse(std::string_view tag, std::string_view text) noexcept;
  // A remote_cmd.txt that can't run: "0 err <text>", the whole of remote_out.txt.
  void refuse_direct(platform::IFileSystem& fs, std::string_view text) noexcept;
  void start_script(usize len) noexcept;
  // The script's next line with something on it, or nullopt at its end.
  std::optional<std::string_view> next_line() noexcept;
  void run_lines(bool held) noexcept;
  void run_line(std::string_view line) noexcept;
  // Whether the line last run is still waiting; emits its result when the wait is over.
  bool waiting(bool held) noexcept;
  void game_frame() noexcept;
  void stop_script() noexcept;
  // Handles "repeat" / "repeat until" / "end"; returns false for any other line.
  bool run_control_line(std::string_view verb, std::string_view args, StringSink& out,
                        bool& ok) noexcept;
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
  bool verb_input(std::string_view args, StringSink& out) noexcept;
  bool verb_status(std::string_view args, StringSink& out) noexcept;
  const char* run_input(std::string_view args) noexcept;
  void input_off() noexcept;
  void press(u32 mask) noexcept;
  void talk_frame() noexcept;
  void choose_frame(i32 state, i32 cursor) noexcept;
  void trace_line() noexcept;
  // "<frame> <tag> <text>" to out.txt (with the direct protocol, the text alone).
  void out_line(std::string_view text) noexcept;
  // The result of the line being run, "<line> ok|err <text>", to out.txt and the log; with
  // "onerr stop" a failure ends the script.
  void result(bool ok, std::string_view text) noexcept;
  // A verb's reply as result lines (see remote_args.hpp).
  void emit_reply(bool ok, std::string_view reply) noexcept;
  void flush(platform::IFileSystem& fs) noexcept;

  std::array<char, kScriptMax> script_{};
  u32 script_len_ = 0;
  u32 cursor_ = 0;
  u32 line_no_ = 0;
  bool running_ = false;
  bool direct_ = false;  // the script came from remote_cmd.txt
  bool stop_on_error_ = false;
  bool stop_now_ = false;
  bool deferred_ = false;  // the line just run gives its result later
  bool stuck_ = false;     // cmd.txt couldn't be deleted: said once, not run again and again
  bool direct_stuck_ = false;  // the same for remote_cmd.txt
  u32 poll_calls_ = 0;
  u32 polls_ = 0;  // looks without cmd.txt since remote_cmd.txt was last looked for
  bool direct_written_ = false;  // remote_out.txt has the direct answer's start: the rest is added
  bool direct_open_ = false;     // the direct script isn't done and written out yet
  bool direct_ended_ = false;    // remote_out.txt has the direct answer's line "end"
  FixedString<24> tag_{};
  std::array<RepeatFrame, kRepeatDepth> repeats_{};
  std::array<remote::Condition, kRepeatDepth> repeat_conds_{};
  u32 repeat_depth_ = 0;

  u32 wait_frames_ = 0;
  remote::Condition until_{};
  i32 until_left_ = 0;
  i32 until_waited_ = 0;
  RemoteWait waiter_{};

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

  u32 input_frames_ = 0;  // > 0: frames the scripted input still lasts; 0: until changed
  bool held_ = false;     // this tick runs while frame advance holds the game
  platform::InputArbitrator* arb_ = nullptr;
  platform::IFileSystem* fs_ = nullptr;

  FixedString<kOutMax> out_{};
};

RemoteController& remote_controller() noexcept;

}  // namespace gz::app
