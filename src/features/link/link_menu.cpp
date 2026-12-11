#include "features/link/link_menu.hpp"

#include <algorithm>
#include <array>
#include <initializer_list>
#include <limits>
#include <optional>
#include <utility>

#include "app/job_queue.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "core/string.hpp"
#include "features/link/age.hpp"
#include "features/link/hsstore.hpp"
#include "features/views/watches.hpp"
#include "platform/log.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"
#include "game/link.hpp"
#include "game/pouch.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

// A bool- or int-typed GameData flag read / written as on-off.
bool read_field(const game::GameData& gd, const field_t& f) noexcept {
  if (f.type == FT_BOOL)
    return gd.get_bool(f.hash).value_or(false);
  if (f.type == FT_INT)
    return gd.get_int(f.hash).value_or(0) != 0;
  return false;
}

void write_field(const game::GameData& gd, const field_t& f, bool on) noexcept {
  if (f.type == FT_BOOL)
    (void)gd.set_bool(f.hash, on);
  else if (f.type == FT_INT)
    gd.set_int(f.hash, on ? 1 : 0);
}

// Owned-state get/set for each generated inventory row type (overloads, so one check row lambda
// fits all of them).
bool owned(const flag_t* fl) noexcept {
  const auto gd = game::active_gamedata();
  return gd.has_value() && read_field(*gd, fl->f[0]);
}

void set_owned(const flag_t* fl, bool next) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  for (const field_t& f : fl->f)
    write_field(*gd, f, next);
  if (fl->acquired)
    (void)gd->set_bool(fl->acquired, next);
  game::pouch_refresh_ui();
}

bool owned(const inv_item_t* it) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd.has_value())
    return false;
  if (it->owned.type == FT_INT || it->owned.type == FT_BOOL)
    return read_field(*gd, it->owned);
  return it->acquired && gd->get_bool(it->acquired).value_or(false);
}

void set_owned(const inv_item_t* it, bool next) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  write_field(*gd, it->owned, next);
  if (it->acquired)
    (void)gd->set_bool(it->acquired, next);
  if (next && it->worn_slot && it->worn_item)
    (void)gd->set_str(it->worn_slot, it->worn_item);
  game::pouch_refresh_ui();
}

bool owned(const bottle_t* b) noexcept {
  const auto gd = game::active_gamedata();
  return gd.has_value() && read_field(*gd, b->own);
}

void set_owned(const bottle_t* b, bool next) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  write_field(*gd, b->own, next);
  if (b->available)
    (void)gd->set_bool(b->available, next);
  game::pouch_refresh_ui();
}

bool owned(const pouch_one_t* po) noexcept { return po->item && game::pouch_stock(po->item) > 0; }

void set_owned(const pouch_one_t* po, bool next) noexcept {
  if (!po->item)
    return;
  if (next)
    (void)game::pouch_add_now(po->item, false);
  else
    (void)game::pouch_remove_now(po->item);
  game::pouch_refresh_ui();
}

// A check row bound to one generated inventory entry.
template <typename T>
app::MenuBuilder& owned_check(app::MenuBuilder& m, std::string_view label, const T* p) noexcept {
  return m.check(label, [p]() noexcept { return owned(p); },
                 [p](bool on) noexcept { set_owned(p, on); });
}

