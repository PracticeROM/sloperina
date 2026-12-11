#include "features/link/link_menu.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <utility>

#include "app/job_queue.hpp"
#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "core/hash.hpp"
#include "core/string.hpp"
#include "features/link/age.hpp"
#include "features/link/hsstore.hpp"
#include "features/views/watches.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"
#include "game/link.hpp"
#include "game/pouch.hpp"
#include "platform/log.hpp"
#include "render/cpu_ui.hpp"

namespace gz::features {

namespace {

using render::GamePic;

constexpr i32 kUnknown = std::numeric_limits<i32>::min();
constexpr u32 kGameFps = 60;

constexpr std::string_view kNumberHint = "d-left/right: change (L held: by 10)";
constexpr std::string_view kNumberFillHint = "d-left/right: change (L held: by 10)   L: fill";
constexpr std::string_view kOptionHint = "d-left/right or L: change";

// --- field helpers ------------------------------------------------------------------------------

// A field of any of the simple types, as a number (a bool is 0 or 1).
std::optional<i32> field_get(const field_t& f) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd.has_value())
    return std::nullopt;
  switch (f.type) {
    case FT_INT:
      return gd->get_int(f.hash);
    case FT_BOOL:
      return gd->get_bool(f.hash).transform([](bool b) { return b ? 1 : 0; });
    case FT_ENUM:
      return gd->get_enum(f.hash).transform([](u32 v) { return static_cast<i32>(v); });
    default:
      return std::nullopt;
  }
}

void field_set(const field_t& f, i32 value) noexcept {
  const auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  switch (f.type) {
    case FT_INT:
      gd->set_int(f.hash, value);
      break;
    case FT_BOOL:
      (void)gd->set_bool(f.hash, value != 0);
      break;
    case FT_ENUM:
      (void)gd->set_enum(f.hash, static_cast<u32>(value));
      break;
    default:
      break;
  }
}

void set_int(u32 hash, i32 value) noexcept {
  if (const auto gd = game::active_gamedata(); gd.has_value())
    gd->set_int(hash, value);
}

void set_bool(u32 hash, bool value) noexcept {
  if (const auto gd = game::active_gamedata(); gd.has_value())
    (void)gd->set_bool(hash, value);
}

std::optional<bool> get_bool(u32 hash) noexcept {
  const auto gd = game::active_gamedata();
  return gd.has_value() ? gd->get_bool(hash) : std::nullopt;
}

std::optional<u32> get_enum(u32 hash) noexcept {
  const auto gd = game::active_gamedata();
  return gd.has_value() ? gd->get_enum(hash) : std::nullopt;
}

// Sets an item's IsGet flag (0: it has none).
void mark_acquired(u32 is_get) noexcept {
  if (is_get)
    set_bool(is_get, true);
}

i32 int_or_unknown(u32 hash) noexcept {
  const auto gd = game::active_gamedata();
  return gd.has_value() ? gd->get_int(hash).value_or(kUnknown) : kUnknown;
}

u32 prefixed_hash(std::string_view prefix, std::string_view item, std::string_view suffix) noexcept {
  FixedString<160> name(prefix);
  name.cat(item, suffix);
  return murmur3(name.view());
}

u32 stock_hash(std::string_view item) noexcept {
  return prefixed_hash("PouchData.", item, ".StockNum");
}
u32 is_get_hash(std::string_view item) noexcept { return prefixed_hash("IsGet.", item, ""); }

// --- queued pouch work (one game call a frame, as the game's own event nodes) -----------------

enum JobKind : u8 { kJobGear = 2, kJobUnequip, kJobRefresh, kJobUpgrade, kJobOcarina };

app::JobKey job_key(JobKind kind, u32 n) noexcept { return app::make_job_key(kind, n); }

constexpr i32 kEquipSlotOcarina = 0xD;  // EquipOcarina

const char* job_item(const app::JobState& st, usize arg) noexcept {
  return reinterpret_cast<const char*>(static_cast<uptr>(st.args[arg]));
}

u64 job_arg(const char* item) noexcept { return static_cast<u64>(reinterpret_cast<uptr>(item)); }

app::JobStatus job_refresh(app::JobState& st) noexcept {
  (void)game::ui_refresh_now(static_cast<u32>(st.args[0]));
  return app::JobStatus::Done;
}

void refresh_screen(u32 vtable_off) noexcept {
  (void)app::job_queue().submit(job_key(kJobRefresh, vtable_off), job_refresh, {vtable_off, 0, 0, 0});
}

void refresh_hud_screen() noexcept {
  if (const auto& env = game::active_env(); env)
    refresh_screen(env.build->vt_hud);
}

// The pouch and PlayerStatus.Equip* are only data: Link's usable gear is created by the game's
// EquipSlot(component, slot) and taken off by the full re-apply once the slot is empty. Only
// ocarinas use this. Steps: 0 change the data, 1 create / take off the gear, 2 tidy up and
// redraw the HUD. args: item, remove.
app::JobStatus job_gear(app::JobState& st) noexcept {
  const char* item = job_item(st, 0);
  const bool remove = st.args[1] != 0;
  const auto gd = game::active_gamedata();
  switch (st.step) {
    case 0: {
      if (gd.has_value()) {
        const auto equipped = gd->get_str(GD_STR_OCARINA);
        if (!remove)
          (void)gd->set_str(GD_STR_OCARINA, item);
        else if (equipped.has_value() && equipped->view() == std::string_view(item))
          (void)gd->set_str(GD_STR_OCARINA, "");
      }
      if (remove)
        (void)game::pouch_remove_now(item);
      else
        (void)game::pouch_add_now(item, false);
      return app::JobStatus::Continue;
    }
    case 1:
      if (remove) {
        const uptr owner = game::link_equip_owner();
        if (!owner) {
          platform::log_printf("%s: owner of Link's equipment not found", item);
          return app::JobStatus::Done;
        }
        game::equip_all_now(owner);
      } else {
        const uptr component = game::link_equip_component();
        if (!component) {
          platform::log_printf("%s: Link's equipment component not found", item);
          return app::JobStatus::Done;
        }
        game::equip_slot_now(component, kEquipSlotOcarina);
      }
      return app::JobStatus::Continue;
    default:
      if (remove)
        set_bool(is_get_hash(item), false);
      (void)game::hud_refresh_now();
      platform::log_printf("%s %s: done", remove ? "remove" : "give", item);
      return app::JobStatus::Done;
  }
}

void pouch_gear(const char* item, bool remove) noexcept {
  (void)app::job_queue().submit(job_key(kJobGear, murmur3(item)), job_gear,
                                {job_arg(item), remove ? 1u : 0u, 0, 0});
}

// --- the ocarina choice ---------------------------------------------------------------------------

enum : i32 { kOcarinaNone, kOcarinaFairy, kOcarinaTime };
constexpr std::array<const char*, 3> kOcarinaItems = {nullptr, "Item_Ocarina_Fairy",
                                                      "Item_Ocarina_Time"};
constexpr std::array<std::string_view, 3> kOcarinaNames = {"none", "fairy ocarina",
                                                           "ocarina of time"};
constinit i32 g_ocarina_wanted = 0;

bool ocarina_busy() noexcept {
  const auto& q = app::job_queue();
  return q.is_pending(job_key(kJobOcarina, 0)) ||
         q.is_pending(job_key(kJobGear, murmur3(kOcarinaItems[kOcarinaFairy]))) ||
         q.is_pending(job_key(kJobGear, murmur3(kOcarinaItems[kOcarinaTime])));
}

i32 pouch_ocarina() noexcept {
  if (ocarina_busy())
    return g_ocarina_wanted;
  if (game::pouch_stock(kOcarinaItems[kOcarinaTime]) > 0)
    return kOcarinaTime;
  return game::pouch_stock(kOcarinaItems[kOcarinaFairy]) > 0 ? kOcarinaFairy : kOcarinaNone;
}

