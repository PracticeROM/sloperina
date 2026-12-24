#include "features/link/cheats.hpp"

#include <array>

#include "app/settings.hpp"
#include "app/ui/builder.hpp"
#include "core/hash.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/events.hpp"
#include "game/gamedata.hpp"
#include "game/link.hpp"
#include "game/safety_mgr.hpp"
#include "render/ui_frame.hpp"

namespace gz::features {

namespace {

void act_unlock_saving() noexcept {
  const auto gd = game::active_gamedata();
  if (!gd || !gd->ready() || gd->get(game::field::kIsLoadingBanc).value_or(true) ||
      !game::link_actor() || game::event_active_or_busy()) {
    render::post_notice("wait until you control Link");
    return;
  }
  switch (game::unlock_saving()) {
    case game::SaveUnlock::Cleared:
      render::post_notice("save lock cleared");
      break;
    case game::SaveUnlock::NoLock:
      render::post_notice("no active save lock");
      break;
    case game::SaveUnlock::Unavailable:
      render::post_notice("save state unavailable");
      break;
    case game::SaveUnlock::WriteFailed:
      render::post_notice("could not clear save lock");
      break;
    case game::SaveUnlock::Unconfirmed:
      render::post_notice("save unlock unconfirmed");
      break;
  }
}

struct AmmoField {
  Cheat cheat;
  u32 count_hash;
  u32 cap_hash;
  i32 fixed_max;
};

constexpr std::array<AmmoField, 7> kAmmoFields = {{
    {Cheat::DekuSticks, 0xB9494411u, 0x457616B0u, 0},
    {Cheat::DekuNuts, 0xF30D9F54u, 0x735B00F7u, 0},
    {Cheat::DekuSeeds, 0x5FADF7FCu, 0xAE8CC742u, 0},
    {Cheat::Bombs, 0xDB1BCD4Fu, 0xE753508Bu, 0},
    {Cheat::Arrows, 0x518EC74Bu, 0x418DB791u, 0},
    {Cheat::Bombchus, 0xDF7C517Au, 0, 50},
    {Cheat::MagicBeans, 0xB003124Du, 0, 10},
}};

constexpr u32 kHashScrubSeeds = "PouchData.Item_ScrubBusinessSeed.StockNum"_mmh3;
constexpr u32 kHashScrubSeedGot = "IsGet.Item_ScrubBusinessSeed"_mmh3;
constexpr i32 kScrubSeedsMax = 30;

// aal::System -> GroupMgr BGM mute layout (1.0.0 & 1.1.1).
constexpr u32 kAalSysGroupMgr = 0x18;
constexpr u32 kGroupMgrReady = 0x08;
constexpr u32 kGroupMgrTableCount = 0x840;
constexpr u32 kGroupMgrTableEntries = 0x848;
constexpr u32 kGroupMgrSize = 0x850;
constexpr u32 kGroupVtSetMute = 0x68;
constexpr f32 kBgmMuteFadeSec = 0.05f;

constexpr std::array<u32, 3> kBgmGroupCrcs = {{
    0x95E06039u,  // Bgm
    0xA65EA6E1u,  // BgmInsideWorldFolder
    0xB78F0FDFu,  // DemoBgmDefault
}};

uptr find_bgm_group(platform::IMemory& mem, uptr group_mgr, u32 crc) noexcept {
  auto count = mem.read<u32>(group_mgr + kGroupMgrTableCount);
  if (!count || *count == 0 || *count > 512)
    return 0;
  const uptr entries = game::read_ptr(&mem, group_mgr + kGroupMgrTableEntries);
  if (!game::aligned_ptr(entries) ||
      !mem.is_mapped(entries, static_cast<usize>(*count) * 16u, platform::MemPerm::Read))
    return 0;

  u32 lo = 0;
  u32 hi = *count;
  while (lo < hi) {
    const u32 mid = lo + (hi - lo) / 2u;
    const uptr e = entries + static_cast<usize>(mid) * 16u;
    auto h = mem.read<u32>(e);
    if (!h)
      return 0;
    if (*h == crc)
      return mem.read_ptr(e + 8u).value_or(0);
    if (*h < crc)
      lo = mid + 1u;
    else
      hi = mid;
  }
  return 0;
}

}  // namespace

constinit CheatsFeature g_cheats{};

void CheatsFeature::apply_bgm_mute() noexcept {
  const i8 want = enabled(Cheat::MuteBgm) ? 1 : 0;
  if (want == bgm_applied_)
    return;
  if (bgm_applied_ < 0 && want == 0) {
    bgm_applied_ = 0;
    return;
  }

  const auto env = game::active_env();
  if (!env.valid() || !env.build->aal_system_ptr)
    return;
  auto& mem = *env.mem;
  const uptr aal_sys = env.read_ptr(env.main_base + env.build->aal_system_ptr);
  if (aal_sys < 0x1000u)
    return;
  const uptr group_mgr = env.read_ptr(aal_sys + kAalSysGroupMgr);
  if (!game::aligned_ptr(group_mgr) ||
      !mem.is_mapped(group_mgr, kGroupMgrSize, platform::MemPerm::Read)) {
    return;
  }
  auto ready = mem.read<u8>(group_mgr + kGroupMgrReady);
  if (!ready || *ready != 1)
    return;

  bool any = false;
  for (u32 crc : kBgmGroupCrcs) {
    const uptr grp = find_bgm_group(mem, group_mgr, crc);
    if (!grp)
      continue;
    const uptr vt = env.read_ptr(grp);
    if (vt < 0x1000u)
      continue;
    auto fn = mem.read_ptr(vt + kGroupVtSetMute);
    if (!fn || !mem.is_mapped(*fn, 4, platform::MemPerm::Read | platform::MemPerm::Exec))
      continue;
    using SetMuteFn = void (*)(uptr, bool, f32);
    reinterpret_cast<SetMuteFn>(*fn)(grp, want != 0, kBgmMuteFadeSec);
    any = true;
  }
  if (any)
    bgm_applied_ = want;
}

void CheatsFeature::on_frame(bool /*menu_open*/) noexcept {
  apply_bgm_mute();

  // Cheat::Speed2x and Cheat::WalkThroughWalls run in LevitateFeature (shared hknpMotion record).

  auto gd = game::active_gamedata();
  if (!gd.has_value() || !gd->ready())
    return;

  // SetInt is queued: only when the value was read and differs.
  auto fill_to = [&](u32 hash, i32 target) {
    auto cur = gd->get_int(hash);
    if (cur.has_value() && *cur != target)
      gd->set_int(hash, target);
  };

  if (enabled(Cheat::Energy)) {
    if (auto hp = game::link_health(); hp.has_value()) {
      auto cur = hp->cur.read();
      auto mx = hp->max.read();
      if (cur.has_value() && mx.has_value() && *cur < *mx)
        (void)hp->cur.write(*mx);
    }
  }

  if (enabled(Cheat::Rupees)) {
    if (auto cap = gd->get_int(game::field::kWalletCap); cap.has_value())
      fill_to(game::field::kRupees, *cap);
  }

  if (enabled(Cheat::Magic)) {
    const auto cap = gd->get_int(game::field::kMagicCap);
    const auto cur = gd->get_int(game::field::kMagic);
    if (cap.has_value() && *cap > 0 && cur.has_value() && *cur != *cap) {
      if (auto meter = game::link_magic_meter(); meter.valid())
        (void)meter.write(*cap);
      gd->set_int(game::field::kMagic, *cap);
    }
  }

  for (const auto& a : kAmmoFields) {
    if (!enabled(a.cheat))
      continue;
    i32 target = a.fixed_max;
    if (a.cap_hash) {
      auto cap = gd->get_int(a.cap_hash);
      if (!cap.has_value())
        continue;
      target = *cap;
    }
    fill_to(a.count_hash, target);
  }

  if (enabled(Cheat::ScrubSeeds)) {
    fill_to(kHashScrubSeeds, kScrubSeedsMax);
    auto got = gd->get_bool(kHashScrubSeedGot);
    if (got.has_value() && !*got)
      (void)gd->set_bool(kHashScrubSeedGot, true);
  }
}

void CheatsFeature::on_menu(app::MenuBuilder& root) noexcept {
  constexpr std::array<render::GamePic, 10> kInfIcons = {
      render::GamePic::Heart,   render::GamePic::Rupee,   render::GamePic::PotionGreen,
      render::GamePic::Stick,   render::GamePic::Nut,     render::GamePic::Seed,
      render::GamePic::Bomb,    render::GamePic::Arrow,   render::GamePic::Bombchu,
      render::GamePic::Bean,
  };
  root.submenu("cheats", [&](app::MenuBuilder& sub) {
    const auto toggle = [&](Cheat c) -> app::MenuBuilder& {
      const usize i = std::to_underlying(c);
      return sub.setting_toggle(kCheatMeta[i].label, flags_[i]);
    };
    sub.heading("infinite");
    for (usize i = 0; i <= std::to_underlying(Cheat::MagicBeans); ++i)
      toggle(static_cast<Cheat>(i)).icon(kInfIcons[i]);
    toggle(Cheat::ScrubSeeds).icon(render::GamePic::ScrubSeed);
    sub.heading("player");
    toggle(Cheat::Speed2x);
    toggle(Cheat::WalkThroughWalls);
    sub.heading("misc.");
    toggle(Cheat::MuteBgm);
    sub.action("re-enable saves", act_unlock_saving)
        .hint("L: clear the save lock once after leaving the room or event");
    sub.end_group();
  });
}

void CheatsFeature::on_settings(app::SettingsVisitor& v) noexcept {
  u32 bits = 0;  // a bit per Cheat, in its order (append only)
  for (usize i = 0; i < kCheatCount; ++i)
    bits |= static_cast<u32>(flags_[i]) << i;
  v.visit("cheats", bits);
  for (usize i = 0; i < kCheatCount; ++i)
    flags_[i] = (bits >> i & 1u) != 0;
}

bool CheatsFeature::remote_cheat(std::string_view args, StringSink& out) noexcept {

  const usize sp = args.find(' ');
  const std::string_view which = (sp == std::string_view::npos) ? args : sv_slice(args, 0, sp);
  const std::string_view mode =
      (sp == std::string_view::npos) ? std::string_view{} : trim_ascii(sv_slice(args, sp + 1));

  bool* target = nullptr;
  for (usize i = 0; i < kCheatCount; ++i) {
    if (iequals(which, kCheatMeta[i].label) || iequals(which, sv_slice(kCheatMeta[i].key, 6))) {
      target = &flags_[i];
      break;
    }
  }
  if (!target) {
    out.cat("err: unknown cheat\n");
    return true;
  }

  if (iequals(mode, "on") || mode == "1")
    *target = true;
  else if (iequals(mode, "off") || mode == "0")
    *target = false;
  else
    *target = !(*target);

  out.cat("cheat ", which, *target ? "=on\n" : "=off\n");
  return true;
}

std::span<const app::FeatureVerb> CheatsFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("cheat", &CheatsFeature::remote_cheat)};
  return kVerbs;
}

}  // namespace gz::features