render::GamePic icon_for_label(std::string_view l) noexcept {
  using P = render::GamePic;
  if (l.find("zelda") != std::string_view::npos && l.find("letter") != std::string_view::npos)
    return P::ZeldaLetter;
  struct Rule {
    std::string_view needle;
    P pic;
  };
  static constexpr std::array<Rule, 55> kRules = {{
      {"stick", P::Stick},
      {"nut", P::Nut},
      {"slingshot", P::Slingshot},
      {"boomerang", P::Boomerang},
      {"bean", P::Bean},
      {"bombchu", P::Bombchu},
      {"bomb", P::Bomb},
      {"fire arrow", P::ArrowFire},
      {"arrow fire", P::ArrowFire},
      {"ice arrow", P::ArrowIce},
      {"arrow ice", P::ArrowIce},
      {"light arrow", P::ArrowLight},
      {"arrow light", P::ArrowLight},
      {"bow", P::Bow},
      {"hammer", P::Hammer},
      {"longshot", P::Longshot},
      {"hookshot", P::Hookshot},
      {"din", P::Din},
      {"farore", P::Farore},
      {"nayru", P::Nayru},
      {"ocarina of time", P::OcarinaTime},
      {"ocarina", P::OcarinaFairy},
      {"kokiri sword", P::SwordKokiri},
      {"master sword", P::SwordMaster},
      {"broken", P::SwordBroken},
      {"biggoron", P::SwordBiggoron},
      {"knife", P::SwordGiant},
      {"deku shield", P::ShieldDeku},
      {"hylian shield", P::ShieldHylian},
      {"mirror shield", P::ShieldMirror},
      {"goron tunic", P::TunicGoron},
      {"zora tunic", P::TunicZora},
      {"iron boots", P::BootsIron},
      {"hover boots", P::BootsHover},
      {"lens", P::Lens},
      {"keaton", P::MaskKeaton},
      {"skull mask", P::MaskSkull},
      {"spooky", P::MaskSpooky},
      {"bunny", P::MaskBunny},
      {"goron mask", P::MaskGoron},
      {"zora mask", P::MaskZora},
      {"gerudo mask", P::MaskGerudo},
      {"mask of truth", P::MaskTruth},
      {"weird egg", P::WeirdEgg},
      {"pocket egg", P::PocketEgg},
      {"pocket cucco", P::PocketCucco},
      {"cucco", P::Cucco},
      {"cojiro", P::Cojiro},
      {"mushroom", P::OddMushroom},
      {"odd potion", P::OddPotion},
      {"saw", P::PoacherSaw},
      {"prescription", P::Prescription},
      {"frog", P::EyeballFrog},
      {"eye drops", P::EyeDrops},
      {"claim", P::ClaimCheck},
  }};
  for (const auto& r : kRules) {
    if (l.find(r.needle) != std::string_view::npos)
      return r.pic;
  }
  return P::None;
}

void add_inv_check(app::MenuBuilder& m, const inv_item_t* p,
                   std::string_view override_lbl = {}) {
  owned_check(m, override_lbl.empty() ? std::string_view(p->label) : override_lbl, p);
  if (const auto pic = icon_for_label(p->label); pic != render::GamePic::None)
    m.icon(pic);
}

void add_flag_check(app::MenuBuilder& m, const flag_t* p, std::string_view override_lbl = {},
                    render::GamePic pic = render::GamePic::None) {
  owned_check(m, override_lbl.empty() ? std::string_view(p->label) : override_lbl, p);
  if (pic != render::GamePic::None)
    m.icon(pic);
}

void add_pouch_check(app::MenuBuilder& m, const pouch_one_t* p) {
  owned_check(m, p->label, p);
  if (const auto pic = icon_for_label(p->label); pic != render::GamePic::None)
    m.icon(pic);
}

// Checks for the data_items rows whose label is exactly one of `labels`.
void add_items(app::MenuBuilder& m, std::initializer_list<std::string_view> labels) {
  for (int i = 0; i < data_n_items; ++i) {
    for (const std::string_view l : labels) {
      if (std::string_view(data_items[i].label) == l) {
        add_inv_check(m, &data_items[i]);
        break;
      }
    }
  }
}

// Checks for the data_gear rows whose label contains any of `needles`.
void add_gear(app::MenuBuilder& m, std::initializer_list<std::string_view> needles,
              std::string_view override_lbl = {}) {
  for (int i = 0; i < data_n_gear; ++i) {
    const std::string_view label(data_gear[i].label);
    for (const std::string_view n : needles) {
      if (label.find(n) != std::string_view::npos) {
        add_inv_check(m, &data_gear[i], override_lbl);
        break;
      }
    }
  }
}

template <f32 Vec3::*Axis>
void format_pos_axis(StringSink& out) noexcept {
  if (auto p = game::link_drawn_pos(); p.has_value())
    out.cat(Fixed{(*p).*Axis, 2});
  else
    out.cat("-");
}