// Decided when it runs (not when chosen), so it starts from what Link holds by then: it queues
// the removal of the other ocarina and then the give, each the full gear sequence.
app::JobStatus job_ocarina(app::JobState& st) noexcept {
  const i32 wanted = static_cast<i32>(st.args[0]);
  for (i32 o = kOcarinaFairy; o <= kOcarinaTime; ++o) {
    if (o != wanted && game::pouch_stock(kOcarinaItems[static_cast<usize>(o)]) > 0)
      pouch_gear(kOcarinaItems[static_cast<usize>(o)], true);
  }
  if (wanted && game::pouch_stock(kOcarinaItems[static_cast<usize>(wanted)]) <= 0)
    pouch_gear(kOcarinaItems[static_cast<usize>(wanted)], false);
  return app::JobStatus::Done;
}

void set_ocarina(i32 choice) noexcept {
  if (choice < kOcarinaNone || choice > kOcarinaTime)
    return;
  // The D-pad (where the ocarina goes) only exists once the Navi tutorial has been seen.
  if (choice > 0)
    set_bool(data_action_guide_navi, true);
  g_ocarina_wanted = choice;
  (void)app::job_queue().submit(job_key(kJobOcarina, 0), job_ocarina,
                                {static_cast<u64>(choice), 0, 0, 0});
}

// --- taking worn gear off -----------------------------------------------------------------------

// Steps: 0 empty the slot and re-apply Link's gear, 1 redraw the HUD. args: slot, item.
app::JobStatus job_unequip(app::JobState& st) noexcept {
  const u32 slot = static_cast<u32>(st.args[0]);
  const char* item = job_item(st, 1);
  if (st.step == 0) {
    const auto gd = game::active_gamedata();
    const auto worn = gd.has_value() ? gd->get_str(slot) : std::nullopt;
    if (!worn.has_value() || worn->view() != std::string_view(item))
      return app::JobStatus::Done;
    (void)gd->set_str(slot, "");
    const uptr owner = game::link_equip_owner();
    if (!owner)
      return app::JobStatus::Done;
    game::equip_all_now(owner);
    return app::JobStatus::Continue;
  }
  (void)game::hud_refresh_now();
  return app::JobStatus::Done;
}

void pouch_unequip(u32 str_slot, const char* item) noexcept {
  (void)app::job_queue().submit(job_key(kJobUnequip, murmur3(item)), job_unequip,
                                {str_slot, job_arg(item), 0, 0});
}

// --- item buttons -------------------------------------------------------------------------------

// The item wheel keeps its own copy of the buttons and writes it back when it closes, so a clear
// is repeated for a while.
constexpr u32 kButtonWatchFrames = 120 * kGameFps;
struct ButtonWatch {
  u32 choice = 0;  // murmur3 of the choice to keep off the buttons; 0 = unused
  u32 until = 0;   // game frame counter
};
constinit std::array<ButtonWatch, 8> g_button_watch{};

void pouch_clear_buttons(const char* choice) noexcept {
  const u32 hash = murmur3(choice);
  isize free_slot = -1;  // the watch for this choice if there is one, else the first unused one
  for (usize i = 0; i < g_button_watch.size(); ++i) {
    if (g_button_watch[i].choice == hash)
      free_slot = static_cast<isize>(i);
    else if (!g_button_watch[i].choice && free_slot < 0)
      free_slot = static_cast<isize>(i);
  }
  if (free_slot >= 0) {
    g_button_watch[static_cast<usize>(free_slot)] = {hash,
                                                     game::frame_counter() + kButtonWatchFrames};
  }
}

void pouch_clear_buttons_cancel(const char* choice) noexcept {
  const u32 hash = murmur3(choice);
  for (auto& w : g_button_watch) {
    if (w.choice == hash)
      w.choice = 0;
  }
}

void pouch_frame() noexcept {
  const u32 now = game::frame_counter();
  constexpr u32 kEmpty = "Empty"_mmh3;
  bool changed = false;
  for (auto& w : g_button_watch) {
    if (!w.choice)
      continue;
    if (static_cast<i32>(now - w.until) > 0) {
      w.choice = 0;
      continue;
    }
    for (const u32 slot : game::kButtonSlotHashes) {
      if (get_enum(slot) == w.choice) {
        if (const auto gd = game::active_gamedata(); gd.has_value())
          (void)gd->set_enum(slot, kEmpty);
        changed = true;
      }
    }
  }
  if (changed)
    refresh_hud_screen();
}

// Every item button holding one of `old_items` (their button names' hashes) gets `replacement`.
// True if any did.
bool replace_on_item_buttons(std::span<const u32> old_items, u32 replacement) noexcept {
  bool changed = false;
  for (const u32 slot : game::kButtonSlotHashes) {
    for (const u32 old : old_items) {
      if (get_enum(slot) == old) {
        if (const auto gd = game::active_gamedata(); gd.has_value())
          (void)gd->set_enum(slot, replacement);
        changed = true;
      }
    }
  }
  return changed;
}

// --- upgrades -------------------------------------------------------------------------------------

constexpr usize kUpgradeCount = static_cast<usize>(game::UpgradeKind::Count);
constinit std::array<i32, kUpgradeCount> g_pending_level{};

app::JobKey upgrade_key(game::UpgradeKind u) noexcept {
  return job_key(kJobUpgrade, std::to_underlying(u));
}

// The level last asked for if still queued, else the pouch's.
i32 upgrade_now(game::UpgradeKind u) noexcept {
  if (app::job_queue().is_pending(upgrade_key(u)))
    return g_pending_level[std::to_underlying(u)];
  return game::upgrade_level(u);
}

// Removes the upgrade's other items, then adds the missing ones, one per frame; then writes the
// capacity and redraws the HUD. args: upgrade, level, the item counter (two passes: remove, add).
app::JobStatus job_upgrade(app::JobState& st) noexcept {
  const auto upgrade = static_cast<game::UpgradeKind>(st.args[0]);
  const usize level = static_cast<usize>(st.args[1]);
  const auto& def = game::kUpgrades[std::to_underlying(upgrade)];
  std::array<std::string_view, 8> items{};
  const usize n_items = game::upgrade_pouch_items(upgrade, items);
  while (st.args[2] < 2 * n_items) {
    const usize k = static_cast<usize>(st.args[2]++);
    const bool removing_pass = k < n_items;
    const std::string_view item = items[k % n_items];
    const bool wanted = game::upgrade_level_has(upgrade, level, item);
    const i32 stock = game::pouch_stock(item);
    if (removing_pass && !wanted && stock > 0) {
      (void)game::pouch_remove_now(item);
      set_bool(is_get_hash(item), false);
      return app::JobStatus::Continue;
    }
    if (!removing_pass && wanted && stock == 0) {
      (void)game::pouch_add_now(item, false);
      return app::JobStatus::Continue;
    }
  }
  if (def.capacity_hash)
    set_int(def.capacity_hash, def.capacity[level]);
  (void)game::hud_refresh_now();
  platform::log_printf("%.*s = %.*s", static_cast<int>(def.name.size()), def.name.data(),
                       static_cast<int>(def.level_names[level].size()),
                       def.level_names[level].data());
  return app::JobStatus::Done;
}

void upgrade_set(game::UpgradeKind u, i32 level) noexcept {
  const usize idx = std::to_underlying(u);
  if (idx >= kUpgradeCount || level < 0 || level >= static_cast<i32>(game::kUpgrades[idx].n_levels))
    return;
  g_pending_level[idx] = level;
  (void)app::job_queue().submit(upgrade_key(u), job_upgrade,
                                {static_cast<u64>(idx), static_cast<u64>(level), 0, 0});
}

// Link/Abilities/Strength (None, Low, Middle, High): the best of the bracelet and the gauntlets.
void write_strength(i32 bracelet, i32 gauntlets) noexcept {
  const i32 strength = gauntlets > 0 ? 1 + gauntlets : (bracelet > 0 ? 1 : 0);
  if (const auto gd = game::active_gamedata(); gd.has_value())
    (void)gd->set_enum(data_strength.hash, data_strength_values[strength]);
}

