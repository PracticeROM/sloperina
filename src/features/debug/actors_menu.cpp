#include "features/debug/actors_menu.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>

#include "app/lang.hpp"
#include "app/remote.hpp"
#include "app/remote_args.hpp"
#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "app/ui/menu.hpp"
#include "app/ui/osk.hpp"
#include "core/containers.hpp"
#include "features/debug/menu_keys.hpp"
#include "features/debug/placer.hpp"
#include "features/link/age.hpp"
#include "game/actors.hpp"
#include "game/link.hpp"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"

#include "game/generated/actornames.h"

namespace gz::features {

namespace {

constexpr i32 kDeathWatch = 30;
constexpr f32 kSpawnAhead = 2.0f;
constexpr i32 kSpawnWait = 600;
constexpr usize kSpawnSlots = 8;
constexpr i32 kOwnWait = 120;
constexpr usize kSpawnedMax = 64;
constexpr i32 kCalmFrames = 60;

constexpr usize kFilterMax = 31;
constexpr usize kAllRows = 5;
constexpr usize kMatchMax = 1024;

constexpr std::array<std::string_view, 2> kSpawnWhereNames = {
    {"placed with the sticks", "in front of Link"}};

constexpr std::string_view kSpawnHint =
    "L: the game makes it, placed with the sticks or in front of Link (spawn where)";

struct SpawnSlot {
  FixedString<64> name;
  i32 frames;
  uptr handle;
  bool own_horse;
};

constinit std::array<SpawnSlot, kSpawnSlots> g_spawning{};
constinit FixedVec<uptr, kSpawnedMax> g_spawned{};

struct Common {
  std::string_view label;
  std::string_view child;
  std::string_view adult;  // empty: the same as child
  bool own_horse;
};

constexpr std::array<Common, 11> kAnimals = {{
    {"epona (owned)", "Animal_Epona_Adult", {}, true},
    {"young epona", "Animal_Epona_Child", {}, false},
    {"horse", "Animal_Horse", {}, false},
    {"cucco", "Animal_Cucco", {}, false},
    {"bug", "Animal_Insect", {}, false},
    {"cow", "Animal_Cow", {}, false},
    {"dog", "Animal_Dog_White", {}, false},
    {"cat", "Animal_Cat", {}, false},
    {"frog", "Animal_Frog_Red", {}, false},
    {"butterfly", "Animal_Butterfly", {}, false},
    {"fish", "Animal_Fish_Bass", {}, false},
}};
constexpr std::array<Common, 10> kEnemies = {{
    {"deku baba", "Enemy_Dekubaba", {}, false},
    {"skulltula", "Enemy_Skulltula", {}, false},
    {"keese", "Enemy_Keese", {}, false},
    {"octorok", "Enemy_Octorok", {}, false},
    {"stalchild", "Enemy_Stalchild", {}, false},
    {"wolfos", "Enemy_Wolfos", {}, false},
    {"stalfos", "Enemy_Stalfos", {}, false},
    {"lizalfos", "Enemy_Lizalfos", {}, false},
    {"redead", "Enemy_ReDead", {}, false},
    {"like like", "Enemy_LikeLike", {}, false},
}};
constexpr std::array<Common, 10> kCharacters = {{
    {"saria", "Npc_Kokiri_Saria_Child", "Npc_Kokiri_Saria_Adult", false},
    {"mido", "Npc_Kokiri_Mido_Child", "Npc_Kokiri_Mido_Adult", false},
    {"malon", "Npc_Hylia_Malon_Child", "Npc_Hylia_Malon_Adult", false},
    {"talon", "Npc_Hylia_Talon_Child", "Npc_Hylia_Talon_Adult", false},
    {"zelda", "Npc_Hylia_Zelda_Child", "Npc_Hylia_Zelda_Adult", false},
    {"darunia", "Npc_Goron_Darunia_Child", "Npc_Goron_Darunia_Adult", false},
    {"ruto", "Npc_Zora_Ruto_Child_001", "Npc_Zora_Ruto_Adult_001", false},
    {"impa", "Npc_Hylia_Impa_Child", {}, false},
    {"sheik", "Npc_Hylia_Sheik_Adult", {}, false},
    {"kaepora gaebora", "Npc_Kaepora", {}, false},
}};
constexpr std::array<Common, 10> kObjects = {{
    {"bomb", "Obj_Bomb", {}, false},
    {"bombchu", "Obj_Bombchu", {}, false},
    {"bomb flower", "Obj_BombFlower_A_01", {}, false},
    {"pot", "Obj_Pot_A_01", {}, false},
    {"crate", "Obj_BrokenBox_A_01", {}, false},
    {"push block", "Obj_MovableBox_A_01", {}, false},
    {"liftable rock", "Obj_LiftRock_A_01", {}, false},
    {"sign", "Obj_SignBoard_A_01", {}, false},
    {"hookshot target", "Obj_HookShotTarget_A_01", {}, false},
    {"song of time block", "Obj_SongOfTimeBlock_A_01", {}, false},
}};
constexpr std::array<Common, 9> kPickups = {{
    {"heart", "Obj_Heart", {}, false},
    {"fairy", "Obj_Fairy", {}, false},
    {"green rupee", "Obj_Rupee_Green", {}, false},
    {"red rupee", "Obj_Rupee_Red", {}, false},
    {"deku stick", "Obj_DekuStick", {}, false},
    {"deku nut", "Obj_DekuNut", {}, false},
    {"deku seeds", "Obj_DekuSeed", {}, false},
    {"arrows", "Obj_ArrowBundle_Small", {}, false},
    {"magic jar", "Obj_MagicJar_Large", {}, false},
}};

struct Kind {
  std::string_view title;
  std::span<const Common> list;
  std::string_view note;  // a line under the list, or empty
  i32 all;                // its full list (kFullLists), or -1
  i32 more;               // a submenu of another full list (character equipment), or -1
};

constexpr std::array<Kind, 5> kKindList = {{
    {"animals", kAnimals, {}, -1, -1},
    {"enemies", kEnemies, {}, 0, -1},
    {"characters", kCharacters, "spawns might affect flags/save states/etc", 1, 4},
    {"objects", kObjects, {}, 2, -1},
    {"pickups", kPickups, {}, 3, -1},
}};

// Every actor whose name starts with prefix but not with skip.
struct FullList {
  std::string_view prefix;
  std::string_view skip;
  std::string_view heading;  // above it, or empty (a page of its own)
};

constexpr std::array<FullList, 5> kFullLists = {{
    {"Enemy_", {}, "all enemies"},
    {"Npc_", "Npc_Equipment_", "all characters"},
    {"Obj_", {}, "all objects"},
    {"Item_", {}, "all items"},
    {"Npc_Equipment_", {}, {}},
}};

struct Full {
  FixedString<kFilterMax + 1> filter;
  FixedString<kFilterMax + 24> label;
  FixedVec<u16, kMatchMax> match;
  usize top;
};

constinit std::array<Full, kFullLists.size()> g_full{};

bool in_list(std::string_view name, const FullList& l) noexcept {
  return name.starts_with(l.prefix) && (l.skip.empty() || !name.starts_with(l.skip));
}

void full_match(usize g) noexcept {
  Full& f = g_full[g];
  f.match.clear();
  const auto names = game::data::actor_names_span();
  for (usize i = 0; i < names.size() && !f.match.full(); ++i) {
    const std::string_view name(names[i]);
    if (in_list(name, kFullLists[g]) && icontains(name, f.filter.view()))
      (void)f.match.push_back(static_cast<u16>(i));
  }
  f.top = 0;
  std::array<char, kFilterMax + 24> buf{};
  const int n = std::snprintf(buf.data(), buf.size(), "name has: %s",
                              f.filter.empty() ? "anything" : f.filter.c_str());
  f.label.assign(std::string_view(buf.data(), n > 0 ? static_cast<usize>(n) : 0));
}

usize full_rows(usize g) noexcept { return std::min(g_full[g].match.size(), kAllRows); }

void full_scroll(usize g, int dir) noexcept {
  Full& f = g_full[g];
  const usize most = f.match.size() > kAllRows ? f.match.size() - kAllRows : 0;
  if (dir < 0)
    f.top = f.top > 0 ? f.top - 1 : 0;
  else
    f.top = std::min(f.top + 1, most);
}

// Index into actor_names of row `row` of list `g`'s window, or -1.
int full_index(usize g, usize row) noexcept {
  const usize at = g_full[g].top + row;
  return at < g_full[g].match.size() ? g_full[g].match[at] : -1;
}

// the page each list is on (none until it's built)
constinit std::array<u16, kFullLists.size()> g_full_page = [] {
  std::array<u16, kFullLists.size()> pages{};
  pages.fill(app::MenuBuilder::kNoPage);
  return pages;
}();

// Keeps the window in range, and the scroll bar beside it told where it is.
void full_window(usize g) noexcept {
  Full& f = g_full[g];
  const usize most = f.match.size() > kAllRows ? f.match.size() - kAllRows : 0;
  f.top = std::min(f.top, most);
  if (auto* p = app::menu_system().page(g_full_page[g])) {
    p->inner_items = static_cast<i32>(std::max(f.match.size(), full_rows(g)));
    p->inner_top = static_cast<i32>(f.top);
  }
}

// The line above the names: the arrow up and which show, or (when they all fit) how many.
void format_count(usize g, StringSink& out) noexcept {
  full_window(g);
  const Full& f = g_full[g];
  if (f.match.empty()) {
    app::trf(out, "none with \"%s\" in the name", f.filter.c_str());
  } else if (f.match.size() <= kAllRows) {
    app::trf(out, "%d found", static_cast<int>(f.match.size()));
  } else {
    const usize last = std::min(f.top + kAllRows, f.match.size());
    std::array<char, 40> buf{};
    const int n = std::snprintf(buf.data(), buf.size(), "%c  %d-%d / %d", render::gfx_icon::kUp,
                                static_cast<int>(f.top + 1), static_cast<int>(last),
                                static_cast<int>(f.match.size()));
    if (n > 0)
      out.append({buf.data(), std::min(static_cast<usize>(n), buf.size() - 1)});
  }
}

}  // namespace

constinit ActorsMenuFeature g_actors_menu{};

// --- killing ------------------------------------------------------------------------------------

void ActorsMenuFeature::despawn(uptr actor, std::string_view why) noexcept {
  using R = game::ActorKillResult;
  switch (game::actor_despawn(actor)) {
    case R::Deleted:
      render::post_notice(why);
      break;
    case R::DeleteRefused:
      render::post_notice("the game refused to despawn it");
      break;
    case R::Gone:
      break;
    default:
      render::post_notice("not that one: only enemies, npcs and things");
      break;
  }
}

void ActorsMenuFeature::death_watch_frame() noexcept {
  if (!death_actor_ || --death_frames_ > 0)
    return;
  game::ActorInfo a{};
  if (game::actor_running(death_actor_) && game::actor_read(death_actor_, a)) {
    platform::log_printf("actors: %s still running %d frames after its death request: despawned",
                         a.name.c_str(), kDeathWatch);
    despawn(death_actor_, "despawned (it wouldn't die)");
  }
  death_actor_ = 0;
}

bool ActorsMenuFeature::kill(uptr actor) noexcept {
  using R = game::ActorKillResult;
  const R result = game::actor_kill(actor);
  switch (result) {
    case R::Death:
      render::post_notice("killed");
      death_actor_ = actor;
      death_frames_ = kDeathWatch;
      break;
    case R::DeathRefused:
    case R::NotAllowed:
      despawn(actor, "despawned (it won't die that way)");
      return true;
    case R::Deleted:
      render::post_notice("despawned (it has no death of its own)");
      break;
    case R::DeleteRefused:
      render::post_notice("the game refused to despawn it");
      break;
    case R::Gone:
      render::post_notice("that actor has gone");
      break;
    case R::Unknown:
      render::post_notice("kill: not known for this game version");
      break;
  }
  return result == R::Death || result == R::Deleted;
}

// --- spawning -----------------------------------------------------------------------------------

void ActorsMenuFeature::remember(uptr actor) noexcept {
  game::ActorInfo a{};
  (void)g_spawned.erase_if([&a](uptr p) noexcept { return !game::actor_read(p, a); });
  (void)g_spawned.push_back(actor);
}

bool ActorsMenuFeature::spawn_request(std::string_view name, Vec3 at, f32 yaw,
                                      bool own_horse) noexcept {
  const auto slot = std::ranges::find(g_spawning, 0, &SpawnSlot::frames);
  if (slot == g_spawning.end()) {
    render::post_notice("still waiting for the last ones");
    return false;
  }
  SpawnSlot& s = *slot;
  s.name.assign(name);
  s.own_horse = own_horse;
  u32 result = 0;
  if (!game::actor_spawn_handle(s.name.view(), at, yaw, s.handle, &result)) {
    render::post_noticef("the game refused to make it (%u)", static_cast<unsigned>(result));
    return false;
  }
  s.frames = 1;
  render::post_notice("spawning");
  return true;
}

bool ActorsMenuFeature::spawn_at(std::string_view name, Vec3 at, f32 yaw) noexcept {
  return spawn_request(name, at, yaw, placing_own_horse_);
}

bool ActorsMenuFeature::spawn_near_link(std::string_view name, bool own_horse) noexcept {
  const auto link = game::link_drawn_pos();
  if (!link) {
    render::post_notice("spawn: Link not found");
    return false;
  }
  const auto f = game::link_facing().value_or(game::LinkFacing{0.0, 1.0});
  const Vec3 at{link->x + static_cast<f32>(f.fx) * kSpawnAhead, link->y,
                link->z + static_cast<f32>(f.fz) * kSpawnAhead};
  const f32 yaw =
      std::atan2(static_cast<f32>(f.fx), static_cast<f32>(f.fz)) * (180.0f / kPi) + 180.0f;
  return spawn_request(name, at, yaw, own_horse);
}

bool ActorsMenuFeature::place(std::string_view name, bool own_horse) noexcept {
  placing_own_horse_ = own_horse;
  return placer_feature().start(PlacerMode::Place, name);
}

std::string_view ActorsMenuFeature::known_actor(std::string_view name) noexcept {
  for (const auto& known : game::data::actor_names_span())
    if (iequals(std::string_view(known), name))
      return known;
  return {};
}

void ActorsMenuFeature::spawn_named(std::string_view name, bool own_horse) noexcept {
  if (spawn_where == 0) {
    if (place(name, own_horse))
      app::menu_system().set_open(false);
    return;
  }
  if (spawn_near_link(name, own_horse))
    app::menu_system().set_open(false);
}

// Epona (owned): once she runs, registered as the owned horse and her rodeo bit cleared.
void ActorsMenuFeature::own_frame() noexcept {
  if (calm_left_ > 0) {
    --calm_left_;
    (void)game::actor_calm_horse(calming_);
  }
  if (!own_left_)
    return;
  game::ActorInfo a{};
  if (!game::actor_read(owning_, a)) {
    own_left_ = 0;
    render::post_notice("the horse went before it was yours");
  } else if (game::actor_running(owning_)) {
    own_left_ = 0;
    const bool owned = game::actor_own_horse(owning_);
    (void)game::actor_calm_horse(owning_);
    calming_ = owning_;
    calm_left_ = kCalmFrames;
    render::post_notice(owned ? "spawned: your horse"
                              : "spawned, but the game didn't take it as your horse");
  } else if (--own_left_ == 0) {
    render::post_notice("spawned, but it didn't start in time to be yours");
  }
}

void ActorsMenuFeature::spawn_frame() noexcept {
  own_frame();
  for (SpawnSlot& s : g_spawning) {
    if (!s.frames)
      continue;
    uptr made = 0;
    const auto now = game::actor_spawn_poll(s.handle, made);
    if (now == game::SpawnPollResult::Made) {
      platform::log_printf("actors: %s made after %d frames: %#lx", s.name.c_str(), s.frames,
                           static_cast<unsigned long>(made));
      remember(made);
      s.frames = 0;
      if (s.own_horse) {
        owning_ = made;
        own_left_ = kOwnWait;
      } else {
        render::post_notice("spawned");
      }
    } else if (now == game::SpawnPollResult::Failed) {
      platform::log_printf("actors: %s: the request failed after %d frames", s.name.c_str(),
                           s.frames);
      render::post_notice("the game couldn't make it");
      s.frames = 0;
    } else if (++s.frames > kSpawnWait) {
      game::actor_spawn_cancel(s.handle);
      platform::log_printf("actors: %s not made in %d frames", s.name.c_str(), kSpawnWait);
      render::post_notice("it wasn't made in time");
      s.frames = 0;
    }
  }
}

void ActorsMenuFeature::remove_spawned() noexcept {
  int removed = 0;
  for (const uptr actor : g_spawned)
    removed += game::actor_remove(actor) ? 1 : 0;
  g_spawned.clear();
  calm_left_ = 0;
  own_left_ = 0;
  render::post_noticef("%d removed", removed);
}

void ActorsMenuFeature::on_frame(bool /*menu_open*/) noexcept {
  spawn_frame();
  death_watch_frame();
}

// --- the full lists -----------------------------------------------------------------------------

// Scrolls a row at once, then on with menu select's repeat while it is held.
void ActorsMenuFeature::start_scroll(usize g, int dir) noexcept {
  full_scroll(g, dir);
  app::menu_system().start_edit(
      [this, g, dir](u32 held, u32, u32) noexcept {
        if (!menu_select_held(held))
          return false;
        if (menu_select_repeated())
          full_scroll(g, dir);
        return true;
      },
      dir < 0 ? "L: scroll up the list (held: keeps going)"
              : "L: scroll down the list (held: keeps going)");
}

// The filter, the count (the arrow up), a row for each name in the window and the arrow down.
void ActorsMenuFeature::add_full_list(app::MenuBuilder& b, usize g) noexcept {
  if (!kFullLists[g].heading.empty())
    b.heading(kFullLists[g].heading);
  b.action(g_full[g].label.view(),
           [this, g]() noexcept {
             app::ui::open_text_input("actor name has", g_full[g].filter.view(), kFilterMax,
                                      app::core_settings().system_keyboard, [this, g]() noexcept {
                                        g_full[g].filter.assign(app::ui::osk().text());
                                        full_match(g);
                                        fill_list_menu(g);
                                      });
           })
      .hint("L: type a piece of the name (any case), e.g. wolfos, tsubo, rupee")
      .log_label("");
  g_full_page[g] = b.page_id();
  // only the arrow shows the cursor
  constexpr auto arrow_cursor = [](i16& start, i16& len) noexcept {
    start = 0;
    len = 1;
    return true;
  };
  const bool scrolls = g_full[g].match.size() > kAllRows;
  if (scrolls) {
    b.dynamic_value("", [g](StringSink& out) noexcept { format_count(g, out); }, true,
                    [this, g]() noexcept { start_scroll(g, -1); })
        .cursor(arrow_cursor)
        .indent(2)  // as the names, the scroll bar left of them
        .hint("L: scroll up the list (held: keeps going)");
  } else {
    // the count alone: nothing to scroll
    b.dynamic_value("", [g](StringSink& out) noexcept { format_count(g, out); }).indent(2);
  }
  const auto* page = app::menu_system().page(b.page_id());
  const i32 first = page ? static_cast<i32>(page->items.size()) : 0;
  for (usize row = 0; row < full_rows(g); ++row) {
    b.dynamic_value(
         "",
         [g, row](StringSink& out) noexcept {
           if (const int i = full_index(g, row); i >= 0)
             out.cat(actor_names[i]);
         },
         true,
         [this, g, row]() noexcept {
           if (const int i = full_index(g, row); i >= 0)
             spawn_named(actor_names[i], false);
         })
        .indent(2)  // a level in from name has: room for the scroll bar
        .hint(kSpawnHint)
        .log_label("");
  }
  // the panel kept as wide as the longest name it can show, found or not, so it doesn't change size
  // as the list scrolls or the filter changes
  std::string_view widest{};
  for (const std::string_view name : game::data::actor_names_span()) {
    if (in_list(name, kFullLists[g]) && name.size() > widest.size())
      widest = name;
  }
  b.inner_list(first, static_cast<i32>(full_rows(g)), 0, 0, widest, 2);
  full_window(g);
  if (scrolls) {
    b.dynamic_value("",
                    [](StringSink& out) noexcept {
                      out.push_back(static_cast<char>(render::gfx_icon::kDown));
                    },
                    true, [this, g]() noexcept { start_scroll(g, 1); })
        .cursor(arrow_cursor)
        .indent(2)
        .hint("L: scroll down the list (held: keeps going)");
  }
}

// A kind's page: its picks, character equipment, its full list, return and its note.
void ActorsMenuFeature::fill_kind(usize c) noexcept {
  app::menu_system().rebuild_page(kind_pages_[c], [this, c](app::MenuBuilder& b) noexcept {
    const Kind& k = kKindList[c];
    for (const Common& pick : k.list) {
      const Common* p = &pick;
      b.action(pick.label,
               [this, p]() noexcept {
                 const bool adult = !p->adult.empty() && age_feature().current() == kAgeAdult;
                 spawn_named(adult ? p->adult : p->child, p->own_horse);
               })
          .hint(pick.own_horse ? "L: epona as your own horse, so she can be ridden (placed or in "
                                 "front of Link: spawn where)"
                               : kSpawnHint);
    }
    if (k.more >= 0 && equipment_page_ != app::MenuBuilder::kNoPage) {
      b.submenu_link("character equipment", equipment_page_)
          .hint("the Npc_Equipment_ actors, kept out of all characters below");
    }
    if (k.all >= 0)
      add_full_list(b, static_cast<usize>(k.all));
    b.end_group().back("return");
    if (!k.note.empty())
      b.label(k.note).indent(1);
  });
}

void ActorsMenuFeature::fill_list_menu(usize g) noexcept {
  for (usize c = 0; c < kKindList.size(); ++c) {
    if (kKindList[c].all == static_cast<i32>(g)) {
      fill_kind(c);
      return;
    }
  }
  app::menu_system().rebuild_page(equipment_page_, [this, g](app::MenuBuilder& b) noexcept {
    add_full_list(b, g);
    b.back("return");
  });
}

// --- the menu -----------------------------------------------------------------------------------

void ActorsMenuFeature::on_menu(app::MenuBuilder& root) noexcept {
  for (usize g = 0; g < kFullLists.size(); ++g)
    full_match(g);
  root.submenu("debug", [this](app::MenuBuilder& d) {
    d.submenu("actors", [this](app::MenuBuilder& m) {
      m.action("browse currently loaded actors",
               []() noexcept {
                 if (placer_feature().look(placer_feature().look_kind))
                   app::menu_system().set_open(false);
               })
          .hint("L: the free camera over a beam: d-left/right go from actor to actor, A goes to "
                "one, Y kills or despawns")
          .choice("look at", placer_feature().look_kind, kPlacerKindNames)
          .hint("which actors it steps through to start with (L/R change it while browsing)")
          .indent(2)
          .submenu("quick spawn",
                   [this](app::MenuBuilder& qs) {
                     auto& ms = app::menu_system();
                     equipment_page_ =
                         ms.create_page("character equipment").value_or(app::MenuBuilder::kNoPage);
                     for (usize c = 0; c < kKindList.size(); ++c)
                       qs.submenu(kKindList[c].title, [this, c](app::MenuBuilder& k) {
                         kind_pages_[c] = k.page_id();
                       });
                     for (usize c = 0; c < kKindList.size(); ++c)
                       fill_kind(c);
                     fill_list_menu(kFullLists.size() - 1);
                   })
          .action("remove spawned", [this]() noexcept { remove_spawned(); })
          .hint("L: delete every actor spawned here that's still in this map")
          .choice("spawn where", spawn_where, kSpawnWhereNames)
          .hint("placed: a beam to move with the left stick, the camera on the right, A spawns, Y "
                "kills or despawns, B ends");
      if (auto* p = app::menu_system().page(m.page_id())) {
        for (auto& it : p->items)
          if (it.label == "quick spawn")
            it.hint = "by kind: the likeliest first, then every one the game has with a name "
                      "filter (it loads what it needs)";
      }
    });
    if (auto* p = app::menu_system().page(d.page_id())) {
      for (auto& it : p->items)
        if (it.label == "actors")
          it.hint = "browse the actors loaded in the scene (go to or kill one), or spawn any actor";
    }
  });
}

namespace {

constexpr f64 kRemoteSpawnAhead = 2.0;  // spawn: metres in front of Link unless said
constexpr i32 kRemoteSpawnWait = 600;   // ... frames to wait for it (its pack may have to load)

// spawn: the line waits for the actor made to run.
struct RemoteSpawn {
  std::string_view name{};  // actor_names' own
  i32 frames = 0;
  uptr handle = 0;  // the request's status (the game writes it), then the actor made
  uptr actor = 0;
};
constinit RemoteSpawn g_remote_spawn{};

bool spawn_step(bool game_frame, StringSink& out, bool& ok) noexcept {
  auto& sp = g_remote_spawn;
  if (game_frame) {
    ++sp.frames;
    return false;
  }
  const int len = app::pf_len(sp.name);
  game::ActorInfo a{};
  if (!sp.actor && game::actor_spawn_poll(sp.handle, sp.actor) == game::SpawnPollResult::Failed) {
    ok = app::reply_printf(out, false, "spawn %.*s: the game couldn't make it", len, sp.name.data());
    return true;
  }
  if (sp.actor && game::actor_read(sp.actor, a) && game::actor_running(sp.actor)) {
    ok = app::reply_printf(out, true, "spawn %.*s: made after %d frames", len, sp.name.data(),
                           sp.frames);
    return true;
  }
  if (sp.actor && !game::actor_read(sp.actor, a)) {
    ok = app::reply_printf(out, false, "spawn %.*s: made, but it went at once", len, sp.name.data());
    return true;
  }
  if (sp.frames >= kRemoteSpawnWait) {
    game::actor_spawn_cancel(sp.handle);
    ok = app::reply_printf(out, false, "spawn %.*s: not made after %d frames", len, sp.name.data(),
                           sp.frames);
    return true;
  }
  return false;
}

}  // namespace

// "spawn <actor> [metres]": the game makes that actor that far in front of Link, facing him; the
// line ends when the actor is running. Only the names the game has: a name it has no ActorInfo row
// for would take a template slot for good.
bool ActorsMenuFeature::remote_spawn(std::string_view args, StringSink& out) noexcept {
  std::string_view rest = args;
  const std::string_view name = next_token(rest);
  const std::string_view metres = next_token(rest);
  f64 d = kRemoteSpawnAhead;
  if (!metres.empty()) {
    const auto m = app::parse_decimal(metres);
    if (m)
      d = *m;
  }
  if (name.empty() || (!metres.empty() && !app::parse_decimal(metres)))
    return app::reply_printf(out, false,
                             "spawn: an actor's name (as debug > actors lists it), then metres in "
                             "front of Link (%.0f unless said)",
                             kRemoteSpawnAhead);
  const std::string_view actor = known_actor(name);
  if (actor.empty())
    return app::reply_printf(out, false, "spawn: %.*s isn't one of the %d actors the game has",
                             app::pf_len(name), name.data(), actor_names_count);
  const auto me = game::link_drawn_pos();
  if (!me)
    return app::reply_err(out, "spawn: Link not found");
  const auto f = game::link_facing().value_or(game::LinkFacing{0.0, 1.0});
  const Vec3 at{static_cast<f32>(me->x + f.fx * d), me->y, static_cast<f32>(me->z + f.fz * d)};
  const f32 yaw =
      std::atan2(static_cast<f32>(f.fx), static_cast<f32>(f.fz)) * (180.0f / 3.14159265f) + 180.0f;
  u32 code = 0;
  g_remote_spawn = RemoteSpawn{actor, 0, 0, 0};
  if (!game::actor_spawn_handle(actor, at, yaw, g_remote_spawn.handle, &code))
    return app::reply_printf(out, false, "spawn %.*s: the game refused it (%u)", app::pf_len(actor),
                             actor.data(), code);
  app::remote_controller().wait_for({spawn_step, {}});
  return true;
}

std::span<const app::FeatureVerb> ActorsMenuFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "spawn", &ActorsMenuFeature::remote_spawn, "spawn <actor> [metres]",
          "The game makes that actor that far in front of Link (2 m unless said), facing him, "
          "as **debug > actors > quick spawn** does; the line ends once it's running in the "
          "scene (`ok spawn <actor>: made after <n> frames`), or with `err` if the game "
          "refused it or it didn't appear within 600 frames. Only the names the game has "
          "(those in quick spawn's **all** lists, and the animals), in any case "
          "(`Enemy_Wolfos`).")};
  return kVerbs;
}

}  // namespace gz::features