// `value` moved by `delta` within [lo, hi]: single steps wrap round; bigger steps stop at the ends
// and wrap only from an end.
i32 stepped(i32 value, int delta, i32 lo, i32 hi) noexcept {
  if (delta == 1 || delta == -1) {
    const i32 v = value + delta;
    return v > hi ? lo : (v < lo ? hi : v);
  }
  if (delta > 0)
    return value >= hi ? lo : std::min(value + delta, hi);
  return value <= lo ? hi : std::max(value + delta, lo);
}

constexpr std::string_view kAdjustFillHint ="d-left/right: adjust   {bind_select}: fill";

void act_reset_js_height() noexcept {
  auto p = game::link_js_height_ptr();
  const bool ok = p.valid() && p.write(std::numeric_limits<f32>::max()).has_value();
  render::post_notice(ok ? "jump height reset to maximum" : "jump height unavailable or read-only");
}

constexpr i32 kQuartersPerHeart = 4;
constexpr i32 kMaxContainers = 20;
constexpr u32 kHoldFrames = 30;
constexpr u32 kHudFrame = 2;
constexpr u32 kMaxHeartsField = 0xFBE01DA1u;  // save field, quarter hearts
constexpr u32 kLifeField = 0x31AB5580u;       // PlayerStatus.Life, quarter hearts
constexpr app::JobKey kContainersJob = app::make_job_key(0x20u, 0);
constinit i32 g_pending_containers = 0;

// Writes Link's max health (and current health above it), the save fields and redraws the HUD,
// once a frame for kHoldFrames frames. args[0]: target in quarter hearts; args[1]: frames Link
// was found on.
app::JobStatus job_containers(app::JobState& st) noexcept {
  const i32 target = static_cast<i32>(st.args[0]);
  const auto hp = game::link_health();
  if (!hp.has_value()) {
    if (st.step == 0)
      platform::log_printf("hearts: Link's health not found; will keep trying for a second");
    return st.step > kHoldFrames ? app::JobStatus::Done : app::JobStatus::Continue;
  }
  const auto gd = game::active_gamedata();
  // -1: field not read
  const i32 field = gd ? gd->get_int(kMaxHeartsField).value_or(-1) : -1;
  const i32 life = gd ? gd->get_int(kLifeField).value_or(-1) : -1;
  if (st.args[1] == 0) {
    platform::log_printf("hearts: containers %d -> %d (save field %d), health %d (save field %d)",
                         hp->max.read().value_or(0) / kQuartersPerHeart, target / kQuartersPerHeart,
                         field, hp->cur.read().value_or(-1), life);
  }
  ++st.args[1];
  (void)hp->max.write(target);
  if (hp->cur.read().value_or(0) > target)
    (void)hp->cur.write(target);
  if (gd && field != target)
    (void)gd->poke_int(kMaxHeartsField, target);
  if (gd && life > target)
    (void)gd->poke_int(kLifeField, target);
  if (st.args[1] == kHudFrame || st.step == kHoldFrames)
    (void)game::hud_refresh_now();
  return st.step >= kHoldFrames ? app::JobStatus::Done : app::JobStatus::Continue;
}

std::optional<i32> containers_now() noexcept {
  if (app::job_queue().is_pending(kContainersJob))
    return g_pending_containers;
  if (auto hp = game::link_health(); hp.has_value())
    if (auto mx = hp->max.read(); mx.has_value())
      return *mx / kQuartersPerHeart;
  return std::nullopt;
}

void set_containers(i32 containers) noexcept {
  containers = std::clamp(containers, 1, kMaxContainers);
  g_pending_containers = containers;
  (void)app::job_queue().submit(kContainersJob, job_containers,
                                {static_cast<u64>(containers * kQuartersPerHeart), 0, 0, 0});
}

// The map as the warps menu names it, with its age.
void format_map(StringSink& out) noexcept {
  const auto map = game::current_map();
  if (map.empty()) {
    out.cat("-");
    return;
  }
  for (const warp_map_t& wm : game::data::warp_maps()) {
    if (map.view() == std::string_view(wm.name)) {
      out.cat(wm.label);
      if (wm.category == WC_CHILD)
        out.cat(" (child)");
      else if (wm.category == WC_ADULT)
        out.cat(" (adult)");
      return;
    }
  }
  out.cat(map.view());
}