void set_upgrade(game::UpgradeKind u, i32 level) noexcept {
  upgrade_set(u, level);
  // the ability fields the game's own upgrades write (level < 3: within the data tables)
  if (u == game::UpgradeKind::Gauntlets && level < 3) {
    write_strength(upgrade_now(game::UpgradeKind::Bracelet), level);
  } else if (u == game::UpgradeKind::Scale && level < 3 && level >= 0) {
    if (const auto gd = game::active_gamedata(); gd.has_value())
      (void)gd->set_float(data_diving_depth.hash, data_scale_depths[level]);
  }
}

// --- number rows ----------------------------------------------------------------------------------

// A number row reads the game through get (kUnknown when it can't) into `value`, which its menu
// row is bound to; the row's maximum and shown text follow the game each frame.
struct NumberRow {
  i32 (*get)(const void* data) noexcept = nullptr;
  void (*set)(const void* data, i32 value) noexcept = nullptr;
  i32 (*max)(const void* data) noexcept = nullptr;  // nullptr: no maximum
  void (*fill)(const void* data) noexcept = nullptr;
  void (*text)(i32 value, StringSink& out) noexcept = nullptr;  // nullptr: the number
  const void* data = nullptr;
  i32 min = 0;
  i32 value = 0;
  bool known = false;
  u16 page = 0;
  u16 index = 0;
};

constinit std::array<NumberRow, 32> g_numbers{};
constinit usize g_n_numbers = 0;

void unknown_text(i32, StringSink& out) noexcept { out.cat("-"); }

void refresh_number(NumberRow& r) noexcept {
  const i32 v = r.get(r.data);
  r.known = v != kUnknown;
  r.value = r.known ? v : r.min;
  app::MenuPage* p = app::menu_system().page(r.page);
  if (!p || r.index >= p->items.size())
    return;
  auto* ir = std::get_if<app::IntRangeData>(&p->items[r.index].data);
  if (!ir || ir->ptr != &r.value)
    return;
  const i32 mx = r.max ? r.max(r.data) : kUnknown;
  ir->max_val = mx != kUnknown ? mx : std::numeric_limits<i32>::max();
  ir->wrap = mx != kUnknown;
  ir->format = r.known ? r.text : unknown_text;
}

void refresh_numbers() noexcept {
  for (usize i = 0; i < g_n_numbers; ++i)
    refresh_number(g_numbers[i]);
}

app::MenuBuilder& add_number(app::MenuBuilder& m, std::string_view label, const NumberRow& spec) noexcept {
  if (g_n_numbers >= g_numbers.size())
    return m;
  app::MenuPage* p = app::menu_system().page(m.page_id());
  if (!p)
    return m;
  NumberRow* r = &g_numbers[g_n_numbers++];
  *r = spec;
  r->page = m.page_id();
  r->index = static_cast<u16>(p->items.size());
  m.int_range(label, r->value, r->min, std::numeric_limits<i32>::max(), 1, [r]() noexcept {
    if (r->known)
      r->set(r->data, r->value);
    refresh_number(*r);
  });
  if (r->fill) {
    m.on_fill([r]() noexcept {
      if (r->known)
        r->fill(r->data);
      refresh_number(*r);
    });
  }
  m.hint(r->fill ? kNumberFillHint : kNumberHint);
  refresh_number(*r);
  return m;
}

// --- pictures -------------------------------------------------------------------------------------

struct LabelPic {
  std::string_view label;
  GamePic pic;
};

constexpr std::array<LabelPic, 62> kItemPictures = {{
    {"energy", GamePic::Heart},
    {"rupees", GamePic::Rupee},
    {"magic", GamePic::PotionGreen},
    {"magic meter", GamePic::Magic},
    {"deku sticks", GamePic::Stick},
    {"deku nuts", GamePic::Nut},
    {"deku seeds", GamePic::Seed},
    {"bombs", GamePic::Bomb},
    {"arrows", GamePic::Arrow},
    {"bombchus", GamePic::Bombchu},
    {"magic beans", GamePic::Bean},
    {"boomerang", GamePic::Boomerang},
    {"fairy slingshot", GamePic::Slingshot},
    {"fairy bow", GamePic::Bow},
    {"megaton hammer", GamePic::Hammer},
    {"fire arrow", GamePic::ArrowFire},
    {"ice arrow", GamePic::ArrowIce},
    {"light arrow", GamePic::ArrowLight},
    {"hookshot", GamePic::Hookshot},
    {"din's fire", GamePic::Din},
    {"farore's wind", GamePic::Farore},
    {"nayru's love", GamePic::Nayru},
    {"ocarina", GamePic::OcarinaTime},
    {"fairy ocarina", GamePic::OcarinaFairy},
    {"ocarina of time", GamePic::OcarinaTime},
    {"bottle a", GamePic::Bottle},
    {"bottle b", GamePic::Bottle},
    {"bottle c", GamePic::Bottle},
    {"bottle d", GamePic::Bottle},
    {"bottle e", GamePic::Bottle},
    {"kokiri sword", GamePic::SwordKokiri},
    {"master sword", GamePic::SwordMaster},
    {"big sword", GamePic::SwordGiant},
    {"deku shield", GamePic::ShieldDeku},
    {"hylian shield", GamePic::ShieldHylian},
    {"mirror shield", GamePic::ShieldMirror},
    {"goron tunic", GamePic::TunicGoron},
    {"zora tunic", GamePic::TunicZora},
    {"iron boots", GamePic::BootsIron},
    {"hover boots", GamePic::BootsHover},
    {"lenses of truth", GamePic::Lens},
    {"echo gem", GamePic::Agony},
    {"gerudo card", GamePic::GerudoCard},
    {"double defense", GamePic::Defense},
    {"goron's bracelet", GamePic::Bracelet},
    {"gauntlets", GamePic::Gauntlets},
    {"scale", GamePic::Scale},
    {"skulltulas", GamePic::Skulltula},
    {"deku stick bag", GamePic::StickBag},
    {"deku nut bag", GamePic::NutBag},
    {"deku seed bag", GamePic::BulletBag},
    {"bomb bag", GamePic::BombBag},
    {"quiver", GamePic::Quiver},
    {"wallet", GamePic::Wallet},
    {"business scrub seed", GamePic::ScrubSeed},
    {"business scrub seeds", GamePic::ScrubSeed},
    {"mask slot", GamePic::MaskKeaton},
    {"amiibo mask", GamePic::MaskFairyKid},
    {"child trade item", GamePic::WeirdEgg},
    {"adult trade item", GamePic::PocketEgg},
    {"", GamePic::None},
    {"", GamePic::None},
}};

// The game's picture of the row just added, by its label (the game's style).
app::MenuBuilder& picture(app::MenuBuilder& m, std::string_view label) noexcept {
  for (const auto& lp : kItemPictures) {
    if (!lp.label.empty() && lp.label == label)
      return m.icon(lp.pic);
  }
  return m;
}

// The options whose picture is the chosen item's ("none" shows the first, or nothing where it is
// GamePic::None).
constexpr std::array<GamePic, 3> kOcarinaPictures = {GamePic::OcarinaFairy, GamePic::OcarinaFairy,
                                                     GamePic::OcarinaTime};
constexpr std::array<GamePic, 3> kHookshotPictures = {GamePic::Hookshot, GamePic::Hookshot,
                                                      GamePic::Longshot};
constexpr std::array<GamePic, 4> kBigSwordPictures = {GamePic::SwordGiant, GamePic::SwordGiant,
                                                      GamePic::SwordBroken, GamePic::SwordBiggoron};
constexpr std::array<GamePic, 3> kGauntletPictures = {GamePic::Gauntlets, GamePic::Gauntlets,
                                                      GamePic::GauntletsGold};
constexpr std::array<GamePic, 3> kScalePictures = {GamePic::Scale, GamePic::Scale,
                                                   GamePic::ScaleGold};
constexpr std::array<GamePic, 3> kMagicPictures = {GamePic::Magic, GamePic::Magic,
                                                   GamePic::MagicDouble};
