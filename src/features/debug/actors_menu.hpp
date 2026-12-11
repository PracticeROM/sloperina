#pragma once

#include <array>

#include "app/feature.hpp"
#include "core/math.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::features {

// debug > actors: browsing the loaded actors (the placer), killing them, and quick spawn: the
// likeliest of each kind, or any enemy, character, object or item the game has a pack for, made
// through the game's create request, placed with the sticks or in front of Link.
class ActorsMenuFeature final : public app::Feature {
 public:
  constexpr ActorsMenuFeature() noexcept = default;

  std::string_view name() const noexcept override { return "actors_menu"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_spawn(std::string_view args, StringSink& out) noexcept;

  // The game's death request for `actor`, or its delete request for one with no death; despawned
  // if it won't die, or is still running 30 frames after its death. Posts what happened; true once
  // it is dying or deleted.
  bool kill(uptr actor) noexcept;
  // Asks the game to make `name` at `at` facing `yaw` (degrees), followed until it is made.
  bool spawn_at(std::string_view name, Vec3 at, f32 yaw) noexcept;
  // Asks the game to make `name` in front of Link, facing him.
  bool spawn_near_link(std::string_view name, bool own_horse = false) noexcept;
  // Starts the placer on `name`; each one placed is the owned horse with `own_horse`.
  bool place(std::string_view name, bool own_horse) noexcept;
  // The game's own spelling of the actor `name` (any case), or empty when the game has none.
  static std::string_view known_actor(std::string_view name) noexcept;

  // 0: placed with the sticks, 1: in front of Link.
  i32 spawn_where = 0;

 private:
  static constexpr usize kKinds = 5;
  static constexpr usize kLists = 5;

  void despawn(uptr actor, std::string_view why) noexcept;
  void death_watch_frame() noexcept;
  bool spawn_request(std::string_view name, Vec3 at, f32 yaw, bool own_horse) noexcept;
  void spawn_named(std::string_view name, bool own_horse) noexcept;
  void remember(uptr actor) noexcept;
  void own_frame() noexcept;
  void spawn_frame() noexcept;
  void remove_spawned() noexcept;
  void fill_kind(usize c) noexcept;
  void fill_list_menu(usize g) noexcept;
  void add_full_list(app::MenuBuilder& b, usize g) noexcept;
  void start_scroll(usize g, int dir) noexcept;

  std::array<u16, kKinds> kind_pages_{0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu, 0xFFFFu};
  u16 equipment_page_ = 0xFFFFu;
  bool placing_own_horse_ = false;
  uptr death_actor_ = 0;
  i32 death_frames_ = 0;
  uptr owning_ = 0;
  uptr calming_ = 0;
  i32 own_left_ = 0;
  i32 calm_left_ = 0;
  u32 scroll_frames_ = 0;
};

extern constinit ActorsMenuFeature g_actors_menu;
inline ActorsMenuFeature& actors_menu_feature() noexcept { return g_actors_menu; }

}  // namespace gz::features
