#include "features/scene/quests.hpp"

#include <array>

#include "app/ui/builder.hpp"
#include "core/hash.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"

namespace gz::features {

namespace {

constexpr u32 kMgrReady = 0x70;
constexpr u32 kMgrResync = 0x72;
constexpr u32 kMgrSaveLoading = 0x73;
constexpr u32 kMgrNoResync = 0x75;

uptr challenge_mgr() noexcept {
  const auto env = game::active_env();
  if (!env.valid() || !env.build->challenge_mgr_ptr || !env.build->challenge_set_step) {
    return 0;
  }
  const auto mgr = env.main_ptr(env.build->challenge_mgr_ptr).follow();
  return mgr ? mgr->addr() : 0;
}

void act_mark_tutorials_seen() noexcept {
  auto gd = game::active_gamedata();
  if (!gd.has_value())
    return;
  for (u32 hash : game::data::action_guides())
    (void)gd->set_bool(hash, true);
}

}  // namespace

constinit QuestsFeature g_quests{};

bool QuestsFeature::set_stage(const quest_t& quest, u32 stage_hash) noexcept {
  const auto env = game::active_env();
  if (const uptr mgr = challenge_mgr()) {
    const bool ok = game::call_game<bool(void*, u32, u32, bool, bool, bool)>(
        env.main_base, env.build->challenge_set_step, reinterpret_cast<void*>(mgr),
        quest.key, stage_hash, false, true, true);
    if (ok)
      return true;
  }
  if (auto gd = game::active_gamedata(); gd.has_value())
    return gd->set_enum(quest.hash, stage_hash);
  return false;
}

bool QuestsFeature::sync_on_load() noexcept {
  const auto env = game::active_env();
  const uptr mgr = challenge_mgr();
  if (!env.mem || !mgr ||
      !env.mem->is_mapped(mgr, kMgrNoResync + 1, platform::MemPerm::ReadWrite)) {
    return false;
  }
  auto ready = env.mem->read<u8>(mgr + kMgrReady);
  if (!ready.has_value() || *ready != 1u)
    return false;
  if (env.build->challenge_select_saved) {
    std::array<u64, 8> node{};
    game::call_game<void(void*)>(env.main_base, env.build->challenge_select_saved, node.data());
  }
  (void)env.mem->write<u8>(mgr + kMgrSaveLoading, 1u);
  auto no_resync = env.mem->read<u8>(mgr + kMgrNoResync);
  if (!no_resync.has_value() || (*no_resync & 1u) != 0)
    return false;
  (void)env.mem->write<u8>(mgr + kMgrResync, 1u);
  return true;
}

void QuestsFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [](app::MenuBuilder& dbg) {
    dbg.submenu("story", [](app::MenuBuilder& sub) {
      sub.action("all tutorials seen", act_mark_tutorials_seen);
      for (int i = 0; i < data_n_quests; ++i) {
        const auto& q = data_quests[i];
        sub.submenu(q.label, [&, i](app::MenuBuilder& qm) {
          for (int s = 0; s < q.n_stages; ++s) {
            qm.action(game::data::quest_stages(q)[s], [i, s]() noexcept {
              const auto& quest = data_quests[i];
              (void)g_quests.set_stage(quest, murmur3(game::data::quest_stages(quest)[s]));
            });
          }
        });
      }
    });
  });
}

bool QuestsFeature::remote_quest(std::string_view args, StringSink& out) noexcept {
  if (iequals(args, "tutorials")) {
    act_mark_tutorials_seen();
    out.cat("tutorials marked seen\n");
    return true;
  }
  const usize sp = args.find(' ');
  if (sp == std::string_view::npos) {
    out.cat("err: quest <index> <stage>\n");
    return true;
  }
  auto qi = parse_u64(sv_slice(args, 0, sp), 10);
  auto stage = trim_ascii(sv_slice(args, sp + 1));
  if (!qi || *qi >= static_cast<u64>(data_n_quests) || stage.empty()) {
    out.cat("err: bad quest index or stage\n");
    return true;
  }
  const bool ok = set_stage(data_quests[*qi], murmur3(stage));
  out.cat(ok ? "quest ok\n" : "quest failed\n");
  return true;
}

std::span<const app::FeatureVerb> QuestsFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb("quest", &QuestsFeature::remote_quest)};
  return kVerbs;
}

}  // namespace gz::features