// data_masks' and data_amiibo_masks' order
constexpr std::array<GamePic, 9> kMaskPictures = {
    GamePic::None,      GamePic::MaskKeaton, GamePic::MaskSkull,  GamePic::MaskSpooky,
    GamePic::MaskBunny, GamePic::MaskGoron,  GamePic::MaskZora,   GamePic::MaskGerudo,
    GamePic::MaskTruth};
constexpr std::array<GamePic, 3> kAmiiboMaskPictures = {GamePic::None, GamePic::MaskFairyKid,
                                                        GamePic::MaskPrincess};

struct ItemPic {
  std::string_view item;
  GamePic pic;
};
constexpr std::array<ItemPic, 14> kTradeItemPictures = {{
    {"Item_WeirdEgg", GamePic::WeirdEgg},
    {"Item_AlarmCucco", GamePic::Cucco},
    {"Item_ZeldaLetter", GamePic::ZeldaLetter},
    {"Item_PocketEgg", GamePic::PocketEgg},
    {"Item_PocketCucco", GamePic::PocketCucco},
    {"Item_CojiroCucco", GamePic::Cojiro},
    {"Item_OddMushroom", GamePic::OddMushroom},
    {"Item_OddPowder", GamePic::OddPotion},
    {"Item_PoacherSaw", GamePic::PoacherSaw},
    {"Item_BrokenSword", GamePic::BrokenSword},
    {"Item_Prescription", GamePic::Prescription},
    {"Item_EyeballFrog", GamePic::EyeballFrog},
    {"Item_EyeDrop", GamePic::EyeDrops},
    {"Item_ClaimCheck", GamePic::ClaimCheck},
}};

constexpr std::array<LabelPic, 13> kBottleContentPictures = {{
    {"empty", GamePic::Bottle},
    {"red potion", GamePic::BottleRedPotion},
    {"green potion", GamePic::PotionGreen},
    {"blue potion", GamePic::BottleBluePotion},
    {"blue fire", GamePic::BottleBlueFire},
    {"fish", GamePic::BottleFish},
    {"letter", GamePic::BottleLetter},
    {"big poe", GamePic::BottleBigPoe},
    {"poe", GamePic::BottlePoe},
    {"bug", GamePic::BottleBug},
    {"fairy", GamePic::BottleFairy},
    {"max milk", GamePic::BottleMilk},
    {"half milk", GamePic::BottleHalfMilk},
}};

// --- inventory: owned items and gear --------------------------------------------------------------

bool get_owned(const inv_item_t* item) noexcept {
  const auto v = field_get(item->owned);
  return v.has_value() && *v > 0;
}

// Ticked: owned + acquired (the item screen needs both). Unticked: also taken off Link if he wears
// it, and off the item buttons.
void set_owned(const inv_item_t* item, bool on) noexcept {
  field_set(item->owned, on ? 1 : 0);
  if (on) {
    mark_acquired(item->acquired);
    if (item->button)
      pouch_clear_buttons_cancel(item->button);
  } else {
    if (item->worn_slot)
      pouch_unequip(item->worn_slot, item->worn_item);
    if (item->button)
      pouch_clear_buttons(item->button);
  }
}

// The business scrub seed: one in the pouch, StockNum 1 and IsGet, as a trade item.
constexpr std::string_view kScrubSeed = "Item_ScrubBusinessSeed";

// The Stone of Agony is a pouch item here, Item_AgonyStone, held like the lens: its pouch stock
// and IsGet (the "Stone of Agony equipped" flag did nothing).
const inv_item_t* agony_stone() noexcept {
  static constexpr inv_item_t kAgony = {{}, IK_OWNED, {0xF3B14CE2u, FT_INT}, 0xDD587ED8u, {}, 0, {}};
  return &kAgony;
}

// Trade slots and masks: one item at a time; trading switches an item button holding the old one.
// Choice 0 is "none".
constexpr usize kMaxChoices = 16;
struct TradeSlot {
  const pouch_one_t* items = nullptr;
  i32 n = 0;
  std::array<std::string_view, kMaxChoices> names{};
  std::array<GamePic, kMaxChoices> pictures{};
};
enum : usize { kSlotChildTrade, kSlotAdultTrade, kSlotMasks, kSlotAmiibo, kSlotCount };
constinit std::array<TradeSlot, kSlotCount> g_slots{};

i32 get_trade(const TradeSlot* s) noexcept {
  for (i32 i = 0; i < s->n; ++i) {
    if (int_or_unknown(stock_hash(s->items[i].item)) > 0)
      return i + 1;
  }
  return 0;
}

void set_trade(const TradeSlot* s, i32 choice) noexcept {
  std::array<u32, kMaxChoices> old_buttons{};
  usize n_old = 0;
  for (i32 i = 0; i < s->n; ++i) {
    const pouch_one_t& it = s->items[i];
    const i32 stock = int_or_unknown(stock_hash(it.item));
    if (i + 1 != choice && stock != kUnknown && stock > 0) {
      set_int(stock_hash(it.item), 0);
      set_bool(is_get_hash(it.item), false);
      if (it.button && n_old < old_buttons.size())
        old_buttons[n_old++] = murmur3(std::string_view(it.button));
    }
  }
  const pouch_one_t* chosen = choice > 0 && choice <= s->n ? &s->items[choice - 1] : nullptr;
  if (chosen) {
    set_int(stock_hash(chosen->item), 1);
    set_bool(is_get_hash(chosen->item), true);
  }
  const u32 replacement =
      murmur3(chosen && chosen->button ? std::string_view(chosen->button) : "Empty");
  if (n_old && replace_on_item_buttons({old_buttons.data(), n_old}, replacement))
    refresh_hud_screen();
}

// Owned items that are one choice (hookshot / longshot, the big swords). One that goes is also
// taken off Link if he wears it.
struct ItemGroup {
  std::array<const inv_item_t*, 3> items{};
  i32 n = 0;
};
constinit ItemGroup g_hookshots{};
constinit ItemGroup g_big_swords{};
constexpr std::array<std::string_view, 3> kHookshotNames = {"none", "hookshot", "longshot"};
constexpr std::array<std::string_view, 4> kBigSwordNames = {"none", "giant's knife",
                                                            "broken giant's knife",
                                                            "biggoron's sword"};

i32 get_owned_group(const ItemGroup* g) noexcept {
  for (i32 i = g->n - 1; i >= 0; --i) {  // the best one held
    if (get_owned(g->items[static_cast<usize>(i)]))
      return i + 1;
  }
  return 0;
}

void set_owned_group(const ItemGroup* g, i32 choice) noexcept {
  const inv_item_t* chosen = choice > 0 && choice <= g->n ? g->items[static_cast<usize>(choice - 1)]
                                                          : nullptr;
  const u32 replacement =
      murmur3(chosen && chosen->button ? std::string_view(chosen->button) : "Empty");
  bool changed = false;
  for (i32 i = 0; i < g->n; ++i) {
    const inv_item_t* item = g->items[static_cast<usize>(i)];
    const bool had = get_owned(item);
    field_set(item->owned, item == chosen ? 1 : 0);
    if (item == chosen) {
      mark_acquired(item->acquired);
      if (item->button)
        pouch_clear_buttons_cancel(item->button);
      continue;
    }
    if (had && item->worn_slot)
      pouch_unequip(item->worn_slot, item->worn_item);
    if (had && item->button) {
      // an item button holding the old one gets the new one (or nothing), as with trade items
      pouch_clear_buttons_cancel(item->button);
      const u32 old_button = murmur3(std::string_view(item->button));
      if (replace_on_item_buttons({&old_button, 1}, replacement))
        changed = true;
    }
  }
  if (changed)
    refresh_hud_screen();
}

// --- bottles ----------------------------------------------------------------------------------------

constinit std::array<std::string_view, kMaxChoices> g_bottle_choices{};
constinit std::array<GamePic, kMaxChoices> g_bottle_pictures{};

