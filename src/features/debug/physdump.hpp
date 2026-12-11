#pragma once

#include <string_view>

#include "app/feature.hpp"

namespace gz::features {

class PhysDumpFeature final : public app::Feature {
 public:
  constexpr PhysDumpFeature() noexcept = default;

  std::string_view name() const noexcept override { return "physdump"; }
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_physdump(std::string_view args, StringSink& out) noexcept;

  bool dump(std::string_view name, i32* records = nullptr, i64* bytes = nullptr) noexcept;
};

extern constinit PhysDumpFeature g_physdump;
inline PhysDumpFeature& physdump_feature() noexcept { return g_physdump; }

}  // namespace gz::features