void format_worn_name(std::string_view game_name, StringSink& out) noexcept {
  if (game_name.empty()) {
    out.cat("none");
    return;
  }
  struct WornMap {
    std::string_view game;
    std::string_view shown;
  };
  static constexpr WornMap kWornNames[] = {
      {"Weapon_Sword_Kokiri", "kokiri sword"},
      {"Weapon_Sword_Master", "master sword"},
      {"Weapon_Sword_Giant", "giant's knife"},
      {"Weapon_Sword_BrokenGiant", "broken giant's knife"},
      {"Weapon_Sword_Biggoron", "biggoron's sword"},
      {"Weapon_Shield_Deku", "deku shield"},
      {"Weapon_Shield_Hylian", "hylian shield"},
      {"Weapon_Shield_Mirror", "mirror shield"},
      {"Armor_Adult_Goron", "goron tunic"},
      {"Armor_Adult_Zora", "zora tunic"},
      {"Armor_Adult_HeavyBoot", "iron boots"},
      {"Armor_Adult_HoverBoot", "hover boots"},
      {"Item_Ocarina_Fairy", "fairy ocarina"},
      {"Item_Ocarina_Time", "ocarina of time"},
      {"Item_Arrow_Fire", "fire arrow"},
      {"Item_Arrow_Ice", "ice arrow"},
      {"Item_Arrow_Light", "light arrow"},
  };
  for (const auto& w : kWornNames) {
    if (game_name == w.game) {
      out.cat(w.shown);
      return;
    }
  }
  // Fallback name tidier: strip known prefix, split CamelCase/underscores, lowercase.
  static constexpr std::string_view kPrefixes[] = {
      "Weapon_Sword_", "Weapon_Shield_", "Weapon_",
      "Armor_Adult_",  "Armor_Child_",   "Armor_",  "Item_",
  };
  for (const auto p : kPrefixes) {
    if (game_name.size() > p.size() && std::string_view(game_name.data(), p.size()) == p) {
      game_name.remove_prefix(p.size());
      break;
    }
  }
  bool prev_space = true;
  for (usize i = 0; i < game_name.size(); ++i) {
    char c = game_name[i];
    if (c == '_') {
      out.push_back(' ');
      prev_space = true;
    } else if (c >= 'A' && c <= 'Z') {
      if (i > 0 && !prev_space)
        out.push_back(' ');
      out.push_back(static_cast<char>(c + ('a' - 'A')));
      prev_space = false;
    } else {
      out.push_back(c);
      prev_space = (c == ' ');
    }
  }
}

// link > status: health, heart containers and rupees.
void build_status(app::MenuBuilder& sub) noexcept {
  sub.dynamic_value(
         "current health",
         [](StringSink& out) noexcept {
           if (auto hp = game::link_health(); hp.has_value()) {
             const i32 cur = hp->cur.read().value_or(0);
             // Quarter hearts: "3", "3.25", "3.5", "3.75".
             static constexpr std::array<std::string_view, 4> kQuarters = {"", ".25", ".5",
                                                                           ".75"};
             out.cat(cur / 4, kQuarters[static_cast<usize>(cur % 4 + 4) % 4]);
           } else {
             out.cat("-");
           }
         },
         true,
         []() noexcept {
           if (auto hp = game::link_health(); hp.has_value()) {
             const i32 mx = hp->max.read().value_or(12);
             (void)hp->cur.write(mx);
             render::post_notice("health refilled");
           }
         })
      .on_change([](int delta) noexcept {
        if (auto hp = game::link_health(); hp.has_value()) {
          const i32 cur = hp->cur.read().value_or(0);
          const i32 mx = hp->max.read().value_or(12);
          const i32 next = stepped(cur, delta, 0, mx);
          (void)hp->cur.write(next);
        }
      })
      .hint("d-left/right: change by a quarter heart   L: fill");
  sub.dynamic_value(
         "heart containers",
         [](StringSink& out) noexcept {
           if (auto hc = containers_now(); hc.has_value())
             out.cat(*hc);
           else
             out.cat("-");
         },
         true)
      .on_change([](int delta) noexcept {
        if (auto hc = containers_now(); hc.has_value())
          set_containers(stepped(*hc, delta, 1, kMaxContainers));
      });
  sub.dynamic_value(
         "rupees",
         [](StringSink& out) noexcept {
           const auto gd = game::active_gamedata();
           const auto v = gd ? gd->get_int(game::field::kRupees) : std::nullopt;
           if (!v) {
             out.cat("-");
             return;
           }
           out.cat(*v);
           if (auto cap = gd->get_int(game::field::kWalletCap); cap.has_value()) {
             out.cat(" / ", *cap);
           }
         },
         true,
         []() noexcept {
           if (auto gd = game::active_gamedata(); gd.has_value()) {
             if (auto cap = gd->get_int(game::field::kWalletCap); cap.has_value()) {
               gd->set_int(game::field::kRupees, *cap);
               render::post_notice("wallet filled");
             }
           }
         },
         [](int delta) noexcept {
           if (auto gd = game::active_gamedata(); gd.has_value()) {
             const i32 cap = gd->get_int(game::field::kWalletCap).value_or(99);
             const i32 v = stepped(gd->get_int(game::field::kRupees).value_or(0), delta, 0, cap);
             gd->set_int(game::field::kRupees, v);
           }
         });
}