i32 get_bottle(usize b) noexcept {
  const bottle_t& bottle = data_bottles[b];
  const auto owned = field_get(bottle.own);
  if (!owned.has_value())
    return -1;
  if (!*owned)
    return 0;
  const auto contents = get_enum(bottle.contents);
  if (!contents.has_value())
    return -1;
  for (int i = 0; i < data_n_bottle_contents; ++i) {
    if (data_bottle_values[i] == *contents)
      return i + 1;
  }
  return -1;
}

void set_bottle(usize b, i32 choice) noexcept {
  const bottle_t& bottle = data_bottles[b];
  field_set(bottle.own, choice ? 1 : 0);
  set_bool(bottle.available, choice != 0);
  if (choice) {
    if (const auto gd = game::active_gamedata(); gd.has_value())
      (void)gd->set_enum(bottle.contents, data_bottle_values[choice - 1]);
    mark_acquired(data_acquired_bottle);
    mark_acquired(data_bottle_acquired[choice - 1]);
  }
}

// --- flags --------------------------------------------------------------------------------------

bool get_flag(const flag_t* flag) noexcept {
  const auto v = field_get(flag->f[0]);
  return v.has_value() && *v;
}

// Ticked or not, every field of the flag; its IsGet only when ticked; `refresh`: a screen to
// redraw afterwards.
void set_flag(const flag_t* flag, bool on, u32 refresh) noexcept {
  for (const field_t& f : flag->f) {
    if (f.type != FT_NONE)
      field_set(f, on ? 1 : 0);
  }
  if (on)
    mark_acquired(flag->acquired);
  if (refresh)
    refresh_screen(refresh);
}

app::MenuBuilder& add_flag(app::MenuBuilder& m, const flag_t* flag, u32 refresh = 0) noexcept {
  if (refresh) {
    struct Bound {
      const flag_t* flag;
      u32 refresh;
    };
    const Bound b{flag, refresh};
    return m.check(flag->label, [b]() noexcept { return get_flag(b.flag); },
                   [b](bool on) noexcept { set_flag(b.flag, on, b.refresh); });
  }
  return m.check(flag->label, [flag]() noexcept { return get_flag(flag); },
                 [flag](bool on) noexcept { set_flag(flag, on, 0); });
}

// --- numbers ----------------------------------------------------------------------------------------

constexpr i32 kQuartersPerHeart = 4;

i32 get_health(const void*) noexcept {
  const auto hp = game::link_health();
  return hp.has_value() ? hp->cur.read().value_or(kUnknown) : kUnknown;
}

i32 max_health(const void*) noexcept {
  const auto hp = game::link_health();
  return hp.has_value() ? hp->max.read().value_or(kUnknown) : kUnknown;
}

void set_health(const void*, i32 value) noexcept {
  if (const auto hp = game::link_health(); hp.has_value())
    (void)hp->cur.write(value);
}

void fill_health(const void*) noexcept {
  const auto hp = game::link_health();
  if (!hp.has_value())
    return;
  const auto mx = hp->max.read();
  if (!mx.has_value())
    return;
  (void)hp->cur.write(*mx);
  render::post_notice("health refilled");
}

void hearts_text(i32 quarters, StringSink& out) noexcept {
  static constexpr std::array<std::string_view, 4> kFractions = {"", ".25", ".5", ".75"};
  out.cat(quarters / kQuartersPerHeart, kFractions[static_cast<usize>(quarters & 3)]);
}

// Heart containers: Link's max health (his status object), the save fields (max, and current
// health when it's above the new max), then the HUD redrawn. Held for a second in case the game
// puts its own values back, which is logged.
constexpr i32 kMaxContainers = 20;
constexpr u32 kHoldFrames = 30;
constexpr u32 kLogFrames = 4;  // frames on which the game's values are logged if they differ
constexpr u32 kHudFrame = 2;   // the frame (counting from Link found) the HUD is first redrawn
constexpr u32 kMaxHeartsField = 0xFBE01DA1u;  // save field, quarter hearts
constexpr u32 kLifeField = 0x31AB5580u;       // PlayerStatus.Life, quarter hearts
const app::JobKey kContainersJob = app::make_job_key(0x20u, 0);
constinit i32 g_pending_containers = 0;

void log_health_object(const char* what, uptr value) noexcept {
  const auto& env = game::active_env();
  std::array<u32, 6> w{};
  for (usize i = 0; env && i < w.size(); ++i)
    w[i] = env.mem->read<u32>(value - 8 + i * 4).value_or(0);
  platform::log_printf("hearts: %s object %#lx: %08x %08x | %08x %08x %08x %08x", what,
                       static_cast<unsigned long>(value - 8), w[0], w[1], w[2], w[3], w[4], w[5]);
}

// args[0]: target in quarter hearts; args[1]: frames Link was found on.
app::JobStatus job_containers(app::JobState& st) noexcept {
  const i32 target = static_cast<i32>(st.args[0]);
  const auto hp = game::link_health();
  std::optional<i32> cur, mx;
  if (hp.has_value()) {
    if (const auto v = hp->cur.read(); v.has_value())
      cur = *v;
    if (const auto v = hp->max.read(); v.has_value())
      mx = *v;
  }
  if (!cur.has_value() || !mx.has_value()) {
    if (st.step == 0)
      platform::log_printf("hearts: Link's health not found; will keep trying for a second");
    return st.step > kHoldFrames ? app::JobStatus::Done : app::JobStatus::Continue;
  }
  const auto gd = game::active_gamedata();
  const auto field_read = gd.has_value() ? gd->get_int(kMaxHeartsField) : std::nullopt;
  const auto life_read = gd.has_value() ? gd->get_int(kLifeField) : std::nullopt;
  const bool have_field = field_read.has_value();
  const bool have_life = life_read.has_value();
  const i32 field = have_field ? *field_read : -1;
  const i32 life = have_life ? *life_read : -1;
  if (st.args[1] == 0) {  // the first frame Link is found
    log_health_object("current", hp->cur.addr());
    log_health_object("max", hp->max.addr());
    platform::log_printf("hearts: containers %d -> %d (save field %d), health %d (save field %d)",
                         *mx / kQuartersPerHeart, target / kQuartersPerHeart, field, *cur, life);
  } else if ((*mx != target || *cur > target || (have_field && field != target) ||
              (have_life && life > target)) &&
             st.args[1] < kLogFrames) {
    platform::log_printf(
        "hearts: frame %u: the game has max %d, field %d, health %d, field %d (we set %d)",
        st.step, *mx, field, *cur, life, target);
  }
  ++st.args[1];
  // written directly (value and its copy), not through the game's SetInt queue: queued sets
  // while scrolling left an earlier value behind
  (void)hp->max.write(target);
  if (*cur > target)
    (void)hp->cur.write(target);
  if (gd.has_value() && (!have_field || field != target))
    (void)gd->poke_int(kMaxHeartsField, target);
  if (gd.has_value() && have_life && life > target)
    (void)gd->poke_int(kLifeField, target);
  if (st.args[1] == kHudFrame || st.step == kHoldFrames)
    (void)game::hud_refresh_now();
  return st.step >= kHoldFrames ? app::JobStatus::Done : app::JobStatus::Continue;
}

i32 get_containers(const void*) noexcept {
  if (app::job_queue().is_pending(kContainersJob))
    return g_pending_containers;
  const i32 mx = max_health(nullptr);
  return mx != kUnknown ? mx / kQuartersPerHeart : kUnknown;
}

i32 max_containers(const void*) noexcept { return kMaxContainers; }

void set_containers(const void*, i32 containers) noexcept {
  containers = std::max(containers, 1);
  g_pending_containers = containers;
  (void)app::job_queue().submit(kContainersJob, job_containers,
                                {static_cast<u64>(containers * kQuartersPerHeart), 0, 0, 0});
}

i32 get_rupees(const void*) noexcept { return int_or_unknown(game::field::kRupees); }
i32 max_rupees(const void*) noexcept { return int_or_unknown(game::field::kWalletCap); }
void set_rupees(const void*, i32 value) noexcept { set_int(game::field::kRupees, value); }
void fill_rupees(const void*) noexcept {
  const i32 cap = max_rupees(nullptr);
  if (cap != kUnknown) {
    set_int(game::field::kRupees, cap);
    render::post_notice("wallet filled");
  }
}

