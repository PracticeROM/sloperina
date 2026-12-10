#pragma once

#include <array>
#include <string_view>

#include "app/feature.hpp"

namespace gz::features {

enum class Cheat : u8 {
  Energy = 0,
  Rupees,
  Magic,
  DekuSticks,
  DekuNuts,
  DekuSeeds,
  Bombs,
  Arrows,
  Bombchus,
  MagicBeans,
  Speed2x,
  WalkThroughWalls,
  ScrubSeeds,
  MuteBgm,
  Count,
};

inline constexpr usize kCheatCount = static_cast<usize>(Cheat::Count);

struct CheatMeta {
  Cheat id;
  std::string_view key;
  std::string_view label;
};

inline constexpr std::array<CheatMeta, kCheatCount> kCheatMeta = {{
    {Cheat::Energy, "cheat_energy", "energy"},
    {Cheat::Rupees, "cheat_rupees", "rupees"},
    {Cheat::Magic, "cheat_magic", "magic"},
    {Cheat::DekuSticks, "cheat_sticks", "deku sticks"},
    {Cheat::DekuNuts, "cheat_nuts", "deku nuts"},
    {Cheat::DekuSeeds, "cheat_seeds", "deku seeds"},
    {Cheat::Bombs, "cheat_bombs", "bombs"},
    {Cheat::Arrows, "cheat_arrows", "arrows"},
    {Cheat::Bombchus, "cheat_bombchus", "bombchus"},
    {Cheat::MagicBeans, "cheat_beans", "magic beans"},
    {Cheat::Speed2x, "cheat_speed2x", "2x movement speed"},
    {Cheat::WalkThroughWalls, "cheat_wtw", "walk through walls"},
    {Cheat::ScrubSeeds, "cheat_scrub_seeds", "business scrub seeds"},
    {Cheat::MuteBgm, "cheat_mute_bgm", "mute bgm"},
}};

class CheatsFeature final : public app::Feature {
 public:
  constexpr CheatsFeature() noexcept = default;

  std::string_view name() const noexcept override { return "cheats"; }
  void on_frame(bool menu_open) noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& v) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_cheat(std::string_view args, StringSink& out) noexcept;

  bool& enabled(Cheat c) noexcept { return flags_[std::to_underlying(c)]; }
  bool enabled(Cheat c) const noexcept { return flags_[std::to_underlying(c)]; }

  bool& inf_energy = flags_[static_cast<usize>(Cheat::Energy)];
  bool& inf_rupees = flags_[static_cast<usize>(Cheat::Rupees)];
  bool& inf_magic = flags_[static_cast<usize>(Cheat::Magic)];

 private:
  void apply_bgm_mute() noexcept;

  std::array<bool, kCheatCount> flags_{};
  i8 bgm_applied_ = -1;
};

extern constinit CheatsFeature g_cheats;
inline CheatsFeature& cheats_feature() noexcept { return g_cheats; }

}  // namespace gz::features