// link > equips: what Link wears in each slot.
void build_equips(app::MenuBuilder& eq) noexcept {
  auto add_slot = [&](std::string_view name, u32 field_hash) {
    eq.dynamic_value(
        name,
        [field_hash](StringSink& out) noexcept {
          if (auto s = game::active_gamedata().and_then(
                  [field_hash](const auto& gd) { return gd.get_str(field_hash); })) {
            format_worn_name(s->view(), out);
          } else {
            out.cat("none");
          }
        },
        false);
  };
  add_slot("sword", game::field::kEquipWeapon);
  add_slot("shield", game::field::kEquipShield);
  add_slot("tunic", game::field::kEquipTunic);
  add_slot("boots", game::field::kEquipBoots);
  add_slot("arrow", game::field::kEquipArrow);
  add_slot("ocarina", game::field::kEquipOcarina);
  eq.back("return");
}

// link: status, equips, and Link's position, age, map and hookshot storage.
void build_link(app::MenuBuilder& link) noexcept {
  link.submenu("status", build_status);
  link.submenu("equips", build_equips);

  link.action("reset jump height", act_reset_js_height)
      .hint("L: set the threshold to maximum once (also {bind_reset_jump})")
      .back("return")
      .heading("position")
      .dynamic_value("x", format_pos_axis<&Vec3::x>)
      .dynamic_value("y", format_pos_axis<&Vec3::y>)
      .dynamic_value("z", format_pos_axis<&Vec3::z>)
      .dynamic_value("jump height",
                     [](StringSink& out) noexcept {
                       auto p = game::link_js_height_ptr();
                       WatchesFeature::format_js_height(p.valid() && p.read() ? std::optional<f32>(*p.read()) : std::nullopt, out);
                     })
      .end_group()
      .dynamic_value("current age",
                     [](StringSink& out) noexcept {
                       const int a = age_feature().current();
                       out.cat(a == kAgeChild ? "child" : (a == kAgeAdult ? "adult" : "-"));
                     })
      .dynamic_value("map", format_map)
      .dynamic_value("hookshot storage",
                     [](StringSink& out) noexcept {
                       if (auto hs = hsstore_feature().read_state(); hs.has_value())
                         out.cat(hs->stored ? "yes" : "no");
                       else
                         out.cat("-");
                     })
      .footer_rows(8);
}

// inventory > items: child, adult and universal items.
void build_items(app::MenuBuilder& items) noexcept {
  items.submenu("child items", [&](app::MenuBuilder& sub) {
    add_items(sub, {"deku sticks", "boomerang", "fairy slingshot", "slingshot", "magic beans",
                    "magic bean"});
    sub.submenu("child trade item", [&](app::MenuBuilder& tr) {
      for (int i = 0; i < data_n_trade_child; ++i)
        add_pouch_check(tr, &data_trade_child[i]);
    });
  });
  items.submenu("adult items", [&](app::MenuBuilder& sub) {
    add_items(sub, {"fairy bow", "bow", "megaton hammer", "hammer", "fire arrow", "arrow fire",
                    "ice arrow", "arrow ice", "light arrow", "arrow light", "hookshot",
                    "longshot"});
    sub.submenu("adult trade item", [&](app::MenuBuilder& tr) {
      for (int i = 0; i < data_n_trade_adult; ++i)
        add_pouch_check(tr, &data_trade_adult[i]);
    });
  });
  items.submenu("universal", [&](app::MenuBuilder& sub) {
    add_items(sub, {"bombs", "bombchus", "deku nuts", "din's fire", "farore's wind",
                    "nayru's love", "ocarina"});
    static constexpr std::string_view kBottleLabels[5] = {
        "bottle a", "bottle b", "bottle c", "bottle d", "bottle e"};
    for (int i = 0; i < 5; ++i)
      owned_check(sub, kBottleLabels[i], &data_bottles[i]).icon(render::GamePic::Bottle);
  });
}