i32 get_ammo(const void* d) noexcept {
  return int_or_unknown(static_cast<const ammo_t*>(d)->count);
}
i32 max_ammo(const void* d) noexcept {
  const auto* a = static_cast<const ammo_t*>(d);
  return a->cap ? int_or_unknown(a->cap) : a->fixed;
}
void set_ammo(const void* d, i32 value) noexcept {
  const auto* a = static_cast<const ammo_t*>(d);
  set_int(a->count, value);
  if (value > 0)
    mark_acquired(a->acquired);
}
void fill_ammo(const void* d) noexcept {
  const i32 cap = max_ammo(d);
  if (cap != kUnknown)
    set_ammo(d, cap);
}

// d: the number_t; max: data2 as OLD's
i32 get_number(const void* d) noexcept {
  return int_or_unknown(static_cast<const number_t*>(d)->hash);
}
void set_number(const void* d, i32 value) noexcept {
  set_int(static_cast<const number_t*>(d)->hash, value);
}
i32 max_small_keys(const void*) noexcept { return 9; }
i32 max_skulltulas(const void*) noexcept { return 100; }

// The tokens' count, and (any at all) that they were got: without IsGet the collection screen
// shows the slot empty, whatever the count.
void set_skulltulas(const void* d, i32 value) noexcept {
  set_number(d, value);
  if (value > 0)
    mark_acquired("IsGet.Item_Token_Gold"_mmh3);
}

void magic_set(i32 value) noexcept {
  if (auto meter = game::link_magic_meter(); meter.valid())
    (void)meter.write(value);
  set_int(game::field::kMagic, value);
}
i32 get_magic(const void*) noexcept { return int_or_unknown(game::field::kMagic); }
i32 max_magic(const void*) noexcept { return int_or_unknown(game::field::kMagicCap); }
void set_magic(const void*, i32 value) noexcept { magic_set(value); }
void fill_magic(const void*) noexcept {
  const i32 cap = max_magic(nullptr);
  if (cap != kUnknown && cap > 0)
    magic_set(cap);
}

// --- the menus -------------------------------------------------------------------------------------

// An item by its data label (data_items, then data_gear).
const inv_item_t* find_item(std::string_view label) noexcept {
  for (int i = 0; i < data_n_items; ++i) {
    if (std::string_view(data_items[i].label) == label)
      return &data_items[i];
  }
  for (int i = 0; i < data_n_gear; ++i) {
    if (std::string_view(data_gear[i].label) == label)
      return &data_gear[i];
  }
  platform::log_printf("menus: no item \"%.*s\"", static_cast<int>(label.size()), label.data());
  return nullptr;
}

app::MenuBuilder& add_choice(app::MenuBuilder& m, std::string_view label,
                             app::SmallFn<i32(), 8> get, app::SmallFn<void(i32), 8> set,
                             std::span<const std::string_view> options) noexcept {
  return m.choice(label, get, set, options).hint(kOptionHint);
}

void add_trade(app::MenuBuilder& m, std::string_view shown, const TradeSlot* s) noexcept {
  add_choice(m, shown, [s]() noexcept { return get_trade(s); },
             [s](i32 c) noexcept { set_trade(s, c); },
             std::span<const std::string_view>(s->names.data(), static_cast<usize>(s->n) + 1))
      .choice_icons(std::span<const GamePic>(s->pictures.data(), static_cast<usize>(s->n) + 1));
  picture(m, shown);
}

// The item with data label `label`, shown as `shown`: a checkbox (acquired / owned), or a switch
// (trade slot, ocarina).
void add_item(app::MenuBuilder& m, std::string_view shown, std::string_view label) noexcept {
  const inv_item_t* item = find_item(label);
  if (!item)
    return;
  switch (item->kind) {
    case IK_ACQUIRED:
      m.check(shown, [item]() noexcept { return get_bool(item->acquired).value_or(false); },
              [item](bool on) noexcept { set_bool(item->acquired, on); });
      break;
    case IK_OWNED:
      m.check(shown, [item]() noexcept { return get_owned(item); },
              [item](bool on) noexcept { set_owned(item, on); });
      break;
    case IK_TRADE_CHILD:
    case IK_TRADE_ADULT:
      add_trade(m, shown,
                &g_slots[item->kind == IK_TRADE_ADULT ? kSlotAdultTrade : kSlotChildTrade]);
      return;
    case IK_OCARINA:
      add_choice(m, shown, []() noexcept { return pouch_ocarina(); },
                 [](i32 c) noexcept { set_ocarina(c); }, kOcarinaNames)
          .choice_icons(kOcarinaPictures);
      break;
    default:
      return;
  }
  picture(m, shown);
}

void add_upgrade(app::MenuBuilder& m, std::string_view label, game::UpgradeKind u) noexcept {
  const auto& def = game::kUpgrades[std::to_underlying(u)];
  add_choice(m, label, [u]() noexcept { return upgrade_now(u); },
             [u](i32 level) noexcept { set_upgrade(u, level); },
             std::span<const std::string_view>(def.level_names.data(), def.n_levels));
  picture(m, label);
  if (u == game::UpgradeKind::Gauntlets)
    m.choice_icons(kGauntletPictures);
  else if (u == game::UpgradeKind::Scale)
    m.choice_icons(kScalePictures);
  else if (u == game::UpgradeKind::Magic)
    m.choice_icons(kMagicPictures);
}

void fill_choice_tables() noexcept {
  const std::array<std::pair<const pouch_one_t*, int>, kSlotCount> sources = {{
      {data_trade_child, data_n_trade_child},
      {data_trade_adult, data_n_trade_adult},
      {data_masks, data_n_masks},
      {data_amiibo_masks, data_n_amiibo_masks},
  }};
  for (usize k = 0; k < kSlotCount; ++k) {
    TradeSlot& s = g_slots[k];
    s.items = sources[k].first;
    s.n = std::min(sources[k].second, static_cast<int>(kMaxChoices) - 1);
    s.names[0] = "none";
    for (i32 i = 0; i < s.n; ++i) {
      s.names[static_cast<usize>(i) + 1] = s.items[i].label;
      const std::string_view item(s.items[i].item);
      if (k == kSlotMasks) {
        s.pictures[static_cast<usize>(i) + 1] =
            static_cast<usize>(i) + 1 < kMaskPictures.size() ? kMaskPictures[static_cast<usize>(i) + 1]
                                                             : GamePic::None;
      } else if (k == kSlotAmiibo) {
        s.pictures[static_cast<usize>(i) + 1] =
            static_cast<usize>(i) + 1 < kAmiiboMaskPictures.size()
                ? kAmiiboMaskPictures[static_cast<usize>(i) + 1]
                : GamePic::None;
      } else {
        for (const auto& tp : kTradeItemPictures) {
          if (tp.item == item)
            s.pictures[static_cast<usize>(i) + 1] = tp.pic;
        }
      }
    }
  }
  g_bottle_choices[0] = "none";
  g_bottle_pictures[0] = GamePic::Bottle;
  for (int i = 0; i < data_n_bottle_contents && i < static_cast<int>(kMaxChoices) - 1; ++i) {
    const std::string_view name(data_bottle_names[i]);
    g_bottle_choices[static_cast<usize>(i) + 1] = name;
    g_bottle_pictures[static_cast<usize>(i) + 1] = GamePic::Bottle;
    for (const auto& bp : kBottleContentPictures) {
      if (bp.label == name)
        g_bottle_pictures[static_cast<usize>(i) + 1] = bp.pic;
    }
  }
}

usize bottle_choice_count() noexcept {
  return std::min(static_cast<usize>(data_n_bottle_contents) + 1, kMaxChoices);
}

