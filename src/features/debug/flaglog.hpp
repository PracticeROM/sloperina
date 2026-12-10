#pragma once

#include "app/feature.hpp"
#include "core/string.hpp"
#include "core/types.hpp"

namespace gz::features {

// Flag logging: changes to the game's saved progress fields (Bool, Int, Enum and Float fields kept in
// the save slot and not cleared on an area change, and the String64 fields), only those with a known
// name (flagnames.c), one CSV row each, in sd:/sloperinaGZ/flaglog/. Three files, each with its own
// switch:
//
//   flags-NNN.csv             everything but PlayerStatus.*; the newest is added to across sessions,
//                             with a "start" row each session
//   PlayerStatusChanges.csv   PlayerStatus.* (health, magic, rupees, equipment, bottles)
//   StoryEvents.csv           the quests' stages when the game changes them, with what most likely
//                             caused it
//
// Rows: date,time,frame,source,map,x,y,z,link_state,type,hash,name,old,new,note (StoryEvents.csv adds
// cause,event,event_ago,npc,last_area,area_ago,entrance,arrival_event,message_target). The first pass
// of a frame sees what the game changed ("game"); a second at the frame's end sees what this module
// changed ("sloperinaGZ"). More than 256 changes in one pass is one "bulk" row; a field that keeps
// changing is muted. Each flag change also goes to the log and to the list line() returns.
class FlagLogFeature final : public app::Feature {
 public:
  static constexpr usize kLines = 128;

  constexpr FlagLogFeature() noexcept = default;

  std::string_view name() const noexcept override { return "flaglog"; }
  void on_frame(bool menu_open) noexcept override;
  void on_frame_end() noexcept override;
  void on_menu(app::MenuBuilder& root) noexcept override;
  void on_settings(app::SettingsVisitor& s) noexcept override;
  std::span<const app::FeatureVerb> remote_verbs() const noexcept override;
  bool remote_flaglog(std::string_view args, StringSink& out) noexcept;

  // The i-th flag change, newest first ("13/11 15:47:02 <name> 0 -> 1"); empty past the last.
  std::string_view line(usize i) const noexcept;

  bool enabled = false;
  bool log_player_status = false;
  bool log_story = false;

 private:
  void frame(bool end_of_frame) noexcept;
};

extern constinit FlagLogFeature g_flaglog;
inline FlagLogFeature& flaglog_feature() noexcept { return g_flaglog; }

}  // namespace gz::features