// inventory > ammo.
void build_ammo(app::MenuBuilder& sub) noexcept {
  constexpr std::array<render::GamePic, 7> kAmmoIcons = {
      render::GamePic::Stick, render::GamePic::Nut,     render::GamePic::Seed,
      render::GamePic::Bomb,  render::GamePic::Arrow,   render::GamePic::Bombchu,
      render::GamePic::Bean,
  };
  for (int i = 0; i < data_n_ammo; ++i) {
    const auto* p = &data_ammo[i];
    sub.dynamic_value(
           p->label,
           [p](StringSink& out) noexcept {
             const auto gd = game::active_gamedata();
             out.append_int(gd.has_value() ? gd->get_int(p->count).value_or(0) : 0);
           },
           true,
           [p]() noexcept {
             if (auto gd = game::active_gamedata(); gd.has_value()) {
               const i32 cap = p->cap ? gd->get_int(p->cap).value_or(p->fixed) : p->fixed;
               gd->set_int(p->count, cap > 0 ? cap : 20);
               if (p->acquired)
                 (void)gd->set_bool(p->acquired, true);
               game::pouch_refresh_ui();
             }
           })
        .on_change([p](int delta) noexcept {
          if (auto gd = game::active_gamedata(); gd.has_value()) {
            const i32 cap = p->cap ? gd->get_int(p->cap).value_or(p->fixed) : p->fixed;
            const i32 hi = cap > 0 ? cap : 99;
            const i32 v = stepped(gd->get_int(p->count).value_or(0), delta, 0, hi);
            gd->set_int(p->count, v);
            if (v > 0 && p->acquired)
              (void)gd->set_bool(p->acquired, true);
            game::pouch_refresh_ui();
          }
        })
        .hint(kAdjustFillHint);
    if (i < static_cast<int>(kAmmoIcons.size()))
      sub.icon(kAmmoIcons[static_cast<usize>(i)]);
  }
}

// inventory > equipment items: gear, echo gem and masks.
void build_equipment(app::MenuBuilder& sub) noexcept {
  sub.heading("swords");
  add_gear(sub, {"sword", "knife"});
  sub.heading("shields");
  add_gear(sub, {"shield"});
  sub.heading("tunics");
  add_gear(sub, {"tunic"});
  sub.heading("boots");
  add_gear(sub, {"boots"});
  sub.heading("other");
  add_gear(sub, {"lens"}, "lenses of truth");
  add_flag_check(sub, &data_agony, "echo gem", render::GamePic::Agony);
  sub.submenu("mask slot", [&](app::MenuBuilder& ms) {
        for (int i = 0; i < data_n_masks; ++i)
          add_pouch_check(ms, &data_masks[i]);
      })
      .submenu("amiibo mask", [&](app::MenuBuilder& am) {
        for (int i = 0; i < data_n_amiibo_masks; ++i)
          add_pouch_check(am, &data_amiibo_masks[i]);
      })
      .end_group();
}