// inventory > items: child, adult and universal items.
void build_items(app::MenuBuilder& items) noexcept {
  items.submenu("child items", [](app::MenuBuilder& m) {
    add_item(m, "deku sticks", "deku sticks");
    add_item(m, "boomerang", "boomerang");
    add_item(m, "fairy slingshot", "fairy slingshot");
    add_item(m, "magic beans", "magic bean");
    add_item(m, "child trade item", "child trade");
    m.back("return");
  });
  items.submenu("adult items", [](app::MenuBuilder& m) {
    add_item(m, "fairy bow", "fairy bow");
    add_item(m, "megaton hammer", "hammer");
    add_item(m, "fire arrow", "arrow fire");
    add_item(m, "ice arrow", "arrow ice");
    add_item(m, "light arrow", "arrow light");
    g_hookshots.items = {find_item("hookshot"), find_item("longshot"), nullptr};
    g_hookshots.n = g_hookshots.items[1] ? 2 : 1;
    if (g_hookshots.items[0]) {
      add_choice(m, "hookshot", []() noexcept { return get_owned_group(&g_hookshots); },
                 [](i32 c) noexcept { set_owned_group(&g_hookshots, c); }, kHookshotNames)
          .choice_icons(kHookshotPictures);
      picture(m, "hookshot");
    }
    add_item(m, "adult trade item", "adult trade");
    m.back("return");
  });
  items.submenu("universal", [](app::MenuBuilder& m) {
    add_item(m, "bombs", "bombs");
    add_item(m, "bombchus", "bombchus");
    add_item(m, "deku nuts", "deku nuts");
    add_item(m, "din's fire", "din's fire");
    add_item(m, "farore's wind", "farore's wind");
    add_item(m, "nayru's love", "nayru's love");
    add_item(m, "ocarina", "ocarina");
    static constexpr std::array<std::string_view, 5> kBottleLabels = {
        "bottle a", "bottle b", "bottle c", "bottle d", "bottle e"};
    const std::span<const std::string_view> choices(g_bottle_choices.data(),
                                                    bottle_choice_count());
    for (usize b = 0; b < kBottleLabels.size(); ++b) {
      add_choice(m, kBottleLabels[b], [b]() noexcept { return get_bottle(b); },
                 [b](i32 c) noexcept { set_bottle(b, c); }, choices)
          .choice_icons(std::span<const GamePic>(g_bottle_pictures.data(), choices.size()));
      picture(m, kBottleLabels[b]);
    }
    m.check("business scrub seed",
            []() noexcept { return int_or_unknown(stock_hash(kScrubSeed)) > 0; },
            [](bool on) noexcept {
              set_int(stock_hash(kScrubSeed), on ? 1 : 0);
              set_bool(is_get_hash(kScrubSeed), on);
            });
    picture(m, "business scrub seed");
    m.back("return");
  });
  items.back("return");
}

// inventory > ammo.
void build_ammo(app::MenuBuilder& m) noexcept {
  for (int i = 0; i < data_n_ammo; ++i) {
    const std::string_view label(data_ammo[i].label);
    add_number(m, label,
               {.get = get_ammo, .set = set_ammo, .max = max_ammo, .fill = fill_ammo,
                .data = &data_ammo[i]});
    picture(m, label);
  }
  m.back("return");
}

// inventory > equipment items.
void build_equipment(app::MenuBuilder& m) noexcept {
  m.heading("swords");
  add_item(m, "kokiri sword", "kokiri sword");
  add_item(m, "master sword", "master sword");
  g_big_swords.items = {find_item("giant's knife"), find_item("broken giant's knife"),
                        find_item("biggoron's sword")};
  g_big_swords.n = 3;
  if (g_big_swords.items[0] && g_big_swords.items[1] && g_big_swords.items[2]) {
    add_choice(m, "big sword", []() noexcept { return get_owned_group(&g_big_swords); },
               [](i32 c) noexcept { set_owned_group(&g_big_swords, c); }, kBigSwordNames)
        .choice_icons(kBigSwordPictures);
    picture(m, "big sword");
  }
  m.heading("shields");
  add_item(m, "deku shield", "deku shield");
  add_item(m, "hylian shield", "hylian shield");
  add_item(m, "mirror shield", "mirror shield");
  m.heading("tunics");
  add_item(m, "goron tunic", "goron tunic");
  add_item(m, "zora tunic", "zora tunic");
  m.heading("boots");
  add_item(m, "iron boots", "iron boots");
  add_item(m, "hover boots", "hover boots");
  m.heading("other");
  add_item(m, "lenses of truth", "lens of truth");
  const inv_item_t* agony = agony_stone();
  m.check("echo gem", [agony]() noexcept { return get_owned(agony); },
          [agony](bool on) noexcept { set_owned(agony, on); });
  picture(m, "echo gem");
  // one mask at a time, like the trade slots; the amiibo masks have a slot of their own
  add_trade(m, "mask slot", &g_slots[kSlotMasks]);
  add_trade(m, "amiibo mask", &g_slots[kSlotAmiibo]);
  m.back("return");
}

// inventory > collection.
void build_collection(app::MenuBuilder& m) noexcept {
  using game::UpgradeKind;
  m.heading("quest rewards");
  add_item(m, "fairy ocarina", "fairy ocarina");
  add_item(m, "ocarina of time", "ocarina of time");
  add_item(m, "gerudo card", "gerudo membership card");
  m.heading("strength upgrades");
  m.check("goron's bracelet",
          []() noexcept { return upgrade_now(UpgradeKind::Bracelet) > 0; },
          [](bool on) noexcept {
            upgrade_set(UpgradeKind::Bracelet, on ? 1 : 0);
            write_strength(on ? 1 : 0, upgrade_now(UpgradeKind::Gauntlets));
          });
  picture(m, "goron's bracelet");
  add_upgrade(m, "gauntlets", UpgradeKind::Gauntlets);
  m.heading("capacity upgrades");
  add_upgrade(m, "scale", UpgradeKind::Scale);
  for (auto u = std::to_underlying(UpgradeKind::Stick); u <= std::to_underlying(UpgradeKind::Wallet);
       ++u) {
    const auto kind = static_cast<UpgradeKind>(u);
    add_upgrade(m, game::kUpgrades[u].name, kind);
  }
  m.heading("fairy upgrades");
  m.check("double defense", []() noexcept { return upgrade_now(UpgradeKind::Defense) > 0; },
          [](bool on) noexcept {
            field_set(data_double_defense.f[0], on ? 1 : 0);
            upgrade_set(UpgradeKind::Defense, on ? 1 : 0);
          });
  picture(m, "double defense");
  // The Great Fairy of Power's stronger spin attack: her event gives no item, and the only thing
  // it leaves in the save is that it was played.
  constexpr u32 kSpinAttack = 0x8FA2608Eu;  // HavePlayedEvent.Dm_FairyFountain_Power
  m.check("spin attack", []() noexcept { return get_bool(kSpinAttack).value_or(false); },
          [](bool on) noexcept { set_bool(kSpinAttack, on); })
      .hint("the great fairy of power's: a stronger spin attack");
  m.submenu("magic", [](app::MenuBuilder& mg) {
    add_number(mg, "magic",
               {.get = get_magic, .set = set_magic, .max = max_magic, .fill = fill_magic})
        .hint("d-left/right: change   L: fill (set the meter first)");
    picture(mg, "magic");
    add_upgrade(mg, game::kUpgrades[std::to_underlying(UpgradeKind::Magic)].name,
                UpgradeKind::Magic);
    mg.back("return");
  });
  m.heading("collectibles");
  add_number(m, "skulltulas",
             {.get = get_number, .set = set_skulltulas, .max = max_skulltulas,
              .data = &data_skulltulas});
  picture(m, "skulltulas");
  m.end_group();
  m.back("return");
}

// inventory > quest items and songs.
void build_quest_items(app::MenuBuilder& m) noexcept {
  constexpr int kSpiritualStones = 3;  // data_quest_items: the stones, then the medallions
  for (int i = 0; i < data_n_quest_items; ++i) {
    if (i == 0)
      m.heading("spiritual stones");
    else if (i == kSpiritualStones)
      m.heading("medallions");
    add_flag(m, &data_quest_items[i]);
  }
  m.back("return");
}

