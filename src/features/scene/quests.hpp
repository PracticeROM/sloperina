#pragma once

#include "app/feature.hpp"
#include "game/generated/data.h"

namespace gz::features {

class QuestsFeature final : public app::Feature {
 public:
  constexpr QuestsFeature() noexcept = default;

  std::string_view name() const noexcept override { return "quests"; }
  void on_menu(app::MenuBuilder& root) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_quest(std::string_view args, StringSink& out) noexcept;

  bool set_stage(const quest_t& quest, u32 stage_hash) noexcept;
  bool sync_on_load() noexcept;
};

extern constinit QuestsFeature g_quests;
inline QuestsFeature& quests_feature() noexcept { return g_quests; }

}  // namespace gz::features
