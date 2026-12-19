#include "features/scene/quests.hpp"

#include <array>

#include "app/remote_args.hpp"
#include "app/ui/builder.hpp"
#include "core/hash.hpp"
#include "core/string.hpp"
#include "game/env.hpp"
#include "game/gamedata.hpp"
#include "game/generated/data.h"
#include "platform/log.hpp"
#include "render/ui_frame.hpp"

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
  int marked = 0;
  if (gd.has_value())
    for (u32 hash : game::data::action_guides())
      marked += gd->set_bool(hash, true) ? 1 : 0;
  render::post_noticef("%d tutorials marked seen", marked);
}

// Every quest's stage names, lower case, as the story menu shows them (data_quest_stages order).
constexpr usize kStageTextMax = 4096;
constexpr usize kStagesMax = 400;
constinit std::array<char, kStageTextMax> g_stage_text{};
constinit std::array<std::string_view, kStagesMax> g_stage_names{};
constinit bool g_stage_names_made = false;

void make_stage_names() noexcept {
  if (g_stage_names_made)
    return;
  g_stage_names_made = true;
  usize at = 0;
  usize k = 0;
  for (const quest_t& q : game::data::quests())
    for (const auto stage : game::data::quest_stages(q)) {
      const std::string_view name(stage);
      if (k >= kStagesMax || at + name.size() > kStageTextMax)
        return;
      for (usize c = 0; c < name.size(); ++c) {
        const char ch = name[c];
        g_stage_text[at + c] = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
      }
      g_stage_names[k++] = std::string_view(g_stage_text.data() + at, name.size());
      at += name.size();
    }
}

std::span<const std::string_view> stage_names(const quest_t& q) noexcept {
  if (static_cast<usize>(q.first_stage) + q.n_stages > kStagesMax)
    return {};
  return {g_stage_names.data() + q.first_stage, q.n_stages};
}

// The quest's stage now, from GameData (its Enum, matched by the stage's hash); -1 unknown.
i32 current_stage(int quest) noexcept {
  const auto& q = data_quests[quest];
  auto gd = game::active_gamedata();
  const auto value = gd ? gd->get_enum(q.hash) : std::nullopt;
  if (!value)
    return -1;
  const auto stages = game::data::quest_stages(q);
  for (usize s = 0; s < stages.size(); ++s)
    if (murmur3(std::string_view(stages[s])) == *value)
      return static_cast<i32>(s);
  return -1;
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
    // Not expected: every quest in data_quests has an entry in the manager.
    platform::log_printf("story: the quest manager refused %s, writing GameData only",
                         static_cast<const char*>(quest.label));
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

namespace {

// Stage changes go through the game's challenge manager (taken at once), else only into the save.
bool through_manager() noexcept {
  const auto& env = game::active_env();
  return env.valid() && env.build->challenge_mgr_ptr && env.build->challenge_set_step;
}

}  // namespace

void QuestsFeature::on_menu(app::MenuBuilder& root) noexcept {
  root.submenu("debug", [](app::MenuBuilder& dbg) {
    dbg.submenu("story", [](app::MenuBuilder& sub) {
      sub.action("all tutorials seen", act_mark_tutorials_seen);
      make_stage_names();
      // One row per quest: its stage now; d-left/right or L steps through the stages.
      for (int i = 0; i < data_n_quests; ++i) {
        const auto& q = data_quests[i];
        sub.choice(
               q.label, [i]() noexcept { return current_stage(i); },
               [i](i32 s) noexcept {
                 const auto& quest = data_quests[i];
                 const auto stages = game::data::quest_stages(quest);
                 if (s >= 0 && static_cast<usize>(s) < stages.size())
                   (void)g_quests.set_stage(quest, murmur3(std::string_view(stages[s])));
               },
               stage_names(q))
            .hint(through_manager() ? "d-left/right or L: change stage (the game takes it at once)"
                                    : "d-left/right or L: change stage (applies after a save load)");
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
  const auto quests = game::data::quests();
  if (!qi || *qi >= quests.size() || stage.empty()) {
    out.cat("err: bad quest index or stage\n");
    return true;
  }
  if (!set_stage(quests[*qi], murmur3(stage)))
    return app::reply_err(out, "quest failed");
  out.cat("quest ok\n");
  return true;
}

std::span<const app::FeatureVerb> QuestsFeature::remote_verbs() const noexcept {
  static constexpr std::array kVerbs{app::feature_verb(
          "quest", &QuestsFeature::remote_quest, "quest <index> <stage> | quest tutorials",
          "Sets a story quest to a stage: the quest by its number in the tool's quest table "
          "(from 0), the stage by the game's name for it, written as the game writes it. "
          "`tutorials` marks the tutorials seen.")};
  return kVerbs;
}

}  // namespace gz::features