// inventory > collection: ocarina and upgrades.
void build_collection(app::MenuBuilder& sub) noexcept {
  sub.heading("quest rewards");
  add_gear(sub, {"ocarina"});
  auto add_upgrade = [&](app::MenuBuilder& target, game::UpgradeKind kind,
                         const game::UpgradeDef* u) {
    target.dynamic_value(
        u->name,
        [kind](StringSink& out) noexcept {
          const auto& def = game::kUpgrades[std::to_underlying(kind)];
          const i32 lvl = game::upgrade_level(kind);
          out.append((lvl >= 0 && lvl < static_cast<i32>(def.n_levels))
                         ? def.level_names[static_cast<usize>(lvl)]
                         : "?");
        },
        true,
        [kind, u]() noexcept {
          const i32 cur = game::upgrade_level(kind);
          const i32 next = (cur + 1) % static_cast<i32>(u->n_levels);
          if (u->capacity_hash) {
            if (auto gd = game::active_gamedata(); gd.has_value())
              gd->set_int(u->capacity_hash, u->capacity[static_cast<usize>(next)]);
          }
          game::pouch_refresh_ui();
        });
  };
  sub.heading("strength upgrades");
  for (usize i = 0; i < game::kUpgrades.size(); ++i) {
    const auto kind = static_cast<game::UpgradeKind>(i);
    const auto* u = &game::kUpgrades[i];
    if (u->name == "strength" || u->name == "gauntlets" || u->name == "bracelet") {
      add_upgrade(sub, kind, u);
      sub.icon(render::GamePic::Gauntlets);
    }
  }
  sub.heading("capacity upgrades");
  static constexpr std::array<std::pair<std::string_view, render::GamePic>, 7> kCapIcons = {{
      {"wallet", render::GamePic::Wallet},
      {"bomb bag", render::GamePic::BombBag},
      {"quiver", render::GamePic::Quiver},
      {"bullet bag", render::GamePic::BulletBag},
      {"stick bag", render::GamePic::StickBag},
      {"nut bag", render::GamePic::NutBag},
      {"scale", render::GamePic::Scale},
  }};
  for (usize i = 0; i < game::kUpgrades.size(); ++i) {
    const auto kind = static_cast<game::UpgradeKind>(i);
    const auto* u = &game::kUpgrades[i];
    if (u->name != "strength" && u->name != "gauntlets" && u->name != "bracelet") {
      add_upgrade(sub, kind, u);
      for (const auto& [name, pic] : kCapIcons) {
        if (u->name == name) {
          sub.icon(pic);
          break;
        }
      }
    }
  }
  sub.heading("fairy upgrades");
  add_flag_check(sub, &data_double_defense, "double defense", render::GamePic::Defense);
  sub.end_group();
}

// inventory > quest items: spiritual stones and medallions.
void build_quest_items(app::MenuBuilder& sub) noexcept {
  sub.heading("spiritual stones");
  for (int i = 0; i < 3 && i < data_n_quest_items; ++i)
    add_flag_check(sub, &data_quest_items[i]);
  sub.heading("medallions");
  for (int i = 3; i < data_n_quest_items; ++i)
    add_flag_check(sub, &data_quest_items[i]);
  sub.end_group();
}

// inventory > songs.
void build_songs(app::MenuBuilder& sub) noexcept {
  sub.heading("normal songs");
  for (int i = 0; i < 7 && i < data_n_songs; ++i)
    add_flag_check(sub, &data_songs[i]);
  sub.heading("warp songs");
  for (int i = 7; i < data_n_songs; ++i)
    add_flag_check(sub, &data_songs[i]);
  sub.end_group();
}

// inventory > dungeon items: each dungeon's items and small keys.
void build_dungeons(app::MenuBuilder& sub) noexcept {
  for (int i = 0; i < data_n_dungeons; ++i) {
    const auto& d = data_dungeons[i];
    sub.submenu(d.label, [&](app::MenuBuilder& dm) {
      for (int k = 0; k < 3; ++k) {
        if (d.items[k].label)
          add_flag_check(dm, &d.items[k]);
      }
      // Attach matching dungeon small keys inside each dungeon's own submenu.
      for (int sk = 0; sk < data_n_small_keys; ++sk) {
        if (std::string_view(data_small_keys[sk].label) == std::string_view(d.label)) {
          const auto* kp = &data_small_keys[sk];
          dm.dynamic_value(
              "small keys",
              [kp](StringSink& out) noexcept {
                out.append_int(game::active_gamedata()
                                   .and_then([kp](const auto& gd) { return gd.get_int(kp->hash); })
                                   .value_or(0));
              },
              true,
              [kp]() noexcept {
                if (auto gd = game::active_gamedata(); gd.has_value())
                  gd->set_int(kp->hash, (gd->get_int(kp->hash).value_or(0) + 1) % 10);
              },
              [kp](int delta) noexcept {
                if (auto gd = game::active_gamedata(); gd.has_value()) {
                  const i32 v = stepped(gd->get_int(kp->hash).value_or(0), delta, 0, 9);
                  gd->set_int(kp->hash, v);
                }
              });
          break;
        }
      }
    });
  }
}

}  // namespace