void build_songs(app::MenuBuilder& m) noexcept {
  m.heading("normal songs");
  for (int i = 0; i < data_n_songs; ++i) {
    if (std::string_view(data_songs[i].label) == "minuet of forest")  // the warp songs follow
      m.heading("warp songs");
    add_flag(m, &data_songs[i]);
  }
  m.back("return");
}

// The dungeon's small keys, if it has any. Their fields are named a little differently from the
// dungeons.
void add_small_keys(app::MenuBuilder& m, std::string_view dungeon) noexcept {
  struct KeyName {
    std::string_view keys, dungeon;
  };
  static constexpr std::array<KeyName, 8> kKeyNames = {{
      {"forest temple", "forest temple"},
      {"fire temple", "fire temple"},
      {"water temple", "water temple"},
      {"shadow temple", "shadow temple"},
      {"spirit temple", "spirit temple"},
      {"bottom of the well", "bottom of well"},
      {"gerudo training ground", "gerudo training"},
      {"inside ganon's castle", "ganon's castle"},
  }};
  for (const auto& kn : kKeyNames) {
    if (kn.dungeon != dungeon)
      continue;
    for (int i = 0; i < data_n_small_keys; ++i) {
      if (std::string_view(data_small_keys[i].label) == kn.keys) {
        add_number(m, "small keys",
                   {.get = get_number, .set = set_number, .max = max_small_keys,
                    .data = &data_small_keys[i]});
      }
    }
  }
}

// A menu for each dungeon: its map, compass and boss key, then its small keys.
void build_dungeons(app::MenuBuilder& m) noexcept {
  const auto& env = game::active_env();
  const u32 map_screen = env ? static_cast<u32>(env.build->vt_map_screen) : 0;
  for (int d = 0; d < data_n_dungeons; ++d) {
    const dungeon_t& dg = data_dungeons[d];
    m.submenu(dg.label, [&](app::MenuBuilder& dm) {
      for (const flag_t& f : dg.items)
        add_flag(dm, &f, map_screen);
      add_small_keys(dm, dg.label);
      dm.back("return");
    });
  }
  m.back("return");
}

// --- link -----------------------------------------------------------------------------------------

void act_reset_js_height() noexcept {
  auto p = game::link_js_height_ptr();
  const bool ok = p.valid() && p.write(std::numeric_limits<f32>::max()).has_value();
  render::post_notice(ok ? "jump height reset to maximum" : "jump height unavailable or read-only");
}

template <usize Axis>
void text_axis(StringSink& out) noexcept {
  static constexpr char kNames[] = "xyz";
  out.push_back(kNames[Axis]);
  out.cat(": ");
  if (const auto p = game::link_drawn_pos(); p.has_value())
    out.cat(Fixed{Axis == 0 ? p->x : (Axis == 1 ? p->y : p->z), 2});
  else
    out.cat("-");
}

void text_js_height(StringSink& out) noexcept {
  out.cat("jump height: ");
  auto p = game::link_js_height_ptr();
  std::optional<f32> h;
  if (p.valid()) {
    if (const auto v = p.read(); v.has_value())
      h = *v;
  }
  WatchesFeature::format_js_height(h, out);
}

void text_age(StringSink& out) noexcept {
  const int a = age_feature().current();
  out.cat("current age: ", a == kAgeAdult ? "adult" : (a == kAgeChild ? "child" : "-"));
}

// The map as the warps menu names it, with its age.
void text_map(StringSink& out) noexcept {
  out.cat("map: ");
  const auto map = game::current_map();
  if (map.empty()) {
    out.cat("-");
    return;
  }
  for (const warp_map_t& wm : game::data::warp_maps()) {
    if (map.view() == std::string_view(wm.name)) {
      out.cat(std::string_view(wm.label),
              wm.category == WC_CHILD ? " (child)" : (wm.category == WC_ADULT ? " (adult)" : ""));
      return;
    }
  }
  out.cat(map.view());
}

void text_hs_storage(StringSink& out) noexcept {
  out.cat("hookshot storage: ");
  if (auto hs = hsstore_feature().read_state(); hs.has_value())
    out.cat(hs->stored ? "yes" : "no");
  else
    out.cat("-");
}

// The game's item names as the inventory menus call them.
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
  // Anything else: drop the Weapon_/Armor_/Item_ prefix and its category, split the words, lower
  // case.
  static constexpr std::string_view kPrefixes[] = {
      "Weapon_Sword_", "Weapon_Shield_", "Weapon_", "Armor_Adult_", "Armor_Child_", "Armor_", "Item_",
  };
  for (const auto p : kPrefixes) {
    if (game_name.starts_with(p)) {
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

// link > equips: what Link wears in each slot, as "slot      item".
void build_equips(app::MenuBuilder& eq) noexcept {
  struct Slot {
    std::string_view name;
    u32 field;
  };
  static constexpr std::array<Slot, 6> kSlots = {{
      {"sword", GD_STR_SWORD},
      {"shield", GD_STR_SHIELD},
      {"tunic", GD_STR_TUNIC},
      {"boots", GD_STR_BOOTS},
      {"arrow", GD_STR_ARROW},
      {"ocarina", GD_STR_OCARINA},
  }};
  for (const Slot& s : kSlots) {
    const Slot* sp = &s;
    eq.dynamic_value("", [sp](StringSink& out) noexcept {
      out.cat(sp->name);
      for (usize n = sp->name.size(); n < 9; ++n)
        out.push_back(' ');
      out.push_back(' ');
      const auto gd = game::active_gamedata();
      const auto worn = gd.has_value() ? gd->get_str(sp->field) : std::nullopt;
      format_worn_name(worn.has_value() ? worn->view() : std::string_view(), out);
    });
  }
  eq.back("return");
}

// link > status: health, heart containers and rupees (the age row is the age feature's).
void build_status(app::MenuBuilder& m) noexcept {
  add_number(m, "current health",
             {.get = get_health, .set = set_health, .max = max_health, .fill = fill_health,
              .text = hearts_text})
      .hint("d-left/right: change by a quarter heart   L: fill");
  add_number(m, "heart containers",
             {.get = get_containers, .set = set_containers, .max = max_containers, .min = 1});
  add_number(m, "rupees",
             {.get = get_rupees, .set = set_rupees, .max = max_rupees, .fill = fill_rupees});
}

// link: its pages, then what can only be read, under return after a blank line.
void build_link(app::MenuBuilder& link) noexcept {
  link.submenu("status", build_status);
  link.submenu("equips", build_equips);
  link.action("reset jump height", act_reset_js_height)
      .hint("L: set the threshold to maximum once (also {bind_reset_jump})")
      .back("return")
      .dynamic_value("", [](StringSink&) noexcept {})
      .heading("position")
      .dynamic_value("", text_axis<0>)
      .dynamic_value("", text_axis<1>)
      .dynamic_value("", text_axis<2>)
      .dynamic_value("", text_js_height)
      .end_group()
      .dynamic_value("", text_age)
      .dynamic_value("", text_map)
      .dynamic_value("", text_hs_storage);
}

}  // namespace

constinit InventoryFeature g_inventory{};

void InventoryFeature::on_frame(bool /*menu_open*/) noexcept {
  pouch_frame();
  refresh_numbers();
}

void InventoryFeature::on_menu(app::MenuBuilder& root) noexcept {
  g_n_numbers = 0;
  fill_choice_tables();
  root.submenu("link", build_link);
  root.submenu("inventory", [](app::MenuBuilder& inv) {
    inv.submenu("items", build_items).hint("the game's L/R quick menus need 2+ items");
    inv.submenu("ammo", build_ammo)
        .submenu("equipment items", build_equipment)
        .submenu("collection", build_collection)
        .submenu("quest items", build_quest_items)
        .submenu("songs", build_songs)
        .submenu("dungeon items", build_dungeons)
        .back("return");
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
