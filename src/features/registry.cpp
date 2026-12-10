#include "app/feature.hpp"

#include <array>

#include "features/debug/actors_menu.hpp"
#include "features/debug/cuccotest.hpp"
#include "features/debug/debuginfo.hpp"
#include "features/debug/divetest.hpp"
#include "features/debug/flaglog.hpp"
#include "features/debug/frametrace.hpp"
#include "features/debug/freecam.hpp"
#include "features/debug/memview.hpp"
#include "features/debug/physdump.hpp"
#include "features/debug/placer.hpp"
#include "features/link/age.hpp"
#include "features/link/cheats.hpp"
#include "features/link/hsstore.hpp"
#include "features/link/lank.hpp"
#include "features/link/levitate.hpp"
#include "features/link/link_menu.hpp"
#include "features/link/lock.hpp"
#include "features/link/position.hpp"
#include "features/link/ragdoll.hpp"
#include "features/link/remake.hpp"
#include "features/link/title.hpp"
#include "features/link/tpose.hpp"
#include "features/saves/memfile.hpp"
#include "features/saves/savebackup.hpp"
#include "features/scene/eventskip.hpp"
#include "features/scene/quests.hpp"
#include "features/scene/timeofday.hpp"
#include "features/scene/warp.hpp"
#include "features/views/airwall.hpp"
#include "features/views/drownview.hpp"
#include "features/views/enemyhp.hpp"
#include "features/views/guardview.hpp"
#include "features/views/hitview.hpp"
#include "features/views/interactview.hpp"
#include "features/views/markers.hpp"
#include "features/views/savepos.hpp"
#include "features/views/trail.hpp"
#include "features/views/voidmap.hpp"
#include "features/views/watches.hpp"

namespace gz::app {

namespace {

// Registration order defines the menu item & submenu sequence.
constinit const std::array<Feature*, 39> kRegistry{
    &features::g_cheats,
    &features::g_inventory,
    &features::g_watches,
    &features::g_warp,
    &features::g_eventskip,
    &features::g_tod,
    &features::g_placer,
    &features::g_lock,
    &features::g_position,
    &features::g_levitate,
    &features::g_ragdoll,
    &features::g_tpose,
    &features::g_hsstore,
    &features::g_age,
    &features::g_remake,
    &features::g_lank,
    &features::g_memfile,
    &features::g_savebackup,
    &features::g_airwall,
    &features::g_guardview,
    &features::g_interactview,
    &features::g_hitview,
    &features::g_voidmap,
    &features::g_savepos,
    &features::g_enemyhp,
    &features::g_drownview,
    &features::g_trail,
    &features::g_freecam,
    &features::g_actors_menu,
    &features::g_markers,
    &features::g_divetest,
    &features::g_cuccotest,
    &features::g_debuginfo,
    &features::g_memview,
    &features::g_flaglog,
    &features::g_quests,
    &features::g_title,
    &features::g_frametrace,
    &features::g_physdump,
};

}  // namespace

std::span<Feature* const> feature_registry() noexcept { return kRegistry; }

}  // namespace gz::app