constinit InventoryFeature g_inventory{};

void InventoryFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("link", build_link);
  root.submenu("inventory", [](app::MenuBuilder& inv) {
    inv.submenu("items", build_items)
        .submenu("ammo", build_ammo)
        .submenu("equipment items", build_equipment)
        .submenu("collection", build_collection)
        .submenu("quest items", build_quest_items)
        .submenu("songs", build_songs)
        .submenu("dungeon items", build_dungeons);
  });
}

bool InventoryFeature::remote_give(std::string_view args, StringSink& out) noexcept {
  if (args.empty()) {
    out.cat("err: give <item_name>\n");
    return true;
  }
  const bool ok = game::pouch_add_now(args, false);
  game::pouch_refresh_ui();
  out.cat(ok ? "give ok\n" : "give refused\n");
  return true;
}

bool InventoryFeature::remote_remove(std::string_view args, StringSink& out) noexcept {
  if (args.empty()) {
    out.cat("err: remove <item_name>\n");
    return true;
  }
  (void)game::pouch_remove_now(args);
  game::pouch_refresh_ui();
  out.cat("remove ok\n");
  return true;
}

// "equip shield <actor>": the shield Link wears, at once; "equip <weapon|sword|tunic|boots> <item>":
// that slot's gear.
bool InventoryFeature::remote_equip(std::string_view args, StringSink& out) noexcept {
  std::string_view rest = args;
  const std::string_view slot = next_token(rest);
  const std::string_view item = next_token(rest);
  if (iequals(slot, "shield")) {
    if (item.empty() || !game::pouch_equip_shield_now(item))
      return app::reply_err(out, "equip: shield <actor name> (Weapon_Shield_Deku, _Hylian, _Mirror), "
                                 "Link's gear found");
    return app::reply_printf(out, true, "equip shield %.*s", app::pf_len(item), item.data());
  }
  u32 hash = 0;
  if (iequals(slot, "weapon") || iequals(slot, "sword"))
    hash = game::field::kEquipWeapon;
  else if (iequals(slot, "tunic"))
    hash = game::field::kEquipTunic;
  else if (iequals(slot, "boots"))
    hash = game::field::kEquipBoots;
  auto gd = game::active_gamedata();
  if (!hash || item.empty() || !gd.has_value() || !gd->set_str(hash, item))
    return app::reply_err(out, "equip: shield <actor name> (Weapon_Shield_Deku, _Hylian, _Mirror), "
                               "Link's gear found");
  game::gear_reapply_now();
  game::pouch_refresh_ui();
  return app::reply_printf(out, true, "equip %.*s %.*s", app::pf_len(slot), slot.data(),
                           app::pf_len(item), item.data());
}

// "button <0..3> [<item>]": an item button's choice, or put an item on it.
bool InventoryFeature::remote_button(std::string_view args, StringSink& out) noexcept {
  std::string_view rest = args;
  const i32 slot = app::parse_int(next_token(rest)).value_or(-1);
  const std::string_view item = next_token(rest);
  u32 was = 0;
  const bool ok = slot >= 0 && game::pouch_button(static_cast<usize>(slot), item, &was);
  return app::reply_printf(out, ok, "button %d: was %#x%s%.*s", slot, was,
                           item.empty() ? "" : ", now ", app::pf_len(item), item.data());
}

std::span<const app::FeatureVerb> InventoryFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{
      app::feature_verb("give", &InventoryFeature::remote_give),
      app::feature_verb("remove", &InventoryFeature::remote_remove),
      app::feature_verb("equip", &InventoryFeature::remote_equip),
      app::feature_verb("button", &InventoryFeature::remote_button)};
  return kVerbs;
}

}  // namespace gz::features
