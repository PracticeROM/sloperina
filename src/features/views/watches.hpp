#pragma once

#include <array>
#include <optional>
#include <string_view>

#include "app/feature.hpp"
#include "core/containers.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "platform/memory.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

// Stable built-in watch IDs (must stay stable for settings.ini persistence).
enum class BuiltinWatch : u8 {
  X = 0,
  Y = 1,
  Z = 2,
  Speed = 3,
  YSpeed = 4,
  Facing = 5,
  Health = 6,
  Rupees = 7,
  Magic = 8,
  Map = 9,
  Age = 10,
  Frame = 11,
  Timer = 12,
  Lag = 13,
  Action = 14,
  OnGround = 15,
  Airwall = 16,
  JsHeight = 17,
  Safety = 18,
  SafetyFlags = 19,
  TimeOfDay = 20,
  DoorClose = 21,
  Drown = 22,
  FadeOut = 23,
  Respawn = 24,
  DrownState = 25,
  RespawnX = 26,
  RespawnY = 27,
  RespawnZ = 28,
  Count = 29,
};

inline constexpr usize kBuiltinWatchCount = static_cast<usize>(BuiltinWatch::Count);
inline constexpr usize kWatchLabelMax = 12;

enum class WatchType : u8 {
  U8 = 0,
  I8,
  U16,
  I16,
  U32,
  I32,
  F32,
  Hex32,
  Hex64,
};

enum class InputDisplayStyle : i32 {
  Off = 0,
  Row = 1,
  Pro = 2,
  Minimal = 3,
};

struct MemoryWatch {
  uptr addr = 0;
  WatchType type = WatchType::U8;  // all-zero defaults keep the watch list in .bss
  FixedString<24> label{};
  bool locked = false;
  u64 locked_raw = 0;
  bool hidden = false;
};

struct BuiltinWatchEntry {
  BuiltinWatch id = BuiltinWatch::X;
  bool enabled = false;
  bool locked = false;
  f64 locked_val = 0.0;
  u32 locked_u32 = 0;
  u8 format = 0;  // 0=default, 1=hex, 2=rad, 3=flags, 4=m:s
  FixedString<kWatchLabelMax + 1> custom_label{};
};

// WatchesFeature's watch lists, kept in a separate all-zero global so they stay in .bss (the
// feature has a vptr, which puts its whole object in .data).
struct WatchesStore {
  std::array<BuiltinWatchEntry, kBuiltinWatchCount> builtins{};
  FixedVec<MemoryWatch, 16> custom{};
};

class WatchesFeature final : public app::Feature {
 public:
  constexpr WatchesFeature() noexcept = default;

  std::string_view name() const noexcept override { return "watches"; }
  void on_init() noexcept override;
  void on_frame(bool menu_open) noexcept override;
  void on_ui_frame(render::CpuUiFrame& ui) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_timer(std::string_view args, StringSink& out) noexcept;
  bool remote_watch(std::string_view args, StringSink& out) noexcept;
  bool remote_watches(std::string_view args, StringSink& out) noexcept;

  // Custom memory watches (host-testable).
  bool add_watch(uptr addr, WatchType type, std::string_view label) noexcept;
  void clear_watches() noexcept { store().custom.clear(); }
  usize watch_count() const noexcept { return store().custom.size(); }
  MemoryWatch* watch_at(usize i) noexcept { return i < store().custom.size() ? &store().custom[i] : nullptr; }
  void apply_locks(platform::IMemory& mem) noexcept;
  static FixedString<48> format_watch(const MemoryWatch& w, platform::IMemory& mem) noexcept;

  // Built-in watches (all 29).
  static std::string_view builtin_default_name(BuiltinWatch id) noexcept;
  bool builtin_enabled(BuiltinWatch id) const noexcept;
  void set_builtin_enabled(BuiltinWatch id, bool on) noexcept;
  void set_builtin_label(BuiltinWatch id, std::string_view label) noexcept;
  std::string_view builtin_label(BuiltinWatch id) const noexcept;
  void set_builtin_locked(BuiltinWatch id, bool on) noexcept;
  bool builtin_locked(BuiltinWatch id) const noexcept;

  // Jumpslash height read/reset via IMemory.
  static std::optional<f32> read_js_height(uptr link_actor, platform::IMemory& mem) noexcept;
  static bool reset_js_height(uptr link_actor, platform::IMemory& mem) noexcept;
  // "Max" for the float maximum (the value after a load or a reset), "N/A" when unread.
  static void format_js_height(std::optional<f32> height, StringSink& out) noexcept;

  // Timer & 60 Hz lag counter.
  void toggle_timer() noexcept { timer_running = !timer_running; }
  void reset_timer() noexcept {
    timer_ticks_ = 0;
    timer_frames_ = 0;
  }
  void reset_lag() noexcept { lag_frames_ = 0; }
  u32 lag_frames() const noexcept { return lag_frames_; }
  u32 timer_frames() const noexcept { return timer_frames_; }

  enum class WatchAttach : u8 {
    Off = 0,
    AboveWatches = 1,
    BelowWatches = 2,
  };

  bool show_hud = true;
  bool show_timer = false;
  bool timer_running = false;
  render::PanelCorner watches_corner = render::PanelCorner::BottomLeft;
  i32 watches_x = 30;
  i32 watches_y = 600;
  bool input_display_show = false;
  bool input_display_bg = true;
  bool input_display_lstick = true;
  bool input_display_rstick = true;
  bool input_display_buttons = true;
  render::InputDisplayStyle input_display_style = render::InputDisplayStyle::Pro;
  render::InputDisplaySize input_display_size = render::InputDisplaySize::Small;
  WatchAttach input_display_attach = WatchAttach::Off;
  render::PanelCorner input_display_corner = render::PanelCorner::BottomLeft;
  i32 input_display_x = 30;
  i32 input_display_y = 800;

 private:
  void ensure_builtins_init() noexcept;
  void load_watch_list(app::SettingsVisitor& v) noexcept;
  void save_watch_list(app::SettingsVisitor& v) noexcept;
  void format_builtin_value(BuiltinWatch id, StringSink& out) const noexcept;

  bool builtins_ready_ = false;

  FixedString<64> map_name_{"?"};
  Vec3 pos_{};
  bool has_pos_ = false;
  f32 h_speed_ = 0.0f;
  f32 y_speed_ = 0.0f;
  f32 facing_deg_ = 0.0f;
  i32 hp_cur_ = 0;
  i32 hp_max_ = 0;
  bool has_hp_ = false;
  i32 rupees_ = 0;
  i32 magic_ = 0;
  bool is_child_ = true;
  u32 game_frame_ = 0;
  u32 timer_frames_ = 0;
  u64 timer_ticks_ = 0;
  u64 last_cntpct_ = 0;
  u32 lag_frames_ = 0;
  f32 js_height_ = 0.0f;
  bool has_js_height_ = false;
  static WatchesStore& store() noexcept;
};

extern constinit WatchesFeature g_watches;
inline WatchesFeature& watches_feature() noexcept { return g_watches; }

}  // namespace gz::features
