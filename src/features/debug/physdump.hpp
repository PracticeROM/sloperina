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

  // Writes dump/<name>.phd; false when the build has no physics manager or a write failed.
  bool dump(std::string_view name, int& records, i64& bytes) noexcept;
};

extern constinit PhysDumpFeature g_physdump;
inline PhysDumpFeature& physdump_feature() noexcept { return g_physdump; }

}  // namespace gz::features
