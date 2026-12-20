# Findings

Everything verified while building sloperinaGZ (and ootmenu before it), written so the next person doesn't have to
rediscover it. The findings are in [`findings/`](findings/), one file a topic.

They cover **Ocarina of Time (Switch 2), program `0400486024DEC000`**, in two builds: the base game **1.0.0**
(package v65536, also written v0) and the update **1.1.1** (v131072, main build
`E0F3CCFAF50065AE4EA01EB5AEB13B1A45DA3348`). The same code sits at different addresses in the two. A section says
under its title which build its addresses are for and what was checked in game; an address with no build named is
1.1.1's. Most of it was measured in Lichii (an Eden/yuzu fork).

Conventions: `main+0x…` is an offset into the game's main module. Field hashes are MurmurHash3_32 (seed 0) of the
field name. "The patch" in the older sections is ootmenu's code patch ([history.md](findings/history.md)).

## The files

| File | What's in it |
|---|---|
| [gamedata.md](findings/gamedata.md) | GameData fields in memory, which are saved, where their names come from, save files, save captions |
| [game-files.md](findings/game-files.md) | The package, romfs formats, event scripts, messages, the pause screen's layout |
| [builds-and-patch.md](findings/builds-and-patch.md) | Supporting both builds, the code cave and frame hook, direct pointer paths |
| [items-and-ui.md](findings/items-and-ui.md) | Giving and removing items, equipment, magic, the HUD, the message window, the item wheel |
| [link-physics.md](findings/link-physics.md) | Link's physics record, moving and locking him, levitation, switching his collision off |
| [link-actions.md](findings/link-actions.md) | Action verbs, ragdoll, the ocarina T-pose, hookshot storage, Nayru's Love, shields, lifting, Lank and Lonk |
| [ground-and-voids.md](findings/ground-and-voids.md) | The ground map and its probes, void-outs, the restart point and where a load puts Link, safety sections |
| [maps-and-warps.md](findings/maps-and-warps.md) | Map changes and warps, the scene's managers, places inside a map, Farore's Wind, the sequence graphs, the title screen |
| [events-and-quests.md](findings/events-and-quests.md) | Ending and starting events, quest stages, the time of day, pausing |
| [actors.md](findings/actors.md) | The actor manager, life, making, killing and moving actors, attention ranges, doors, guards, horses, Twinrova |
| [animals.md](findings/animals.md) | Animals that drown and come back, the Cucco's modules, the Cucco teleport and what it showed of Link's collisions |
| [collision-and-combat.md](findings/collision-and-combat.md) | Air walls, physics bodies and hitboxes, invincibility, pickups, enemies' guards |
| [camera-and-rendering.md](findings/camera-and-rendering.md) | The render and player cameras, the free camera, scene depth, drawing under the HUD, audio groups, the module's font |
| [investigating.md](findings/investigating.md) | Methods, what a heap walk costs, the debug features left in main, leads not followed up |
| [history.md](findings/history.md) | The Python overlay's own workings, and statements a later finding replaced |

## Adding a finding

Put it in the file of its topic, as a section or in the section it extends: what was found, how, on which build, and
what was checked in game. For a problem: the symptom, the cause, the fix and how it was found. What was tried and
didn't work goes in that file too (several have a "What didn't work" section). When a finding replaces an older
statement, rewrite the statement where it stands and move the old wording to [history.md](findings/history.md) with
what replaced it.

## Open problems

- Items: what a menu warp into a dungeon leaves unset, and items not cleared from buttons
  ([items-and-ui.md](findings/items-and-ui.md#open)).
- The dive meter hasn't been found ([link-physics.md](findings/link-physics.md#moving-link-from-the-menu)).
- Restoring a climb ([link-actions.md](findings/link-actions.md#links-actions-the-bsa-component-and-climbing)), and what
  decides whether a stored hookshot shot pulls or dinks ([link-actions.md](findings/link-actions.md#hookshot-storage)).
- What starts the clock
  ([events-and-quests.md](findings/events-and-quests.md#the-time-of-day-the-worldmgrs-clock-and-when-it-runs)).
- Waking a dungeon room with Link left where he is
  ([maps-and-warps.md](findings/maps-and-warps.md#a-maps-places-dungeon-rooms-grottos-and-interiors-in-the-layouts)).
- What stops Link at a chest
  ([actors.md](findings/actors.md#a-placed-actors-layout-entry-and-what-chests-hold)).
- The Cucco teleport: the missed-contact rule and what ends the hold
  ([animals.md](findings/animals.md#cucco-teleport-the-holds-pull-havok-substeps-bounces-and-missed-contacts)).
- A marker for where the game's HUD starts, to draw under it
  ([camera-and-rendering.md](findings/camera-and-rendering.md#drawing-under-the-games-hud)), and what the world is
  streamed round
  ([camera-and-rendering.md](findings/camera-and-rendering.md#a-free-camera-the-render-cameras-matrix-and-what-the-world-is-streamed-round)).
- The collision view is shelved ([COLLISION.md](COLLISION.md)).
- Leads not followed up ([investigating.md](findings/investigating.md#leads-not-followed-up)).
